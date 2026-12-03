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

/// What pressing the build editor card ended with.
struct SnapshotEditorOpen {
    enum Status {
        /// A new editor process was started.
        Started,
        /// The editor of this build was already open and its window was raised.
        Raised,
        /// A window of another build was closed and today's was started.
        ReplacedStale,
        /// Nothing was opened; `detail` says why, in the developer's language.
        Failed,
    };

    Status status = Failed;
    QString detail;
    qint64 pid = 0;
    QString buildRoot;
    QString snapshot;
};

/// Name of the snapshot that players and the server get, from
/// `<module>/snapshots/active.json`; empty when the module has none.
QString activeSnapshotName(const QString& devToolsDir);

/// Opens the Prism instance editor on the snapshot's build.
///
/// The editor is the launcher's own InstanceWindow: version, mods with the
/// Modrinth/CurseForge catalog, resource packs, shader packs, worlds, servers
/// and settings are the real Prism pages. What makes them edit a snapshot
/// instead of the installed instance is the instance they are given: a small
/// folder with the snapshot's instance.cfg/mmc-pack.json and a `minecraft`
/// junction to `<snapshot>/build`, opened in the editor's own data folder.
///
/// `devToolsDir` is the developer module (its `snapshots/` and `.env`).
/// The editor process is this launcher binary with `--dir` and `--show`, so a
/// window left open by an older build is closed by its own build tag and never
/// raised in place of the current one.
SnapshotEditorOpen openSnapshotEditor(const QString& devToolsDir, const QString& snapshot);

}  // namespace berry
