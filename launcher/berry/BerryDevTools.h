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
/// publishing page and the packwiz console from players.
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

}  // namespace berry
