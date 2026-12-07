// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/devtools/DevToolsHost.h"
#include "berry/BerryDevTools.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStringList>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace berry {
namespace devtools {

namespace {

/// Replaces every match of `pattern` until the value stops changing or the
/// guard runs out, so %A% inside %B% still expands.
QString expandWith(const QString& value, const QRegularExpression& pattern, int group)
{
    QString path = value;
    for (int guard = 0; guard < 8; ++guard) {
        const auto match = pattern.match(path);
        if (!match.hasMatch())
            break;
        const QByteArray name = match.captured(group).toLatin1();
        const QString replacement = qEnvironmentVariable(name.constData());
        if (replacement.isEmpty())
            break;
        path.replace(match.capturedStart(), match.capturedLength(), replacement);
    }
    return path;
}

}  // namespace

QString dataRoot()
{
    // One computation for both programs: the launcher writes the module log and
    // the editor reads the same folder.
    return berry::devToolsDataRoot();
}

QString expandPathVars(const QString& value)
{
    QString path = value.trimmed();
    if (path.isEmpty())
        return path;

    // cmd style, what a Windows .env most often carries.
    static const QRegularExpression percent(QStringLiteral("%([A-Za-z_][A-Za-z0-9_()]*)%"));
    path = expandWith(path, percent, 1);

    // ${VAR} and $VAR, copied from a shell or from the docs.
    static const QRegularExpression braced(QStringLiteral("\\$\\{([A-Za-z_][A-Za-z0-9_]*)\\}"));
    path = expandWith(path, braced, 1);
    static const QRegularExpression plain(QStringLiteral("\\$([A-Za-z_][A-Za-z0-9_]*)"));
    path = expandWith(path, plain, 1);

    if (path == QLatin1String("~"))
        path = QDir::homePath();
    else if (path.startsWith(QLatin1String("~/")))
        path = QDir::homePath() + path.mid(1);

    return path;
}

QString envValue(const QString& dir, const QString& key)
{
    if (dir.isEmpty() || key.isEmpty())
        return QString();

    QFile file(QDir(dir).filePath(QStringLiteral(".env")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();

    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const int equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0 || line.left(equals).trimmed() != key)
            continue;
        QString value = line.mid(equals + 1).trimmed();
        if (value.size() >= 2 && (value.front() == QLatin1Char('"') || value.front() == QLatin1Char('\'')) &&
            value.front() == value.back())
            value = value.mid(1, value.size() - 2);
        return value;
    }
    return QString();
}

namespace {

QString snapshotRoot(const QString& devToolsDir, const QString& name)
{
    return QDir(QDir(devToolsDir).filePath(QStringLiteral("snapshots"))).filePath(name);
}

bool copyFile(const QString& from, const QString& to)
{
    QFile::remove(to);
    return QFile::copy(from, to);
}

/// True when `path` itself is a link, even when the folder it points at is
/// gone. QFileInfo::exists follows the link, so a junction left behind by a
/// deleted snapshot used to look absent: it was not removed, `mklink` then
/// refused the path, and the editor would not open at all.
bool linkPresent(const QString& path)
{
#ifdef Q_OS_WIN
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return QFileInfo(path).isSymLink() || QFileInfo::exists(path);
#endif
}

/// Removes the `minecraft` entry of the editor instance. A junction must be
/// removed as a directory entry, never followed: deleting through it would
/// delete the snapshot the editor is showing.
void removeMinecraftLink(const QString& path)
{
    if (!linkPresent(path))
        return;
#ifdef Q_OS_WIN
    QProcess::execute(QStringLiteral("cmd"),
                      { QStringLiteral("/c"), QStringLiteral("rmdir"), QDir::toNativeSeparators(path) });
#else
    QFile::remove(path);
#endif
}

bool createMinecraftLink(const QString& link, const QString& target)
{
#ifdef Q_OS_WIN
    const int code = QProcess::execute(QStringLiteral("cmd"),
                                       { QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                                         QDir::toNativeSeparators(link), QDir::toNativeSeparators(target) });
    return code == 0 && QFileInfo::exists(link);
#else
    return QFile::link(target, link);
#endif
}

}  // namespace

QString activeSnapshotName(const QString& devToolsDir)
{
    if (devToolsDir.isEmpty())
        return QString();
    const QString folder = QDir(devToolsDir).filePath(QStringLiteral("snapshots"));
    const auto usable = [&folder](const QString& name) {
        const QDir snapshot(QDir(folder).filePath(name));
        return QFileInfo::exists(snapshot.filePath(QStringLiteral("manifest.json"))) &&
               QFileInfo::exists(snapshot.filePath(QStringLiteral("build")));
    };

    QString name;
    QFile file(QDir(folder).filePath(QStringLiteral("active.json")));
    if (file.open(QIODevice::ReadOnly))
        name = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("name")).toString();
    if (!name.isEmpty() && usable(name))
        return name;

    // active.json can name a snapshot that is no longer there (deleted in
    // Explorer, or before the launcher learned to move the mark on). The editor
    // then refused to open while other builds sat right next to it, so the
    // newest remaining build is shown instead.
    QString newest;
    QDateTime newestTime;
    const QFileInfoList snapshots =
        QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::NoSort);
    for (const QFileInfo& snapshot : snapshots) {
        if (!usable(snapshot.fileName()))
            continue;
        if (newest.isEmpty() || snapshot.lastModified() > newestTime) {
            newest = snapshot.fileName();
            newestTime = snapshot.lastModified();
        }
    }
    // Only a real mark that no longer resolves is worth a log line: a module
    // that simply never had active.json just opens its newest build.
    if (!name.isEmpty() && !newest.isEmpty())
        berry::logEditorStart(QStringLiteral("active snapshot %1 is gone; opening %2").arg(name, newest));
    return newest;
}

SnapshotTarget prepareSnapshotInstance(const QString& devToolsDir, const QString& snapshot)
{
    SnapshotTarget target;
    target.snapshot = snapshot;
    if (devToolsDir.isEmpty()) {
        target.error = QStringLiteral("Модуль разработчика не установлен.");
        return target;
    }
    if (snapshot.isEmpty()) {
        target.error = QStringLiteral("В модуле нет снапшота сборки: сделай снимок в «Сборка → Снапшоты сборки».");
        return target;
    }

    const QString source = snapshotRoot(devToolsDir, snapshot);
    const QString build = QDir(source).filePath(QStringLiteral("build"));
    const QString meta = QDir(source).filePath(QStringLiteral("instance"));
    if (!QFileInfo::exists(QDir(build).filePath(QStringLiteral("mods"))) &&
        !QFileInfo::exists(QDir(build).filePath(QStringLiteral("pack.toml")))) {
        target.error = QStringLiteral("Снапшот «%1» не содержит папки build.").arg(snapshot);
        return target;
    }
    if (!QFileInfo::exists(QDir(meta).filePath(QStringLiteral("instance.cfg"))) ||
        !QFileInfo::exists(QDir(meta).filePath(QStringLiteral("mmc-pack.json")))) {
        target.error = QStringLiteral("В снапшоте «%1» нет instance.cfg/mmc-pack.json: пересоздай снимок.").arg(snapshot);
        return target;
    }

    // The editor's own instance: the snapshot's install metadata plus a link to
    // the build the pages work on.
    const QString instanceRoot = QDir(dataRoot()).filePath(QStringLiteral("devtools-editor/instances/berry-snapshot"));
    QDir().mkpath(instanceRoot);
    if (!copyFile(QDir(meta).filePath(QStringLiteral("instance.cfg")),
                  QDir(instanceRoot).filePath(QStringLiteral("instance.cfg"))) ||
        !copyFile(QDir(meta).filePath(QStringLiteral("mmc-pack.json")),
                  QDir(instanceRoot).filePath(QStringLiteral("mmc-pack.json")))) {
        target.error = QStringLiteral("Не удалось скопировать instance.cfg/mmc-pack.json из снапшота «%1».").arg(snapshot);
        return target;
    }
    for (const QString& name : { QStringLiteral("icon.png"), QStringLiteral("README.txt") }) {
        const QString from = QDir(meta).filePath(name);
        if (QFileInfo::exists(from))
            copyFile(from, QDir(instanceRoot).filePath(name));
    }

    // The window titles itself after the instance name, so name it after the
    // build being edited instead of the player instance it came from.
    {
        QSettings settings(QDir(instanceRoot).filePath(QStringLiteral("instance.cfg")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("name"), QStringLiteral("Сборка %1").arg(snapshot));
        settings.sync();
    }

    const QString link = QDir(instanceRoot).filePath(QStringLiteral("minecraft"));
    removeMinecraftLink(link);
    if (!createMinecraftLink(link, build)) {
        target.error = QStringLiteral("Не удалось связать папку сборки снапшота с редактором: %1")
                           .arg(QDir::toNativeSeparators(link));
        return target;
    }

    target.instanceRoot = instanceRoot;
    target.buildRoot = QDir::fromNativeSeparators(build);
    return target;
}

Instance::Instance(const QString& root)
{
    const QString clean = expandPathVars(root);
    if (!clean.isEmpty() && QFileInfo(clean).isDir())
        m_root = QFileInfo(clean).absoluteFilePath();
    else
        m_root = clean;
}

QString Instance::gameRoot() const
{
    if (m_root.isEmpty())
        return QString();
    const QDir root(m_root);
    // Both spellings exist in the wild: the instance folder from the launcher
    // and its game folder when the module is started by hand.
    if (QFileInfo::exists(root.filePath(QStringLiteral("instance.cfg"))) ||
        QFileInfo::exists(root.filePath(QStringLiteral("minecraft"))))
        return QDir::cleanPath(root.filePath(QStringLiteral("minecraft")));
    return m_root;
}

bool Instance::isRunning() const
{
    if (m_root.isEmpty())
        return false;
    const QFileInfo log(QDir(gameRoot()).filePath(QStringLiteral("logs/latest.log")));
    if (!log.isFile())
        return false;
    return log.lastModified().secsTo(QDateTime::currentDateTime()) < 120;
}

}  // namespace devtools
}  // namespace berry
