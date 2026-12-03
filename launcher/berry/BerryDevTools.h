// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QString>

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

/// Data folder the launcher and the module share (`%APPDATA%/BerryTrip`;
/// BERRY_DEVTOOLS_DATA moves it for tests). Both programs must agree: the
/// module log and the editor's state live there.
QString devToolsDataRoot();

/// Appends one line to the module's own log (`<dataRoot>/berry-devtools.log`).
///
/// The launcher writes there too, so a start it refused leaves the same trail
/// as one the editor refuses itself.
void logEditorStart(const QString& line);

/// Pid of the module editor that is running now, from the pid file it writes
/// before Prism builds its window; 0 when that file names no live editor.
///
/// This is what lets the card say the window is really there: `startDetached`
/// only proves that Windows started a process, and that process may have
/// refused to open anything.
qint64 runningEditorPid();

/// True while `pid` is a live module editor process.
bool isEditorRunning(qint64 pid);

/// The reason the editor last wrote for not opening (`editor failed: …`), or an
/// empty string. Only a recent line counts, so an old failure cannot answer a
/// press that has a different problem.
QString lastEditorFailure();

}  // namespace berry
