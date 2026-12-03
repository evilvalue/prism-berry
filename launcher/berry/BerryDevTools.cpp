// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryDevTools.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace berry {

namespace {

/// Path of the executable behind `pid`, or an empty string when the process is
/// gone or cannot be queried.
QString processImagePath(qint64 pid)
{
#ifdef Q_OS_WIN
    if (pid <= 0)
        return QString();
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!handle)
        return QString();
    wchar_t buffer[4096];
    DWORD size = DWORD(4096);
    const bool ok = QueryFullProcessImageNameW(handle, 0, buffer, &size);
    CloseHandle(handle);
    return ok ? QString::fromWCharArray(buffer, int(size)) : QString();
#else
    Q_UNUSED(pid);
    return QString();
#endif
}

/// True only when `pid` is a module editor: the name is checked against the
/// image the system reports, so a recycled pid can never be taken for one.
bool isEditorProcess(qint64 pid)
{
    const QString path = processImagePath(pid);
    if (path.isEmpty())
        return false;
    return QFileInfo(path).fileName().startsWith(QStringLiteral("berry-devtools-qt"));
}

QString editorPidFilePath()
{
    return QDir(devToolsDataRoot()).filePath(QStringLiteral("devtools-editor/editor.pid"));
}

}  // namespace

QString findDevToolsDir(const QString& dataRoot, const QString& exeDir, const QString& overrideDir)
{
    // Review hook: report "module not installed" without moving a real
    // installation, so the player view can be captured and inspected.
    if (qEnvironmentVariableIsSet("BERRY_DEVTOOLS_OFF"))
        return QString();

    QStringList candidates;
    if (!overrideDir.isEmpty())
        candidates << overrideDir;

    QStringList bases;
    if (!dataRoot.isEmpty())
        bases << dataRoot;
    if (!exeDir.isEmpty()) {
        const QDir exe(exeDir);
        bases << exeDir << exe.absoluteFilePath(QStringLiteral(".."))
              << exe.absoluteFilePath(QStringLiteral("../..")) << exe.absoluteFilePath(QStringLiteral("../../.."));
    }

    // "devtools" is the folder install.ps1 creates; "berry-devtools" is the
    // checkout the developer works in. "develope" is the legacy name: older
    // installs used it, and they keep publishing until they are moved over.
    const QStringList names{ QStringLiteral("devtools"), QStringLiteral("berry-devtools"), QStringLiteral("develope") };

    for (const QString& base : bases) {
        for (const QString& name : names)
            candidates << QDir(base).filePath(name);
    }

    for (const QString& dir : candidates) {
        if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("push.ps1"))))
            return dir;
    }
    return QString();
}

QString editorBuildTag(const QString& editorExePath)
{
    if (editorExePath.isEmpty())
        return QString();
    QFile file(editorExePath);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    QCryptographicHash hash(QCryptographicHash::Sha1);
    if (!hash.addData(&file))
        return QString();
    return QString::fromLatin1(hash.result().toHex().left(8));
}

QString devToolsOverrideDir()
{
    const QString current = qEnvironmentVariable("BERRY_DEVTOOLS_DIR");
    if (!current.isEmpty())
        return current;
    return qEnvironmentVariable("BERRY_DEVELOPE_DIR");
}

QString devToolsDataRoot()
{
    const QString override = qEnvironmentVariable("BERRY_DEVTOOLS_DATA");
    if (!override.isEmpty())
        return QDir::fromNativeSeparators(override);

#ifdef Q_OS_WIN
    // The launcher keeps its data in %APPDATA%\BerryTrip. Qt's generic data
    // location is Local on Windows, and a module looking there would search a
    // folder the launcher never writes to.
    const QString roaming = qEnvironmentVariable("APPDATA");
    if (!roaming.isEmpty())
        return QDir(roaming).filePath(QStringLiteral("BerryTrip"));
#endif

    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return QDir(base).filePath(QStringLiteral("BerryTrip"));
}

void logEditorStart(const QString& line)
{
    if (line.isEmpty())
        return;
    const QString dataRoot = devToolsDataRoot();
    QDir().mkpath(dataRoot);
    QFile file(QDir(dataRoot).filePath(QStringLiteral("berry-devtools.log")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    QTextStream(&file) << QDateTime::currentDateTime().toString(Qt::ISODate) << ' ' << line << '\n';
}

qint64 runningEditorPid()
{
    QFile file(editorPidFilePath());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;
    const qint64 pid = QString::fromUtf8(file.readAll()).trimmed().toLongLong();
    return isEditorProcess(pid) ? pid : 0;
}

bool isEditorRunning(qint64 pid)
{
    return pid > 0 && isEditorProcess(pid);
}

QString lastEditorFailure()
{
    QFile file(QDir(devToolsDataRoot()).filePath(QStringLiteral("berry-devtools.log")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (int index = lines.size() - 1; index >= 0; --index) {
        const QString& line = lines.at(index);
        const int at = line.indexOf(QLatin1String("editor failed: "));
        if (at < 0)
            continue;
        // Only a line written just now belongs to this press; an old reason
        // would be reported as if it explained a different failure.
        const QDateTime when = QDateTime::fromString(line.left(19), Qt::ISODate);
        if (when.isValid() && qAbs(when.secsTo(QDateTime::currentDateTime())) > 120)
            return QString();
        return line.mid(at + 15).trimmed();
    }
    return QString();
}

}  // namespace berry
