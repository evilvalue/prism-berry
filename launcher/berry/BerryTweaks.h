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
#include <QStringList>
#include <QVector>

#include <functional>

namespace berry {

/// BerryUp's memory savers, ported: optional client mods are moved between
/// mods/ and berry-off/ instead of being deleted, so NeoForge does not load them.
class Tweaks {
   public:
    struct Mod {
        QString key;
        QString label;
        QString hint;
        bool defaultOn = true;
        QStringList prefixes;
        QString url;
        QString urlFallback;
        QString sha512;
        QString filename;
        qint64 size = 0;
        /// Key of the optional mod this entry belongs to. A companion is
        /// downloaded and enabled together with its parent and has no switch
        /// of its own.
        QString companion;

        bool downloadable() const { return !url.isEmpty() && !filename.isEmpty(); }
        bool hidden() const { return !companion.isEmpty(); }
    };

    /// Optional client mods, read from berry-clients.json in the game folder
    /// (published with the pack). The built-in list is only the fallback for
    /// installations that never received that file.
    static const QVector<Mod>& mods();
    /// Path of the published definition file, empty when the game folder is unknown.
    static QString definitionsPath();
    static bool modEnabled(const Mod& mod);
    static void setModEnabled(const Mod& mod, bool enabled);

    static bool packsEnabled();
    static void setPacksEnabled(bool enabled);
    static bool shadersEnabled();
    static void setShadersEnabled(bool enabled);

    /// Windows per-app GPU preference for the Java binary. On, the game runs
    /// on the high-performance card even if the laptop would pick the built-in
    /// one. The previous registry value is kept and put back when switched off.
    static bool gpuPreferenceEnabled();
    static void setGpuPreferenceEnabled(bool enabled);
    /// Applies the preference to java.exe and javaw.exe next to `javaPath`.
    /// Returns false when the file is missing or the registry write failed.
    static bool applyGpuPreference(const QString& javaPath);
    /// Short state for the diagnostics page.
    static QString gpuPreferenceSummary();

    /// The low-end graphics preset. It is applied only when the player asks
    /// for it: the current options.txt, sodium-options.json and
    /// iris.properties are copied to berry-config-backup first, and turning
    /// the preset off puts those files back. Key bindings are never touched.
    static bool lowSettingsEnabled();
    static bool setLowSettingsEnabled(bool enabled);

    /// Whether maps explored by other players are shown in JourneyMap.
    static bool sharedMapEnabled();
    static bool setSharedMapEnabled(bool enabled);

    /// Moves jars, rewrites options.txt / iris.properties and fixes Distant Horizons.
    static void applyAll();

    /// Deletes jars from mods/ that neither the server pack nor an optional
    /// client mod provides: leftovers of older builds. A client with a mod the
    /// server does not have cannot join the server. Returns the removed names.
    /// An empty list of pack jars deletes nothing.
    static QStringList removeForeignMods(const QStringList& shippedJars);

    /// Applies the author's forced options.txt lines once per published
    /// revision, so a player's own settings stay theirs until the pack
    /// deliberately changes that key again.
    static void applyManagedOptions();

    /// Downloads a mod that is not part of the server pack (Distant Horizons).
    static void installOptionalMod(const Mod& mod, std::function<void(bool ok, const QString& error)> done);

    /// Whether the mod's jar is already on disk (in mods/ or berry-off/).
    /// An optional downloadable mod that is on by default is fetched on the
    /// first launch instead of waiting for the player to toggle it.
    static bool modPresent(const Mod& mod);

    /// Whether an enabled downloadable mod must be (re)installed: the exact
    /// file is missing, or an older version is there. Without this check a
    /// player kept an old Distant Horizons or Turbo forever, and the server
    /// rejected the mismatched version.
    static bool modNeedsInstall(const Mod& mod);

    static int modCount();
    static int offCount();

    /// Moves the player's configs aside so the pack can restore its defaults.
    static QString resetConfigs();

    /// Short launch summary used by the diagnostics page.
    static QString summary();
};

}  // namespace berry
