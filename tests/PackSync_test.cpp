// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>

#include <QCryptographicHash>

#include <berry/BerryPackSync.h>

namespace {

/// The pack hashes with sha256 over the bytes it ships.
QByteArray sha256(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

bool writeFile(const QString& root, const QString& path, const QByteArray& bytes)
{
    const QString full = QDir(root).filePath(path);
    QDir().mkpath(QFileInfo(full).absolutePath());
    QFile file(full);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(bytes) == bytes.size();
}

berry::PackSync::Entry entryFor(const QByteArray& hash, bool metafile = false)
{
    berry::PackSync::Entry entry;
    entry.hashFormat = QStringLiteral("sha256");
    entry.hash = sha256(hash);
    entry.metafile = metafile;
    return entry;
}

berry::PackSync::SavedFile savedFor(const QByteArray& hash)
{
    berry::PackSync::SavedFile saved;
    saved.hashFormat = QStringLiteral("sha256");
    saved.hash = sha256(hash);
    return saved;
}

QStringList jobPaths(const berry::PackSync::Plan& plan)
{
    QStringList paths;
    for (const auto& job : plan.jobs)
        paths.append(job.diskPath);
    paths.sort();
    return paths;
}

}  // namespace

class PackSyncTest : public QObject {
    Q_OBJECT

   private slots:
    /// A file the player edited is never overwritten: the pack's copy lands
    /// next to it as "<file>.new" instead.
    void editedConfigBecomesSidecar()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFile(dir.path(), QStringLiteral("config/jei.toml"), "player"));

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(QStringLiteral("config/jei.toml"), entryFor("pack"));

        const auto plan = berry::PackSync::planFor(dir.path(), entries, {});

        QCOMPARE(jobPaths(plan), QStringList{ QStringLiteral("config/jei.toml.new") });
        QCOMPARE(plan.jobs.first().sidecar, true);
        QVERIFY(plan.satisfied.contains(QStringLiteral("config/jei.toml")));
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("config/jei.toml.new"))));
    }

    /// Quest chapters are content, not settings: a chapter the game rewrote
    /// locally is replaced in place instead of leaving a ".new" sidecar, so
    /// players get the pack's layout after the next sync.
    void questChapterIsReplacedInPlace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString chapter = QStringLiteral("config/ftbquests/quests/chapters/first_steps.snbt");
        QVERIFY(writeFile(dir.path(), chapter, "old layout"));

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(chapter, entryFor("new layout"));

        const auto plan = berry::PackSync::planFor(dir.path(), entries, {});

        QCOMPARE(jobPaths(plan), QStringList{ chapter });
        QCOMPARE(plan.jobs.first().sidecar, false);
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(chapter + QStringLiteral(".new"))));
    }

    /// A config the pack shipped and the player did not touch is replaced in
    /// place: the state file still holds the pack's own hash.
    void untouchedConfigIsLeftAlone()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFile(dir.path(), QStringLiteral("config/fastworkbench.toml"), "same"));

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(QStringLiteral("config/fastworkbench.toml"), entryFor("pack"));

        QHash<QString, berry::PackSync::SavedFile> state;
        state.insert(QStringLiteral("config/fastworkbench.toml"), savedFor("same"));

        const auto plan = berry::PackSync::planFor(dir.path(), entries, state);

        QVERIFY(plan.jobs.isEmpty());
        QVERIFY(plan.satisfied.contains(QStringLiteral("config/fastworkbench.toml")));
    }

    /// A jar that is on the pack site is queued from the pack root, so a mirror
    /// can serve it when the primary host does not.
    void missingFileIsQueuedFromThePack()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(QStringLiteral("mods/Xaero's Minimap.jar"), entryFor("jar"));

        const auto plan = berry::PackSync::planFor(dir.path(), entries, {});

        QCOMPARE(plan.jobs.size(), 1);
        const auto& job = plan.jobs.first();
        QCOMPARE(job.diskPath, QStringLiteral("mods/Xaero's Minimap.jar"));
        QCOMPARE(job.packPath, job.diskPath);
        QCOMPARE(job.fromMetafile, false);
        QVERIFY2(job.url.path(QUrl::FullyDecoded).endsWith(QStringLiteral("/mods/Xaero's Minimap.jar")),
                 qPrintable(job.url.toString()));
    }

    /// A mod the pack stopped listing is removed, but only while the file is
    /// still byte-identical to what the pack installed.
    void droppedFileIsRemovedOnlyWhenUntouched()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFile(dir.path(), QStringLiteral("mods/Old.jar"), "old"));
        QVERIFY(writeFile(dir.path(), QStringLiteral("mods/Mine.jar"), "mine"));

        QHash<QString, berry::PackSync::SavedFile> state;
        state.insert(QStringLiteral("mods/Old.jar"), savedFor("old"));
        state.insert(QStringLiteral("mods/Mine.jar"), savedFor("was"));

        const auto plan = berry::PackSync::planFor(dir.path(), {}, state);

        QCOMPARE(plan.removed, QStringList{ QStringLiteral("mods/Old.jar") });
        QVERIFY(QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("mods/Mine.jar"))));
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("mods/Old.jar"))));
    }

    /// The launch check keeps exactly the jars the manifest ships: jars listed
    /// as pack files and jars a metafile points at, but not configs and not the
    /// ".pw.toml" metadata itself.
    void shippedModJarsCoverEntriesAndMetafiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QByteArray metafile = "filename = \"Foo-1.0.jar\"\n"
                                    "[download]\n"
                                    "url = \"https://example.invalid/Foo-1.0.jar\"\n"
                                    "hash = \"00\"\n"
                                    "hash-format = \"sha256\"\n";
        QVERIFY(writeFile(dir.path(), QStringLiteral(".berry/meta/mods/foo.pw.toml"), metafile));

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(QStringLiteral("mods/bar.jar"), entryFor("bar"));
        entries.insert(QStringLiteral("mods/foo.pw.toml"), entryFor(metafile, true));
        entries.insert(QStringLiteral("config/jei.toml"), entryFor("config"));

        auto plan = berry::PackSync::planFor(dir.path(), entries, {});
        plan.shippedMods.sort();

        QCOMPARE(plan.shippedMods, (QStringList{ QStringLiteral("mods/Foo-1.0.jar"), QStringLiteral("mods/bar.jar") }));
    }

    /// A manifest may not write outside the game folder.
    void pathsOutsideTheInstanceAreRejected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        QHash<QString, berry::PackSync::Entry> entries;
        entries.insert(QStringLiteral("../../Startup/evil.exe"), entryFor("evil"));
        entries.insert(QStringLiteral("C:/Windows/evil.dll"), entryFor("evil"));

        const auto plan = berry::PackSync::planFor(dir.path(), entries, {});

        QVERIFY2(plan.jobs.isEmpty(), qPrintable(jobPaths(plan).join(QLatin1Char(','))));
        QCOMPARE(plan.errors.size(), 2);
    }
};

QTEST_GUILESS_MAIN(PackSyncTest)

#include "PackSync_test.moc"
