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
#include <QRegularExpression>
#include <QStringList>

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
