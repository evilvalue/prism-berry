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

#include <functional>

class BasePage;
class MinecraftInstance;

namespace berry {

/// Makes the publishing page of the developer module.
///
/// Publishing, backups, the packwiz console and SFTP are the module's program,
/// not the launcher's: `Launcher_logic` must not reference them, or the player
/// build would carry that code again. Prism's page provider asks this factory
/// instead, and the module's editor registers it before the window is built.
/// Without a registration the provider simply has one page fewer.
using DevToolsPageFactory = std::function<BasePage*(MinecraftInstance*)>;

/// Registers the editor's page factory. Called once, from the editor's main,
/// before Prism starts.
void setDevToolsPageFactory(DevToolsPageFactory factory);

/// A new publishing page for `instance`, or nullptr when no module program
/// registered one (the launcher's own build).
BasePage* makeDevToolsPage(MinecraftInstance* instance);

/// Asks the editor to reopen on another snapshot once its window has closed.
///
/// The window's pages work on one prepared instance, and that instance's
/// `minecraft` is a junction to one snapshot's build: switching the build on
/// the publishing page alone would leave the mods page installing into the
/// previous snapshot. The editor's main reads this after Prism's event loop
/// returns and starts the next window, so the new process never races the old
/// one for the same data folder.
void requestEditorSnapshot(const QString& snapshot);

/// The snapshot requested above, taken once (empty when none was asked for).
QString takeEditorSnapshot();

}  // namespace berry
