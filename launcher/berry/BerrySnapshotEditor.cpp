// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerrySnapshotEditor.h"

#include "berry/BerryDevTools.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace berry {

namespace {

const QString kInstanceId = QStringLiteral("berry-snapshot");

QString editorDataRoot()
{
    return QDir(berry::devToolsDataRoot()).filePath(QStringLiteral("devtools-editor"));
}

QString editorInstanceRoot()
{
    return QDir(editorDataRoot()).filePath(QStringLiteral("instances/") + kInstanceId);
}

QString editorPidFile()
{
    return QDir(editorDataRoot()).filePath(QStringLiteral("editor.pid"));
}

QString editorTagFile()
{
    return QDir(editorDataRoot()).filePath(QStringLiteral("editor-build.txt"));
}

QString snapshotRoot(const QString& devToolsDir, const QString& name)
{
    return QDir(QDir(devToolsDir).filePath(QStringLiteral("snapshots"))).filePath(name);
}

#ifdef Q_OS_WIN

bool processAlive(qint64 pid)
{
    if (pid <= 0)
        return false;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!handle)
        return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(handle, &code) && code == STILL_ACTIVE;
    CloseHandle(handle);
    return alive;
}

QString processImage(qint64 pid)
{
    if (pid <= 0)
        return QString();
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!handle)
        return QString();
    wchar_t buffer[MAX_PATH * 4];
    DWORD size = sizeof(buffer) / sizeof(buffer[0]);
    QString image;
    if (QueryFullProcessImageNameW(handle, 0, buffer, &size))
        image = QString::fromWCharArray(buffer, static_cast<int>(size));
    CloseHandle(handle);
    return image;
}

bool terminate(qint64 pid)
{
    if (pid <= 0)
        return false;
    HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (!handle)
        return false;
    const bool ok = TerminateProcess(handle, 1);
    CloseHandle(handle);
    return ok;
}

void raiseWindow(qint64 pid)
{
    struct Finder {
        DWORD pid;
        HWND found = nullptr;
    } finder{ static_cast<DWORD>(pid) };

    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto* finder = reinterpret_cast<Finder*>(param);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != finder->pid)
                return TRUE;
            if (GetWindow(window, GW_OWNER) != nullptr)
                return TRUE;
            if (!IsWindowVisible(window))
                return TRUE;
            finder->found = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&finder));

    if (!finder.found)
        return;
    if (IsIconic(finder.found))
        ShowWindow(finder.found, SW_RESTORE);

    // Windows only lets the foreground process move focus. The press may come
    // from the launcher, which is not in front, so attach to the foreground
    // thread for this one call — otherwise the window is raised behind and the
    // press looks like it did nothing.
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD self = GetCurrentThreadId();
    const bool attached = foregroundThread != 0 && foregroundThread != self &&
                          AttachThreadInput(self, foregroundThread, TRUE);
    BringWindowToTop(finder.found);
    SetForegroundWindow(finder.found);
    if (attached)
        AttachThreadInput(self, foregroundThread, FALSE);
}

#else

bool processAlive(qint64 pid)
{
    return pid > 0 && QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid));
}
QString processImage(qint64)
{
    return QCoreApplication::applicationFilePath();
}
bool terminate(qint64)
{
    return false;
}
void raiseWindow(qint64) {}

#endif

/// Removes the `minecraft` entry of the editor instance. A junction must be
/// removed as a directory entry, never followed: deleting through it would
/// delete the snapshot the editor is supposed to show.
void removeMinecraftLink(const QString& path)
{
    if (!QFileInfo::exists(path))
        return;
#ifdef Q_OS_WIN
    QProcess::execute(QStringLiteral("cmd"), { QStringLiteral("/c"), QStringLiteral("rmdir"), QDir::toNativeSeparators(path) });
#else
    QFile::remove(path);
#endif
}

bool createMinecraftLink(const QString& link, const QString& target)
{
#ifdef Q_OS_WIN
    const int code = QProcess::execute(
        QStringLiteral("cmd"),
        { QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
          QDir::toNativeSeparators(link), QDir::toNativeSeparators(target) });
    return code == 0 && QFileInfo::exists(link);
#else
    return QFile::link(target, link);
#endif
}

bool writePidFile(qint64 pid, const QString& tag)
{
    QFile file(editorPidFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    file.write(QByteArray::number(pid));
    file.close();
    QFile tagFile(editorTagFile());
    if (!tagFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    tagFile.write(tag.toUtf8());
    return true;
}

qint64 readPidFile()
{
    QFile file(editorPidFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;
    return QString::fromUtf8(file.readAll()).trimmed().toLongLong();
}

QString readTagFile()
{
    QFile file(editorTagFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(file.readAll()).trimmed();
}

QString currentBuildTag()
{
    return berry::editorBuildTag(QCoreApplication::applicationFilePath());
}

/// Qt hands out forward slashes where WinAPI hands out backslashes, so two
/// spellings of one binary must compare equal before a process is judged
/// "this editor" or "another program".
QString normalisedPath(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

bool copyFile(const QString& from, const QString& to)
{
    QFile::remove(to);
    return QFile::copy(from, to);
}

SnapshotEditorOpen failure(const QString& detail)
{
    SnapshotEditorOpen result;
    result.status = SnapshotEditorOpen::Failed;
    result.detail = detail;
    return result;
}

}  // namespace

QString activeSnapshotName(const QString& devToolsDir)
{
    if (devToolsDir.isEmpty())
        return QString();
    const QString folder = QDir(devToolsDir).filePath(QStringLiteral("snapshots"));
    QFile file(QDir(folder).filePath(QStringLiteral("active.json")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const auto json = QJsonDocument::fromJson(file.readAll());
    const QString name = json.object().value(QStringLiteral("name")).toString();
    if (name.isEmpty() || !QFileInfo::exists(QDir(folder).filePath(name + QStringLiteral("/manifest.json"))))
        return QString();
    return name;
}

SnapshotEditorOpen openSnapshotEditor(const QString& devToolsDir, const QString& snapshot)
{
    if (devToolsDir.isEmpty())
        return failure(QStringLiteral("Модуль разработчика не установлен."));
    if (snapshot.isEmpty())
        return failure(QStringLiteral("В модуле нет снапшота сборки: сделай снимок в «Сборка → Снапшоты сборки»."));

    const QString source = snapshotRoot(devToolsDir, snapshot);
    const QString build = QDir(source).filePath(QStringLiteral("build"));
    const QString meta = QDir(source).filePath(QStringLiteral("instance"));
    if (!QFileInfo::exists(QDir(build).filePath(QStringLiteral("mods"))) &&
        !QFileInfo::exists(QDir(build).filePath(QStringLiteral("pack.toml")))) {
        return failure(QStringLiteral("Снапшот «%1» не содержит папки build.").arg(snapshot));
    }
    if (!QFileInfo::exists(QDir(meta).filePath(QStringLiteral("instance.cfg"))) ||
        !QFileInfo::exists(QDir(meta).filePath(QStringLiteral("mmc-pack.json")))) {
        return failure(QStringLiteral("В снапшоте «%1» нет instance.cfg/mmc-pack.json: пересоздай снимок.").arg(snapshot));
    }

    const QString tag = currentBuildTag();
    const QString self = QCoreApplication::applicationFilePath();

    // A window this data folder already has open is the same editor only when
    // the binary is today's. A window of an older build is closed here, before
    // anything is raised: its interface is not this one.
    const qint64 running = readPidFile();
    bool replaced = false;
    if (running > 0 && processAlive(running) && normalisedPath(processImage(running)) == normalisedPath(self)) {
        if (!tag.isEmpty() && readTagFile() == tag) {
            raiseWindow(running);
            SnapshotEditorOpen result;
            result.status = SnapshotEditorOpen::Raised;
            result.pid = running;
            result.snapshot = snapshot;
            result.buildRoot = QDir(editorInstanceRoot()).filePath(QStringLiteral("minecraft"));
            return result;
        }
        terminate(running);
        replaced = true;
        for (int wait = 0; wait < 40 && processAlive(running); ++wait)
            QThread::msleep(50);
    }

    // The editor's own instance: the snapshot's install metadata plus a link to
    // the build that the pages work on.
    QDir().mkpath(editorInstanceRoot());
    if (!copyFile(QDir(meta).filePath(QStringLiteral("instance.cfg")),
                  QDir(editorInstanceRoot()).filePath(QStringLiteral("instance.cfg"))) ||
        !copyFile(QDir(meta).filePath(QStringLiteral("mmc-pack.json")),
                  QDir(editorInstanceRoot()).filePath(QStringLiteral("mmc-pack.json")))) {
        return failure(QStringLiteral("Не удалось скопировать instance.cfg/mmc-pack.json из снапшота «%1».").arg(snapshot));
    }
    for (const QString& name : { QStringLiteral("icon.png"), QStringLiteral("README.txt") }) {
        const QString from = QDir(meta).filePath(name);
        if (QFileInfo::exists(from))
            copyFile(from, QDir(editorInstanceRoot()).filePath(name));
    }

    // The window titles itself after the instance name, so name it after the
    // build being edited instead of the player instance it came from.
    {
        QSettings settings(QDir(editorInstanceRoot()).filePath(QStringLiteral("instance.cfg")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("name"), QStringLiteral("Сборка %1").arg(snapshot));
        settings.sync();
    }

    const QString link = QDir(editorInstanceRoot()).filePath(QStringLiteral("minecraft"));
    removeMinecraftLink(link);
    if (!createMinecraftLink(link, build))
        return failure(QStringLiteral("Не удалось связать папку сборки снапшота с редактором: %1").arg(QDir::toNativeSeparators(link)));

    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("BERRY_DEVTOOLS_SNAPSHOT"), QDir::fromNativeSeparators(build));
    environment.insert(QStringLiteral("BERRY_DEVTOOLS_SNAPSHOT_NAME"), snapshot);
    environment.insert(QStringLiteral("BERRY_DEVTOOLS_DIR"), QDir::fromNativeSeparators(devToolsDir));
    process.setProcessEnvironment(environment);
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments({ QStringLiteral("--dir"), QDir::toNativeSeparators(editorDataRoot()),
                           QStringLiteral("--show"), kInstanceId });
    process.setWorkingDirectory(QCoreApplication::applicationDirPath());

    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        return failure(QStringLiteral("Не удалось запустить окно редактора: %1")
                           .arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath())));
    }

    writePidFile(pid, tag);

    SnapshotEditorOpen result;
    result.status = replaced ? SnapshotEditorOpen::ReplacedStale : SnapshotEditorOpen::Started;
    result.pid = pid;
    result.snapshot = snapshot;
    result.buildRoot = QDir::fromNativeSeparators(build);
    return result;
}

}  // namespace berry
