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
#include <QLocalServer>
#include <QCoreApplication>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QTimer>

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
/// image the system reports, so a recycled pid can never be closed by mistake.
bool isEditorProcess(qint64 pid)
{
    const QString path = processImagePath(pid);
    if (path.isEmpty())
        return false;
    return QFileInfo(path).fileName().startsWith(QStringLiteral("berry-devtools-qt"));
}

bool terminateEditor(qint64 pid)
{
    if (!isEditorProcess(pid))
        return false;
    QProcess kill;
    kill.setProgram(QStringLiteral("taskkill"));
    kill.setArguments({ QStringLiteral("/PID"), QString::number(pid), QStringLiteral("/F") });
    kill.start();
    return kill.waitForFinished(5000) && kill.exitCode() == 0;
}

QString ownerDirectory()
{
    return QDir(devToolsDataRoot()).filePath(QStringLiteral("editor-owners"));
}

QString instanceKey(const QString& instanceRoot)
{
    QString key = QFileInfo(instanceRoot).canonicalFilePath();
    if (key.isEmpty())
        key = QDir(instanceRoot).absolutePath();
#ifdef Q_OS_WIN
    key = key.toLower();
#endif
    return key;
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

QString editorChannelName(const QString& instanceRoot, const QString& buildTag)
{
    // The canonical folder, because the launcher passes "<instance>/minecraft/.."
    // while a shortcut passes another spelling of the same instance; lower case
    // on Windows, where it does not matter to the filesystem but does to a name.
    QString key = QFileInfo(instanceRoot).canonicalFilePath();
    if (key.isEmpty())
        key = QDir(instanceRoot).absolutePath();
#ifdef Q_OS_WIN
    key = key.toLower();
#endif

    // The user goes into the hash instead of into the name: pipes cannot carry
    // arbitrary text, and nobody has to read the name.
    key = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER")) + QLatin1Char('|') + key;
    // One channel per build: an editor of another build gets another name and
    // is never mistaken for the window this launcher is about to open.
    if (!buildTag.isEmpty())
        key += QLatin1Char('|') + buildTag;
    const QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return QStringLiteral("berry-devtools-") + QString::fromLatin1(hash);
}

EditorProbe askRunningEditor(const QString& instanceRoot, const QString& buildTag, int timeoutMs)
{
    QLocalSocket socket;
    socket.connectToServer(editorChannelName(instanceRoot, buildTag));
    if (!socket.waitForConnected(timeoutMs))
        return EditorProbe::Absent;

    socket.write("raise\n");
    if (!socket.waitForBytesWritten(timeoutMs)) {
        socket.abort();
        return EditorProbe::Silent;
    }
    // An editor that is only busy answers at once; one that is stuck holds the
    // channel and never answers, which is a different story for the caller.
    if (!socket.waitForReadyRead(timeoutMs)) {
        socket.abort();
        return EditorProbe::Silent;
    }
    const bool answered = socket.readAll().startsWith("ok");
    socket.disconnectFromServer();
    return answered ? EditorProbe::Raised : EditorProbe::Silent;
}

int closeStaleEditors(const QString& instanceRoot, const QString& buildTag)
{
    int closed = 0;
    const QString key = instanceKey(instanceRoot);

    // Owners are per build: every editor writes who it is when it takes the
    // instance, and the launcher closes exactly the rows whose tag is not its
    // own. The current tag is never closed, answering or not.
    QDir owners(ownerDirectory());
    const QStringList files = owners.entryList({ QStringLiteral("*.owner") }, QDir::Files);
    for (const QString& name : files) {
        const QString path = owners.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QFile::remove(path);
            continue;
        }
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
        file.close();
        const qint64 pid = lines.value(0).trimmed().toLongLong();
        const QString tag = lines.value(1).trimmed();
        const QString owner = lines.value(2).trimmed();
        if (owner != key) {
            continue;
        }
        if (tag == buildTag) {
            continue;
        }
        if (terminateEditor(pid)) {
            ++closed;
        }
        // A dead owner's row goes away either way: the pid it names is gone or
        // was already another process when checked.
        QFile::remove(path);
    }

    // Editors that predate owner files write no row, but they do hold the
    // untagged channel lock of this instance. Only an older build uses it: the
    // current one always names its channel after its tag.
    if (!buildTag.isEmpty()) {
        const QString legacyLock = QDir(devToolsDataRoot()).filePath(editorChannelName(instanceRoot) + QStringLiteral(".lock"));
        QLockFile lock(legacyLock);
        qint64 pid = 0;
        QString host;
        QString app;
        if (lock.getLockInfo(&pid, &host, &app) && terminateEditor(pid)) {
            ++closed;
            QFile::remove(legacyLock);
        }
    }

    return closed;
}

void requestEditorRaise(const QString& instanceRoot, const QString& buildTag)
{
    auto* socket = new QLocalSocket;
    socket->connectToServer(editorChannelName(instanceRoot, buildTag));
    if (!socket->waitForConnected(300)) {
        delete socket;
        return;
    }
    socket->write("raise\n");
    socket->flush();
    // The connection is left open for a moment: an editor that is still
    // building its window reads this when its event loop starts, and closing
    // the pipe under it would drop the request.
    QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    QTimer::singleShot(3000, socket, &QObject::deleteLater);
}

int editorOwnerAgeSeconds(const QString& instanceRoot, const QString& buildTag)
{
    const QString path = QDir(devToolsDataRoot()).filePath(editorChannelName(instanceRoot, buildTag) + QStringLiteral(".lock"));
    QLockFile lock(path);
    qint64 pid = 0;
    QString host;
    QString app;
    if (!lock.getLockInfo(&pid, &host, &app))
        return -1;
    const QDateTime taken = QFileInfo(path).lastModified();
    if (!taken.isValid())
        return -1;
    return int(taken.secsTo(QDateTime::currentDateTime()));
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

namespace {

QString lockPath(const QString& instanceRoot, const QString& buildTag)
{
    return QDir(devToolsDataRoot()).filePath(editorChannelName(instanceRoot, buildTag) + QStringLiteral(".lock"));
}

}  // namespace

EditorChannel::EditorChannel(QString instanceRoot, QString buildTag, std::function<void()> onRaise)
    : m_name(editorChannelName(instanceRoot, buildTag)), m_instanceRoot(instanceRoot), m_buildTag(buildTag),
      m_ownerFile(QDir(ownerDirectory()).filePath(m_name + QStringLiteral(".owner"))), m_onRaise(std::move(onRaise)),
      m_lock(lockPath(instanceRoot, buildTag))
{
}

EditorChannel::~EditorChannel()
{
    // Only this build's ownership row is ours to remove.
    if (!m_ownerFile.isEmpty())
        QFile::remove(m_ownerFile);
}

void EditorChannel::writeOwnerFile()
{
    QDir().mkpath(ownerDirectory());
    QFile file(m_ownerFile);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    QTextStream(&file) << qint64(QCoreApplication::applicationPid()) << '\n'
                       << m_buildTag << '\n'
                       << instanceKey(m_instanceRoot) << '\n';
}

bool EditorChannel::claim()
{
    // A killed editor leaves the lock file behind, but QLockFile writes its pid
    // into it and takes over a lock whose process is gone, so a crash never
    // blocks the next start.
    if (!m_lock.tryLock(0))
        return false;

    writeOwnerFile();

    if (m_server.listen(m_name))
        QObject::connect(&m_server, &QLocalServer::newConnection, &m_server, [this] { accept(); });
    else
        qWarning("канал редактора не создан (%s): окно откроется без поднятия наверх",
                 qUtf8Printable(m_server.errorString()));
    return true;
}

void EditorChannel::accept()
{
    while (QLocalSocket* socket = m_server.nextPendingConnection()) {
        QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
        const auto answer = [this, socket] {
            if (socket->bytesAvailable() == 0)
                return;
            if (!socket->readAll().startsWith("raise"))
                return;
            // Answer before moving the window: raising it can take a few seconds
            // while Windows hands the focus over, and the launcher only needs to
            // know that this editor owns the instance. A late answer would be
            // read as "busy" and the press reported wrong.
            socket->write("ok\n");
            socket->flush();
            socket->disconnectFromServer();
            if (m_onRaise)
                m_onRaise();
        };
        QObject::connect(socket, &QLocalSocket::readyRead, socket, answer);
        // A start that raced this editor may have written before the window
        // existed: those bytes are already here.
        answer();
    }
}

}  // namespace berry
