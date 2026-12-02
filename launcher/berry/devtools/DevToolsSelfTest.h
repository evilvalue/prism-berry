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
class BerryPublishPage;
class DevToolsWindow;
}  // namespace berry

namespace berry::devtools {

/// The module's behavioural self-test (`berry-devtools-qt.exe --self-test DIR`).
///
/// Sends every combination from BerryShortcuts.h and triggers every menu item,
/// then checks that the handler with the same id actually ran, that the help
/// dialog renders exactly the registered table, and that the version shown in
/// the title and «О программе» is the build's version. Publishing, uploading,
/// stopping and opening anything are recorded instead of carried out, so the run
/// proves the wiring without changing the pack or the server.
///
/// Writes `selftest.log` into `dir` and returns 0 when nothing failed.
int runSelfTest(BerryPublishPage* page, DevToolsWindow* window, const QString& dir);

}  // namespace berry::devtools
