// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

// Entry point of the developer module's editor.
//
// The window is Prism's own instance editor: version, mods with the
// Modrinth/CurseForge catalog, resource packs, shaders, worlds, servers and
// settings are the launcher's real pages. What makes them edit a snapshot is
// the instance this program prepares before Prism starts: a small installation
// whose `minecraft` is a junction to `<module>/snapshots/<name>/build`.
//
// It is one program in the module, not a mode of the launcher: `berrytrip.exe`
// contains no publishing page, no packwiz console and no editor host. The
// launcher only starts this file.

#include "PrismMain.h"

#include "berry/BerryDevTools.h"
#include "berry/BerryDevToolsPages.h"
#include "berry/BerryPublishPage.h"
#include "berry/devtools/DevToolsHost.h"

#include "minecraft/MinecraftInstance.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include <vector>

namespace {

const QString kInstanceId = QStringLiteral("berry-snapshot");

QString editorDataRoot()
{
    return QDir(berry::devToolsDataRoot()).filePath(QStringLiteral("devtools-editor"));
}

QString editorPidFile()
{
    return QDir(editorDataRoot()).filePath(QStringLiteral("editor.pid"));
}

QString editorTagFile()
{
    return QDir(editorDataRoot()).filePath(QStringLiteral("editor-build.txt"));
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

QString executableDir(const QString& argv0)
{
    wchar_t buffer[MAX_PATH * 4];
    const DWORD size = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
    if (size > 0)
        return QFileInfo(QString::fromWCharArray(buffer, static_cast<int>(size))).absolutePath();
    return QFileInfo(argv0).absolutePath();
}

#else

bool processAlive(qint64 pid)
{
    return pid > 0 && QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid));
}
QString processImage(qint64)
{
    return QString();
}
bool terminate(qint64)
{
    return false;
}
void raiseWindow(qint64) {}
QString executableDir(const QString& argv0)
{
    return QFileInfo(argv0).absolutePath();
}

#endif

/// Qt hands out forward slashes where WinAPI hands out backslashes, so two
/// spellings of one binary must compare equal before a process is judged
/// "this editor" or "another program".
QString normalisedPath(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

#ifdef Q_OS_WIN

/// Identity of a file on disk (volume and file index).
///
/// The module is reachable both in its real folder and through the
/// `%APPDATA%\BerryTrip\devtools` junction, and Qt's canonical path does not
/// resolve a junction on Windows. Comparing the file itself is the only check
/// that sees one binary behind two spellings; without it the running editor was
/// taken for another program and replaced instead of raised.
struct FileIdentity {
    DWORD volume = 0;
    DWORD indexHigh = 0;
    DWORD indexLow = 0;

    bool operator==(const FileIdentity& other) const
    {
        return volume == other.volume && indexHigh == other.indexHigh && indexLow == other.indexLow;
    }
};

bool fileIdentity(const QString& path, FileIdentity* identity)
{
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), 0,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != 0;
    CloseHandle(handle);
    if (!ok)
        return false;
    identity->volume = info.dwVolumeSerialNumber;
    identity->indexHigh = info.nFileIndexHigh;
    identity->indexLow = info.nFileIndexLow;
    return true;
}

#endif

bool sameFile(const QString& left, const QString& right)
{
#ifdef Q_OS_WIN
    FileIdentity leftId;
    FileIdentity rightId;
    if (fileIdentity(left, &leftId) && fileIdentity(right, &rightId))
        return leftId == rightId;
#endif
    return normalisedPath(left) == normalisedPath(right);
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

void writePidFile(qint64 pid, const QString& tag)
{
    QDir().mkpath(editorDataRoot());
    QFile file(editorPidFile());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        file.write(QByteArray::number(pid));
    QFile tagFile(editorTagFile());
    if (tagFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        tagFile.write(tag.toUtf8());
}

/// True when the editor is already open and has been brought forward: nothing
/// else to start. A window of an older build of this program is closed first,
/// so the press always ends in the interface that is on disk.
bool alreadyOpen(const QString& exePath, const QString& tag)
{
    const qint64 running = readPidFile();
    if (running <= 0 || !processAlive(running))
        return false;

    const QString image = processImage(running);
    const bool ours = sameFile(image, exePath);
    if (ours && readTagFile() == tag) {
        raiseWindow(running);
        berry::logEditorStart(QStringLiteral("raise: редактор уже открыт (pid %1)").arg(running));
        return true;
    }
    // A window left by an older build of this program shows an interface that
    // no longer exists; its instance may point at another snapshot. Close it
    // before preparing this one. Only this program's own image is ever closed:
    // a berrytrip.exe pid in a stale file is somebody's launcher, not ours.
    if (ours || normalisedPath(image).endsWith(QStringLiteral("berry-devtools-qt.exe"))) {
        terminate(running);
        for (int wait = 0; wait < 40 && processAlive(running); ++wait)
            QThread::msleep(50);
        berry::logEditorStart(QStringLiteral("editor of another build or snapshot closed (pid %1)").arg(running));
    }
    return false;
}

void showFailure(const QString& text)
{
    // Started from the launcher, the reason is read back from the log and put
    // on the card: a message box here would be an orphan window the press knows
    // nothing about, and the launcher would only say "did not open".
    if (qEnvironmentVariableIsSet("BERRY_DEVTOOLS_FROM_LAUNCHER")) {
        qCritical("%s", qUtf8Printable(text));
        return;
    }
#ifdef Q_OS_WIN
    MessageBoxW(nullptr, text.toStdWString().c_str(), L"Редактор сборки", MB_OK | MB_ICONERROR);
#else
    qCritical("%s", qUtf8Printable(text));
#endif
}

}  // namespace

int main(int argc, char* argv[])
{
    // Prism's own startup (style, Application, resources, event loop) lives in
    // PrismMain.cpp; both programs built from these sources call it.
    const QString exePath = QFileInfo(QString::fromLocal8Bit(argv[0])).absoluteFilePath();
    const QString exeDir = executableDir(QString::fromLocal8Bit(argv[0]));

    // The module's editor takes one optional argument: the snapshot to edit.
    // Without it, the snapshot players and the server get is opened.
    QString snapshot;
    QString page;
    qint64 previousEditor = 0;
    for (int index = 1; index < argc; ++index) {
        const QString argument = QString::fromLocal8Bit(argv[index]);
        if ((argument == QLatin1String("--snapshot") || argument == QLatin1String("-s")) && index + 1 < argc)
            snapshot = QString::fromLocal8Bit(argv[++index]);
        // Open the window on one page ("mods", "version", ...): the same
        // option Prism has for its instance window, forwarded below.
        else if (argument == QLatin1String("--page") && index + 1 < argc)
            page = QString::fromLocal8Bit(argv[++index]);
        // The editor this window replaces, when main restarts it on another
        // snapshot. Waiting for it to exit keeps its last writes (instance.cfg
        // and the component list) out of the build this window prepares.
        else if (argument == QLatin1String("--after") && index + 1 < argc)
            previousEditor = QString::fromLocal8Bit(argv[++index]).toLongLong();
    }

    // A restart starts before the editor it replaces has finished closing.
    // Prism writes instance.cfg and the component list on the way out, and
    // those writes would land in the snapshot this window has just bound: the
    // new window opened on the old build's name and was closed under it
    // instead of staying up. The wait is bounded, so a wedged old process
    // cannot keep the editor from opening at all.
    if (previousEditor > 0) {
        for (int wait = 0; wait < 600 && processAlive(previousEditor); ++wait)
            QThread::msleep(50);
    }

    const QString devToolsDir =
        berry::findDevToolsDir(berry::devToolsDataRoot(), exeDir, exeDir);
    if (devToolsDir.isEmpty()) {
        showFailure(QStringLiteral("Рядом с редактором нет модуля разработчика (push.ps1).\n"
                                   "Папка: %1")
                        .arg(QDir::toNativeSeparators(exeDir)));
        return 2;
    }

    if (snapshot.isEmpty())
        snapshot = berry::devtools::activeSnapshotName(devToolsDir);

    // The window is prepared for one snapshot: its `minecraft` is a junction to
    // that snapshot's build. The build tag therefore also carries the snapshot,
    // so a press for another snapshot replaces the window instead of raising one
    // that is still bound to the previous build and would take mods there.
    const QString tag = berry::editorBuildTag(exePath) + QLatin1Char('|') + snapshot;
    if (alreadyOpen(exePath, tag))
        return 0;

    const berry::devtools::SnapshotTarget target =
        berry::devtools::prepareSnapshotInstance(devToolsDir, snapshot);
    if (!target.ok()) {
        showFailure(target.error);
        berry::logEditorStart(QStringLiteral("editor failed: ") + target.error);
        return 3;
    }

    writePidFile(QCoreApplication::applicationPid(), tag);

    // Prism's page provider adds the publishing page only when the window was
    // opened on a snapshot, and only if a program registered the factory: the
    // launcher never does, so a player build cannot reach publishing.
    qputenv("BERRY_DEVTOOLS_SNAPSHOT", target.buildRoot.toUtf8());
    qputenv("BERRY_DEVTOOLS_SNAPSHOT_NAME", snapshot.toUtf8());
    qputenv("BERRY_DEVTOOLS_DIR", QDir::fromNativeSeparators(devToolsDir).toUtf8());
    berry::setDevToolsPageFactory([target](MinecraftInstance*) -> BasePage* {
        return new berry::BerryPublishPage(new berry::devtools::Instance(target.instanceRoot));
    });

    berry::logEditorStart(QStringLiteral("start module=%1 snapshot=%2 build=%3 pid=%4")
                              .arg(QDir::toNativeSeparators(devToolsDir), snapshot,
                                   QDir::toNativeSeparators(target.buildRoot))
                              .arg(QCoreApplication::applicationPid()));

    // Prism opens the instance window by id from its own data folder; the
    // editor's data folder is separate from the launcher's so two Prism
    // programs never share settings or instances.
    const QByteArray dirArgument = QDir::toNativeSeparators(editorDataRoot()).toLocal8Bit();
    const QByteArray idArgument = kInstanceId.toLocal8Bit();
    std::vector<QByteArray> arguments{ exePath.toLocal8Bit(), QByteArray("--dir"), dirArgument,
                                       QByteArray("--show"), idArgument };
    if (!page.isEmpty()) {
        arguments.push_back(QByteArray("--page"));
        arguments.push_back(page.toLocal8Bit());
    }
    std::vector<char*> argv2;
    argv2.reserve(arguments.size() + 1);
    for (QByteArray& argument : arguments)
        argv2.push_back(argument.data());
    argv2.push_back(nullptr);

    const int result = prismLauncherMain(static_cast<int>(arguments.size()), argv2.data());

    // «Работать с этим» on the snapshot list asks for another build. The window
    // is closed by now and Prism's data folder is released, so the next editor
    // starts on its own instead of being taken for a second start of this one.
    const QString next = berry::takeEditorSnapshot();
    if (!next.isEmpty() && next != snapshot) {
        // This process is alive until the new window replaces it, and the next
        // editor would read this pid, take the window for one of another
        // snapshot and kill it on the way out. The window is closed, so the
        // file can go first. The new process gets this pid and waits for it,
        // so the build is prepared only after the last write of this one.
        QFile::remove(editorPidFile());
        QFile::remove(editorTagFile());
        berry::logEditorStart(QStringLiteral("restart on snapshot %1").arg(next));
        QProcess::startDetached(exePath,
                                { QStringLiteral("--snapshot"), next,
                                  QStringLiteral("--after"),
                                  QString::number(QCoreApplication::applicationPid()) },
                                exeDir);
    }
    return result;
}
