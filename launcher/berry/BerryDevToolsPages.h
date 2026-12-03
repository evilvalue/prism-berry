// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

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

}  // namespace berry
