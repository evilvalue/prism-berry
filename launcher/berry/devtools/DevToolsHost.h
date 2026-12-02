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
namespace devtools {

/// Data folder the launcher uses, so the module finds the same installations.
///
/// The editor is a separate program and has no Application object, but it looks
/// for the module in exactly the same places the launcher does. BERRY_DEVTOOLS_DATA
/// points it somewhere else for tests.
QString dataRoot();

/// `%APPDATA%\...`, `$HOME/...` and `~/...` expanded the way a hand-written
/// .env expects. Without it a Windows-style path became a literal folder name.
QString expandPathVars(const QString& value);

/// One key from the module's .env, quotes stripped, or an empty string.
QString envValue(const QString& dir, const QString& key);

/// The instance the editor works on.
///
/// The publish page was written against Prism's MinecraftInstance, but it only
/// ever asked it two questions: where the game folder is and whether the game
/// is running. This is that seam, so the page keeps its code and the module
/// needs no Application.
class Instance {
public:
    explicit Instance(const QString& root);

    /// <instance>/minecraft
    QString gameRoot() const;
    /// <instance>
    QString root() const { return m_root; }

    /// A hint, not a lock: Minecraft rewrites latest.log while the game is open,
    /// so a fresh log means the files are probably in use. Publishing while the
    /// game runs copies a mixed state, which is what the page refuses.
    bool isRunning() const;

private:
    QString m_root;
};

}  // namespace devtools
}  // namespace berry
