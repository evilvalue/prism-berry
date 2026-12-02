// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QString>

#include <functional>

namespace berry {

/// Folder of the separately installed developer module (push.ps1 and .env).
///
/// The module is not part of the launcher build: it is installed next to the
/// launcher or into its data folder, and its absence is exactly what hides the
/// build editor card from players. The launcher starts the module's own
/// `berry-devtools-qt.exe` and contains no editor code of its own.
///
/// `dataRoot` is the launcher's data folder, `exeDir` the folder of the
/// executable and `overrideDir` the value of BERRY_DEVTOOLS_DIR (may be empty).
/// Returns the first folder holding push.ps1, or an empty string.
QString findDevToolsDir(const QString& dataRoot, const QString& exeDir, const QString& overrideDir = QString());

/// Explicit module folder from the environment, or an empty string.
///
/// BERRY_DEVTOOLS_DIR is the current name; BERRY_DEVELOPE_DIR is the legacy one
/// older developer setups export, and it keeps working.
QString devToolsOverrideDir();

/// Short tag of the editor build, taken from the binary itself.
///
/// The channel name carries it, so a window left over from an older build
/// cannot answer a new launcher: the launcher finds nobody on the current
/// build's channel and starts today's editor instead of raising an interface
/// that no longer exists. Empty for a binary that cannot be read.
QString editorBuildTag(const QString& editorExePath);

/// Name of the channel one editor process reaches another by.
///
/// The instance folder (two instances — two editors), the user and the build
/// tag, hashed into a name a pipe can carry. The launcher and the editor
/// compute it the same way, so they cannot disagree about who is open.
QString editorChannelName(const QString& instanceRoot, const QString& buildTag = QString());

/// What asking the instance's editor produced.
enum class EditorProbe {
    /// An editor answered and is now in front: start nothing.
    Raised,
    /// The channel is taken, but nothing answered in time: a stuck editor or a
    /// stale pipe. A second editor would fight over the same state file, so the
    /// caller tells the developer what to do instead.
    Silent,
    /// Nobody is listening: start one.
    Absent,
};

/// Asks the editor of the same build that is already open for `instanceRoot`
/// to come forward.
EditorProbe askRunningEditor(const QString& instanceRoot, const QString& buildTag = QString(), int timeoutMs = 600);

/// Closes editors of this instance that run another build and returns how
/// many were closed.
///
/// Every build says who it is: an editor writes `<dataRoot>/editor-owners/
/// <channel>.owner` when it takes the instance, holding its pid, build tag and
/// the instance folder. A process whose tag is not this launcher's editor tag
/// is stale — it is the window of an older interface, and it is closed so the
/// press ends in the current editor. An editor of the current tag is never
/// touched here, no matter how busy it is, and a legacy editor (one that
/// predates owner files) is found by the untagged channel lock it still holds.
int closeStaleEditors(const QString& instanceRoot, const QString& buildTag);

/// Asks for the window without waiting for the answer.
///
/// An editor that is still building its window owns the channel but reads it
/// only when its event loop starts, so the request has to stay in the pipe
/// instead of being dropped by a timeout.
void requestEditorRaise(const QString& instanceRoot, const QString& buildTag = QString());

/// Seconds since the editor that owns `instanceRoot` took the instance, or -1
/// when nobody owns it.
///
/// A press that lands while an editor is still building its window finds the
/// channel held but silent; the age tells that apart from an editor that has
/// been stuck for a while.
int editorOwnerAgeSeconds(const QString& instanceRoot, const QString& buildTag = QString());

/// Data folder the launcher and the module share (`%APPDATA%/BerryTrip`;
/// BERRY_DEVTOOLS_DATA moves it for tests). Both programs must agree: the
/// module log and the editor's state live there.
QString devToolsDataRoot();

/// Appends one line to the module's own log (`<dataRoot>/berry-devtools.log`).
///
/// The launcher writes there too, so a start it refused leaves the same trail
/// as one the editor refuses itself.
void logEditorStart(const QString& line);

/// The open editor's side of the channel: it owns the instance while it runs
/// and calls `onRaise` when another start asks for the window.
///
/// Ownership is a lock file next to the module log, not the pipe: Windows gives
/// a second process another instance of the same pipe name, so two editors
/// started in the same moment both believe they own it. The pipe only carries
/// "come to the front".
class EditorChannel
{
public:
    EditorChannel(QString instanceRoot, QString buildTag, std::function<void()> onRaise);
    EditorChannel(const EditorChannel&) = delete;
    EditorChannel& operator=(const EditorChannel&) = delete;

    ~EditorChannel();

    /// False when another editor already owns this instance.
    bool claim();

private:
    void accept();
    void writeOwnerFile();

    QString m_name;
    QString m_instanceRoot;
    QString m_buildTag;
    QString m_ownerFile;
    std::function<void()> m_onRaise;
    QLocalServer m_server;
    QLockFile m_lock;
};

}  // namespace berry
