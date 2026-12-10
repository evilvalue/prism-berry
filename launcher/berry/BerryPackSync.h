// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

class QCryptographicHash;
class QNetworkReply;
class QSaveFile;

namespace berry {

/// Keeps the instance's game folder in sync with the server's packwiz index.
///
/// The manifest (index.toml) lists every file with a sha256; packwiz metafiles
/// (".pw.toml") additionally point at a download and carry sha256/sha512 of it.
/// Files are written straight into the instance with QSaveFile, so there are no
/// temporary archives and no helper processes.
///
/// Mod metafiles are the exception: they are project metadata, not mods, and
/// Prism's mod page chokes on a ".pw.toml" sitting in mods/. They live in
/// ".berry/meta/mods/" instead, and the jar they point at is installed into
/// mods/ as usual. Old copies left in mods/ are removed on the next sync.
class PackSync : public QObject {
    Q_OBJECT

   public:
    explicit PackSync(QObject* parent = nullptr);

    /// Runs one update pass. Emits progress() and then finished() exactly once.
    void start();

    /// The pack site could not be reached at all (no manifest). The player can
    /// still start the build that is already installed instead of being locked
    /// out of the game by a temporary network problem.
    bool indexUnreachable() const { return m_indexUnreachable; }
    /// A previous sync left its state file, so the pack is installed.
    bool hasInstalledState() const;
    /// File names of the jars the last pass found in the manifest (entries and
    /// metafile payloads). Empty before the first pass.
    QStringList shippedModJars() const;
    void abort();
    bool isRunning() const { return m_running; }
    /// True when the last finished() came from abort(), not from an error.
    bool cancelled() const { return m_cancelled; }
    /// Files this pass wrote before it ended: a cancelled pass with writes left
    /// the folder half updated, one without writes changed nothing.
    int changesWritten() const { return m_changes; }
    /// Passes that actually started; a start() while running is ignored.
    int startCount() const { return m_startCount; }

    struct Job {
        enum class Kind { Blob, Metafile };

        Kind kind = Kind::Blob;
        /// Index entry this job finishes, used for progress accounting.
        QString entryPath;
        /// True when the pack's copy is written next to an edited player file
        /// ("config/x.toml" -> "config/x.toml.new") instead of over it.
        bool sidecar = false;
        /// Set for the jar a ".pw.toml" metafile points at: it is not an index
        /// entry, but the state file has to remember it anyway, or a mod the
        /// pack drops could never be found on disk again.
        bool fromMetafile = false;
        /// packwiz "side = \"server\"": the file belongs on the dedicated
        /// server only and must not be installed into a client instance.
        bool serverOnly = false;
        /// File to write, relative to the game root.
        QString diskPath;
        QUrl url;
        QString hashFormat;
        QByteArray hash;
        int retries = 0;
        /// Index-relative path for a file served straight from the pack root;
        /// empty for a jar fetched from a metafile's own download URL. Only a
        /// pack file can be fetched from another host when a mirror refuses it.
        QString packPath;
        /// Mirror already in use for packPath, as an index into the candidate
        /// list. jsDelivr answers 403 for every jar, and one host refusing a
        /// file must not fail the whole update while the others serve it.
        int mirror = 0;
    };

    /// What the pack installed last time. The hash format travels with the
    /// hash: a file the current manifest no longer lists has no other way to
    /// be verified before it is deleted.
    struct SavedFile {
        QString hashFormat = QStringLiteral("sha256");
        QByteArray hash;
    };

    /// Off-thread result of hashing the local game folder and planning downloads.
    struct Plan {
        QStringList satisfied;
        QVector<Job> jobs;
        QStringList errors;
        /// Files the pack shipped once and no longer lists, still byte-identical
        /// to what was installed: leftovers of a removed mod, not the player's.
        QStringList removed;
        /// Metafile payloads (jars) already on disk. Installations seeded from
        /// the pack zip never downloaded them, so they were missing from the
        /// state file and a mod the pack dropped stayed in mods/ forever.
        QHash<QString, SavedFile> known;
        /// Every jar the manifest puts into mods/, as pack paths. The check
        /// before launch uses it to tell a pack mod from an old leftover.
        QStringList shippedMods;
    };

    struct MetafileResult {
        bool ok = false;
        bool payloadReady = false;
        Job payload;
        QString error;
    };

   signals:
    void progress(int completed, int total, const QString& currentFile);
    /// Emitted when a pass actually changed the game folder: files written or
    /// retired leftovers removed. Lets the panel show a quiet update mark
    /// instead of printing another line of status text.
    void updated(int files);
    void finished(bool ok, const QString& error);

   public:
    /// One manifest entry: the hash the pack expects for a path and whether the
    /// pack ships it as a packwiz metafile.
    struct Entry {
        QString hashFormat = QStringLiteral("sha256");
        QByteArray hash;
        bool metafile = false;
    };

    /// What a pass would do for this folder and manifest: the planning half of
    /// the sync, without the network or an event loop. PackSync::start() uses
    /// it, and the unit tests drive it directly.
    static Plan planFor(const QString& root, const QHash<QString, Entry>& entries,
                        const QHash<QString, SavedFile>& state);

   private:
    void fetchIndex();
    void parseIndex(const QByteArray& data);
    void scanLocalFiles();
    static Plan buildPlan(const QString& root, const QHash<QString, Entry>& entries,
                          const QHash<QString, SavedFile>& state);
    void enqueue(const Job& job);
    void startNextDownloads();
    void startDownload(const Job& job);
    void onReplyFinished(QNetworkReply* reply, const Job& job, QSaveFile* file, QCryptographicHash* hasher);
    void onMetafileInstalled(const Job& job, const QString& localPath);
    /// Re-queues a failed job after a pause. A mirror hop is not a retry of the
    /// same address, so it does not spend the job's retry budget.
    void retryLater(const Job& job, bool countRetry = true);
    void completeEntry(const QString& entryPath);
    void maybeFinish();
    /// Deletes files the pack marked as retired in "berry-retired.txt". A mod
    /// dropped from the manifest while the jar is still on disk makes the
    /// client advertise channels the server no longer has, and NeoForge then
    /// refuses the connection.
    int purgeRetired();
    void fail(const QString& message);
    /// Pack hashes applied on the last sync, in .berry-sync.json. Knowing what
    /// the pack shipped last time is what tells an untouched config apart from
    /// one the player edited.
    void loadState();
    void saveState();

    static bool readMetafile(const QString& localPath, const QString& metafilePath, Job* payload, QString* error);
    static QCryptographicHash::Algorithm algorithmFor(const QString& format);
    static QByteArray hashFile(const QString& path, const QString& format);

    QHash<QString, Entry> m_entries;
    QHash<QString, SavedFile> m_state;
    /// Pack paths of the jars in mods/ the last pass saw in the manifest.
    QStringList m_shippedMods;
    /// Metafile payloads (jars) installed during this pass, for saveState().
    QHash<QString, SavedFile> m_installed;
    QString m_statePath;
    QQueue<Job> m_queue;
    QSet<QNetworkReply*> m_replies;
    QSet<QString> m_queuedPaths;
    QSet<QString> m_doneEntries;
    QStringList m_errors;
    QString m_root;
    int m_total = 0;
    int m_completed = 0;
    int m_changes = 0;
    int m_inFlight = 0;
    int m_pendingMetafiles = 0;
    int m_pendingRetries = 0;
    /// Pack hosts tried in order when the primary one does not answer; the
    /// same files live on GitHub Pages, raw GitHub and jsDelivr.
    QStringList m_baseCandidates;
    int m_indexAttempt = 0;
    bool m_running = false;
    bool m_cancelled = false;
    int m_startCount = 0;
    bool m_indexUnreachable = false;
};

}  // namespace berry
