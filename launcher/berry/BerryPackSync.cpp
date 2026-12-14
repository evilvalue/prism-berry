// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryPackSync.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QTimer>
#include <QtConcurrent>

#include <toml++/toml.h>

#include <optional>
#include <string>
#include <string_view>

#include "Application.h"
#include "StringUtils.h"
#include "berry/BerryConfig.h"

namespace berry {

namespace {
constexpr int kMaxParallelDownloads = 4;
constexpr int kMaxDownloadRetries = 2;

/// Packwiz paths are relative to the game folder. Neither a broken nor a
/// hostile index may escape it: "..\..\Startup\evil.exe" must never be
/// written outside the instance.
bool isSafeRelativePath(const QString& path)
{
    if (path.isEmpty() || path.contains(QLatin1Char('\\')) || path.contains(QLatin1Char(':')))
        return false;
    const QString clean = QDir::cleanPath(path);
    if (clean.isEmpty() || clean == QLatin1String(".") || clean == QLatin1String(".."))
        return false;
    if (clean.startsWith(QLatin1String("../")) || clean.startsWith(QLatin1Char('/')))
        return false;
    return true;
}

/// packwiz keeps a metafile next to every jar it manages. A ".pw.toml" in the
/// instance's mods folder is project metadata, not a mod: NeoForge ignores it,
/// but Prism's mod page and its "add mod" flow treat it as a broken file, and a
/// developer installing a mod from the instance editor hits it every time. Mod
/// metafiles are therefore kept in a private cache outside mods/.
bool isModMetafile(const QString& path)
{
    return path.startsWith(QLatin1String("mods/")) && path.endsWith(QLatin1String(".pw.toml"));
}

QString metafileCachePath(const QString& entryPath)
{
    return QStringLiteral(".berry/meta/") + entryPath;
}

/// The same pack file on another host. A mirror that answered for the manifest
/// may still refuse single files (jsDelivr answers 403 for jars), so such a
/// file is fetched from the next host instead of failing the whole update.
QUrl packFileUrlOn(const QString& base, const QString& relativePath)
{
    const QString root = base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/');
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(relativePath, QByteArrayLiteral("/")));
    return QUrl(root + encoded);
}

/// Files Minecraft itself writes settings into. The pack ships their defaults
/// for a fresh install only: replacing them on every sync would wipe everything
/// the player changed in game (and did, on each launch and after each exit).
bool isPlayerOwnedPath(const QString& path)
{
    const QString lower = path.toLower();

    static const QStringList exact{
        QStringLiteral("options.txt"),          QStringLiteral("optionsof.txt"),
        QStringLiteral("optionsshaders.txt"),   QStringLiteral("servers.dat"),
        QStringLiteral("servers.dat_old"),      QStringLiteral("keybindings.txt"),
        QStringLiteral("usercache.json"),       QStringLiteral("usernamecache.json"),
        QStringLiteral("realms_persistence.json"),
    };
    if (exact.contains(lower))
        return true;

    static const QStringList prefixes{
        QStringLiteral("config/"),       QStringLiteral("defaultconfigs/"),
        QStringLiteral("saves/"),        QStringLiteral("screenshots/"),
        QStringLiteral("logs/"),         QStringLiteral("crash-reports/"),
        QStringLiteral("local/"),        QStringLiteral("Distant_Horizons_server_data/"),
    };
    for (const QString& prefix : prefixes) {
        if (lower.startsWith(prefix))
            return true;
    }
    return false;
}

/// Player data that the pack may once have shipped but must never take away:
/// worlds, screenshots and logs are the player's own files by definition.
bool isPlayerDataPath(const QString& path)
{
    static const QStringList prefixes{
        QStringLiteral("saves/"),       QStringLiteral("screenshots/"), QStringLiteral("logs/"),
        QStringLiteral("crash-reports/"), QStringLiteral("local/"),       QStringLiteral("Distant_Horizons_server_data/"),
    };
    const QString lower = path.toLower();
    for (const QString& prefix : prefixes) {
        if (lower.startsWith(prefix))
            return true;
    }
    return false;
}

/// The only configs the pack is allowed to overwrite on update: those of the
/// mods we ship ourselves (berryauth and friends). Everything else under
/// config/ belongs to the player once the pack has installed it the first time.
/// A mod the pack marks as server-only must not stay in the client's mods/:
/// NeoForge then loads a dedicated-server mod and refuses to start. Move our
/// copy into berry-off/ instead of deleting it, so it can be restored if the
/// author changes the side back.
void retireServerOnlyMods(const QString& root, const QString& diskPath)
{
    if (diskPath.isEmpty() || !diskPath.startsWith(QLatin1String("mods/")) ||
        diskPath.count(QLatin1Char('/')) != 1)
        return;
    const QString source = QDir(root).filePath(diskPath);
    if (!QFileInfo::exists(source))
        return;

    const QString target = QDir(root).filePath(QStringLiteral("berry-off/server-only/") +
                                               QFileInfo(diskPath).fileName());
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (QFileInfo::exists(target))
        QFile::remove(target);
    if (!QFile::rename(source, target))
        qWarning().noquote() << QStringLiteral("BerryTrip sync: не удалось убрать серверный мод %1").arg(diskPath);
}

bool isBerryOwnedConfig(const QString& path)
{
    const QString lower = path.toLower();
    if (!lower.startsWith(QLatin1String("config/")))
        return false;
    // The token and the pending link are player credentials, not settings.
    if (lower.contains(QLatin1String("token")) || lower.contains(QLatin1String("link")))
        return false;
    // The quest book is content, not a setting. FTB Quests rewrites the chapter
    // files on world save, which makes every local copy look player-edited; the
    // usual rule would leave each update as "<file>.new" and players would keep
    // the old layout forever. The pack owns this folder and replaces it in place.
    if (lower.startsWith(QLatin1String("config/ftbquests/quests/")))
        return true;
    return lower.startsWith(QLatin1String("config/berryauth")) || lower.startsWith(QLatin1String("config/berrytrip"));
}
}

PackSync::PackSync(QObject* parent) : QObject(parent) {}

void PackSync::start()
{
    if (m_running)
        return;

    ++m_startCount;
    m_cancelled = false;

    m_root = Config::gameRoot();
    if (m_root.isEmpty()) {
        emit finished(false, QStringLiteral("Не найдена папка игры инстанса"));
        return;
    }

    m_entries.clear();
    m_installed.clear();
    m_shippedMods.clear();
    m_queue.clear();
    m_queuedPaths.clear();
    m_doneEntries.clear();
    m_errors.clear();
    m_total = 0;
    m_completed = 0;
    m_changes = 0;
    m_inFlight = 0;
    m_pendingMetafiles = 0;
    m_pendingRetries = 0;
    m_indexUnreachable = false;
    m_running = true;
    m_indexAttempt = 0;
    m_baseCandidates = { Config::packBaseUrlValue(),
                         QStringLiteral("https://raw.githubusercontent.com/evilvalue/berry/main/"),
                         QStringLiteral("https://cdn.jsdelivr.net/gh/evilvalue/berry@main/") };
    // Test hook (BERRY_PACK_NO_MIRRORS): leaves only the configured base, so an
    // unreachable BERRY_PACK_BASE really goes down the "site is down" path
    // instead of being rescued by a mirror.
    if (qEnvironmentVariableIsSet("BERRY_PACK_NO_MIRRORS"))
        m_baseCandidates = { Config::packBaseUrlValue() };

    loadState();
    fetchIndex();
}

void PackSync::abort()
{
    if (!m_running)
        return;

    m_cancelled = true;
    m_running = false;
    m_queue.clear();
    m_pendingRetries = 0;
    const auto replies = m_replies;
    m_replies.clear();
    for (auto* reply : replies)
        reply->abort();

    emit finished(false, QStringLiteral("Обновление отменено"));
}

void PackSync::fail(const QString& message)
{
    m_errors.append(message);
    qWarning() << "BerryTrip sync:" << message;
}

void PackSync::fetchIndex()
{
    // Two attempts per host, then the next mirror. A provider that blocks or
    // throttles Pages, or a single dropped connection here, used to abort the
    // whole update and leave the player on an old build with no explanation.
    constexpr int kAttemptsPerHost = 2;

    QNetworkRequest request(Config::packIndexUrl());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    const int attempt = m_indexAttempt;
    auto* reply = APPLICATION->network()->get(request);
    m_replies.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt] {
        m_replies.remove(reply);
        reply->deleteLater();
        if (!m_running)
            return;

        if (reply->error() != QNetworkReply::NoError) {
            const int nextAttempt = attempt + 1;
            if (nextAttempt < m_baseCandidates.size() * kAttemptsPerHost) {
                const int nextHost = nextAttempt / kAttemptsPerHost;
                if (nextHost != attempt / kAttemptsPerHost) {
                    Config::setPackBaseUrl(m_baseCandidates.at(nextHost));
                    qWarning().noquote() << QStringLiteral("BerryTrip: манифест недоступен, пробую зеркало %1")
                                                .arg(m_baseCandidates.at(nextHost));
                }
                m_indexAttempt = nextAttempt;
                QTimer::singleShot(1200, this, [this] {
                    if (m_running)
                        fetchIndex();
                });
                return;
            }

            m_running = false;
            m_indexUnreachable = true;
            emit finished(false, QStringLiteral("Не удалось скачать манифест обновления: %1. Проверьте интернет "
                                                "(и антивирус: он не должен блокировать BerryTrip).")
                                         .arg(reply->errorString()));
            return;
        }

        parseIndex(reply->readAll());
    });
}

bool PackSync::hasInstalledState() const
{
    if (m_root.isEmpty())
        return false;
    return QFileInfo::exists(QDir(m_root).filePath(QStringLiteral(".berry-sync.json")));
}

QStringList PackSync::shippedModJars() const
{
    // The cleanup only walks mods/, so the folder is not part of the answer.
    QStringList names;
    for (const QString& path : m_shippedMods) {
        const QString name = QFileInfo(path).fileName();
        if (!name.isEmpty() && !names.contains(name))
            names.append(name);
    }
    return names;
}

void PackSync::parseIndex(const QByteArray& data)
{
    toml::table index;
    try {
        index = toml::parse(std::string_view(data.constData(), static_cast<size_t>(data.size())));
    } catch (const toml::parse_error& error) {
        m_running = false;
        emit finished(false, QStringLiteral("Манифест повреждён: %1").arg(QString::fromStdString(std::string(error.description()))));
        return;
    }

    const auto defaultFormat = index["hash-format"].value<std::string>().value_or("sha256");
    const auto* files = index["files"].as_array();
    if (!files || files->empty()) {
        m_running = false;
        emit finished(false, QStringLiteral("В манифесте нет списка файлов"));
        return;
    }

    for (const auto& node : *files) {
        const auto* file = node.as_table();
        if (!file)
            continue;

        const auto path = (*file)["file"].value<std::string>();
        const auto hash = (*file)["hash"].value<std::string>();
        if (!path || !hash)
            continue;

        const QString entryPath = QString::fromStdString(*path);
        Entry entry;
        entry.hashFormat = QString::fromStdString((*file)["hash-format"].value<std::string>().value_or(defaultFormat));
        entry.hash = QByteArray::fromHex(QByteArray::fromStdString(*hash).toLower());
        entry.metafile = (*file)["metafile"].value_or(false);
        if (!isSafeRelativePath(entryPath)) {
            fail(QStringLiteral("%1: путь вне папки игры, файл пропущен").arg(entryPath));
            continue;
        }
        // An entry without a usable hash would compare equal to every
        // unreadable file and be reported as satisfied forever.
        if (entry.hash.isEmpty()) {
            fail(QStringLiteral("%1: пустая контрольная сумма, файл пропущен").arg(entryPath));
            continue;
        }
        m_entries.insert(entryPath, entry);
    }

    if (m_entries.isEmpty()) {
        m_running = false;
        emit finished(false, QStringLiteral("Манифест не содержит файлов"));
        return;
    }

    m_total = static_cast<int>(m_entries.size());
    scanLocalFiles();
}

void PackSync::scanLocalFiles()
{
    const QString root = m_root;
    const auto entries = m_entries;
    const auto state = m_state;

    auto* watcher = new QFutureWatcher<Plan>(this);
    connect(watcher, &QFutureWatcher<Plan>::finished, this, [this, watcher] {
        const Plan plan = watcher->result();
        watcher->deleteLater();
        if (!m_running)
            return;

        for (const QString& error : plan.errors)
            fail(error);
        m_shippedMods = plan.shippedMods;
        m_changes += plan.removed.size();
        for (const QString& path : plan.removed)
            qInfo().noquote() << QStringLiteral("BerryTrip sync: удалён %1").arg(path);
        // Record jars that were already on disk, so dropping the mod later can
        // find them again instead of leaving them to break the connection.
        for (auto it = plan.known.cbegin(); it != plan.known.cend(); ++it)
            m_installed.insert(it.key(), it.value());
        for (const QString& path : plan.satisfied)
            completeEntry(path);
        for (const Job& job : plan.jobs)
            enqueue(job);

        startNextDownloads();
        maybeFinish();
    });

    // Hashing the whole game folder and every .pw.toml used to run on the UI
    // thread, which froze the window for seconds on a large pack.
    watcher->setFuture(QtConcurrent::run([root, entries, state] { return buildPlan(root, entries, state); }));
}

PackSync::Plan PackSync::planFor(const QString& root, const QHash<QString, Entry>& entries,
                                 const QHash<QString, SavedFile>& state)
{
    return buildPlan(root, entries, state);
}

PackSync::Plan PackSync::buildPlan(const QString& root, const QHash<QString, Entry>& entries,
                                   const QHash<QString, SavedFile>& state)
{
    Plan plan;
    QSet<QString> queued;
    const auto add = [&](const Job& job) {
        if (queued.contains(job.diskPath))
            return false;
        queued.insert(job.diskPath);
        plan.jobs.append(job);
        return true;
    };
    // Optional client mods are not deleted when the player turns them off:
    // Tweaks moves the jar to berry-off/. The pack still lists that jar, so
    // without this check every launch downloaded it again into mods/ only for
    // Tweaks to move it back after the sync. A matching copy in berry-off is
    // just as good as one in mods/ for the purpose of "the pack is installed".
    const auto matchesDisabledCopy = [&root](const QString& diskPath, const QString& hashFormat,
                                             const QByteArray& hash) {
        if (!diskPath.startsWith(QLatin1String("mods/")) || diskPath.count(QLatin1Char('/')) != 1)
            return false;
        const QString disabled = QDir(root).filePath(QStringLiteral("berry-off/") + QFileInfo(diskPath).fileName());
        return QFileInfo::exists(disabled) && hashFile(disabled, hashFormat) == hash;
    };

    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (it->metafile)
            continue;

        // Every jar the manifest puts into mods/, whether or not this folder
        // already has it: the launch check keeps exactly these.
        const QString lowerEntry = it.key().toLower();
        if (lowerEntry.startsWith(QLatin1String("mods/")) && lowerEntry.endsWith(QLatin1String(".jar")))
            plan.shippedMods.append(it.key());

        // parseIndex() already drops such an entry, but the plan itself must
        // never contain a write outside the game folder: it is the last place
        // that decides what lands on disk.
        if (!isSafeRelativePath(it.key())) {
            plan.errors.append(QStringLiteral("%1: путь вне папки игры, файл пропущен").arg(it.key()));
            continue;
        }

        // Minecraft's own settings files. The pack ships them for a fresh
        // install, but a game folder that already has a world must never get
        // them written again: the pack's copy has no key bindings, and the game
        // then saved a full file with every control back to default. Skip them
        // whether or not the file exists.
        static const QStringList gameSettings{
            QStringLiteral("options.txt"), QStringLiteral("optionsof.txt"),
            QStringLiteral("optionsshaders.txt"), QStringLiteral("keybindings.txt"),
        };
        if (gameSettings.contains(it.key().toLower())) {
            plan.satisfied.append(it.key());
            continue;
        }

        const QString path = QDir(root).filePath(it.key());
        if (isPlayerOwnedPath(it.key()) && QFileInfo::exists(path)) {
            const QByteArray local = hashFile(path, it->hashFormat);
            const auto previous = state.constFind(it.key());
            const bool untouched = previous != state.cend() && previous->hashFormat == it->hashFormat &&
                                   previous->hash == local;
            plan.satisfied.append(it.key());

            if (local != it->hash) {
                if (isBerryOwnedConfig(it.key())) {
                    // Our own mods' settings follow the pack: they are ours to
                    // change, not the player's.
                    Job job;
                    job.kind = Job::Kind::Blob;
                    job.entryPath = it.key();
                    job.diskPath = it.key();
                    job.url = Config::packFileUrl(it.key());
                    job.packPath = it.key();
                    job.hashFormat = it->hashFormat;
                    job.hash = it->hash;
                    add(job);
                } else if (!untouched) {
                    // Edited by the player: keep their file and drop the pack's
                    // version next to it as "<file>.new".
                    const QString sidecarPath = it.key() + QStringLiteral(".new");
                    const QString sidecarFull = QDir(root).filePath(sidecarPath);
                    if (!QFileInfo::exists(sidecarFull) || hashFile(sidecarFull, it->hashFormat) != it->hash) {
                        Job job;
                        job.kind = Job::Kind::Blob;
                        job.sidecar = true;
                        job.diskPath = sidecarPath;
                        job.url = Config::packFileUrl(it.key());
                        job.packPath = it.key();
                        job.hashFormat = it->hashFormat;
                        job.hash = it->hash;
                        add(job);
                    }
                }
            }
            continue;
        }
        if (hashFile(path, it->hashFormat) == it->hash) {
            plan.satisfied.append(it.key());
            continue;
        }
        if (matchesDisabledCopy(it.key(), it->hashFormat, it->hash)) {
            plan.satisfied.append(it.key());
            continue;
        }

        Job job;
        job.kind = Job::Kind::Blob;
        job.entryPath = it.key();
        job.diskPath = it.key();
        job.url = Config::packFileUrl(it.key());
        job.packPath = it.key();
        job.hashFormat = it->hashFormat;
        job.hash = it->hash;
        add(job);
    }

    // Jars the manifest still points at. The state records payloads as well,
    // so without this the removal pass below would read a shipped jar as a
    // leftover and re-download it on every launch.
    QSet<QString> shippedPayloads;

    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (!it->metafile)
            continue;
        const bool cached = isModMetafile(it.key());
        const QString localPath = QDir(root).filePath(cached ? metafileCachePath(it.key()) : it.key());

        // Launchers before this change dropped the metafile into mods/. Move the
        // pack's current copy into the cache instead of downloading it again.
        if (cached && !QFileInfo::exists(localPath)) {
            const QString legacy = QDir(root).filePath(it.key());
            if (QFileInfo::exists(legacy)) {
                if (hashFile(legacy, it->hashFormat) == it->hash) {
                    QDir().mkpath(QFileInfo(localPath).absolutePath());
                    QFile::rename(legacy, localPath);
                } else {
                    QFile::remove(legacy);
                }
            }
        }

        const bool metafileOk = QFileInfo::exists(localPath) && hashFile(localPath, it->hashFormat) == it->hash;

        if (metafileOk) {
            Job payload;
            QString error;
            if (readMetafile(localPath, it.key(), &payload, &error)) {
                if (payload.serverOnly) {
                    // Dedicated-server mod (packwiz "side = server"): keep the
                    // metafile, never download its jar into a client instance,
                    // and move one an older sync installed out of the way.
                    retireServerOnlyMods(root, payload.diskPath);
                    plan.satisfied.append(it.key());
                    continue;
                }
                const QString payloadPath = QDir(root).filePath(payload.diskPath);
                shippedPayloads.insert(payload.diskPath);
                if (QFileInfo::exists(payloadPath))
                    plan.known.insert(payload.diskPath, SavedFile{ payload.hashFormat, payload.hash });
                if (isPlayerOwnedPath(payload.diskPath) && QFileInfo::exists(payloadPath)) {
                    plan.satisfied.append(it.key());
                    continue;
                }
                if (hashFile(payloadPath, payload.hashFormat) == payload.hash ||
                    matchesDisabledCopy(payload.diskPath, payload.hashFormat, payload.hash)) {
                    plan.satisfied.append(it.key());
                    continue;
                }
                payload.entryPath = it.key();
                if (!add(payload)) {
                    // The same payload is already queued by its own index entry.
                    plan.satisfied.append(it.key());
                }
                continue;
            }
            plan.errors.append(QStringLiteral("%1: %2").arg(it.key(), error));
        }

        Job job;
        job.kind = Job::Kind::Metafile;
        job.entryPath = it.key();
        job.diskPath = cached ? metafileCachePath(it.key()) : it.key();
        job.url = Config::packFileUrl(it.key());
        job.packPath = it.key();
        job.hashFormat = it->hashFormat;
        job.hash = it->hash;
        add(job);
    }

    // Metafile payloads are not index entries, but they are just as much part
    // of the pack's mods/ folder.
    for (const QString& path : shippedPayloads) {
        const QString lower = path.toLower();
        if (lower.startsWith(QLatin1String("mods/")) && lower.endsWith(QLatin1String(".jar")) &&
            !plan.shippedMods.contains(path))
            plan.shippedMods.append(path);
    }

    // Files the pack shipped once and silently stopped listing. Only a file
    // still byte-identical to what the pack installed is removed: a jar the
    // player replaced with another version is theirs now, and configs are never
    // removed at all (the player tunes them).
    for (auto it = state.cbegin(); it != state.cend(); ++it) {
        if (entries.contains(it.key()) || shippedPayloads.contains(it.key()) || !isSafeRelativePath(it.key()))
            continue;
        if (isPlayerDataPath(it.key()))
            continue;
        if (isPlayerOwnedPath(it.key()) && !isBerryOwnedConfig(it.key()))
            continue;

        const QString full = QDir(root).filePath(it.key());
        if (!QFileInfo::exists(full))
            continue;
        if (hashFile(full, it->hashFormat) != it->hash)
            continue;
        if (QFile::remove(full))
            plan.removed.append(it.key());

        // The pack's copy of an edited config lives next to it as ".new".
        const QString sidecar = full + QStringLiteral(".new");
        if (QFileInfo::exists(sidecar) && hashFile(sidecar, it->hashFormat) == it->hash)
            QFile::remove(sidecar);
    }

    // Anything still in mods/ as .pw.toml is leftover metadata (an old sync, a
    // copy that could not be moved). It is never a player file and it breaks
    // installing mods from the instance editor, so drop it.
    const QDir modsDir(QDir(root).filePath(QStringLiteral("mods")));
    const QStringList leftovers = modsDir.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files, QDir::Name);
    for (const QString& name : leftovers) {
        if (QFile::remove(modsDir.filePath(name)))
            plan.removed.append(QStringLiteral("mods/") + name);
    }

    return plan;
}

void PackSync::enqueue(const Job& job)
{
    if (m_queuedPaths.contains(job.diskPath))
        return;
    m_queuedPaths.insert(job.diskPath);
    m_queue.enqueue(job);
}

void PackSync::startNextDownloads()
{
    while (m_running && m_inFlight < kMaxParallelDownloads && !m_queue.isEmpty())
        startDownload(m_queue.dequeue());
}

void PackSync::startDownload(const Job& job)
{
    if (!isSafeRelativePath(job.diskPath)) {
        fail(QStringLiteral("%1: путь вне папки игры").arg(job.diskPath));
        completeEntry(job.entryPath);
        startNextDownloads();
        maybeFinish();
        return;
    }

    const QString target = QDir(m_root).filePath(job.diskPath);
    QDir().mkpath(QFileInfo(target).absolutePath());

    auto* file = new QSaveFile(target);
    if (!file->open(QIODevice::WriteOnly)) {
        delete file;
        fail(QStringLiteral("%1: %2").arg(job.diskPath, tr("не удалось открыть файл для записи")));
        completeEntry(job.entryPath);
        startNextDownloads();
        maybeFinish();
        return;
    }

    auto* hasher = new QCryptographicHash(algorithmFor(job.hashFormat));

    QNetworkRequest request(job.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    auto* reply = APPLICATION->network()->get(request);
    m_replies.insert(reply);
    ++m_inFlight;

    connect(reply, &QNetworkReply::readyRead, this, [reply, file, hasher] {
        const QByteArray chunk = reply->readAll();
        file->write(chunk);
        hasher->addData(chunk);
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, job, file, hasher] { onReplyFinished(reply, job, file, hasher); });
}

void PackSync::onReplyFinished(QNetworkReply* reply, const Job& job, QSaveFile* file, QCryptographicHash* hasher)
{
    --m_inFlight;
    m_replies.remove(reply);
    reply->deleteLater();

    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty()) {
        file->write(tail);
        hasher->addData(tail);
    }
    const QByteArray actual = hasher->result();
    delete hasher;

    if (!m_running) {
        file->cancelWriting();
        delete file;
        return;
    }

    QString error;
    if (reply->error() != QNetworkReply::NoError) {
        error = reply->errorString();
    } else if (actual != job.hash) {
        error = tr("не совпала контрольная сумма");
    } else if (!file->commit()) {
        error = file->errorString();
    }
    delete file;

    if (!error.isEmpty()) {
        // The file is on every mirror, and one of them may refuse it while the
        // others serve it. Try the next host before the file counts as failed.
        if (!job.packPath.isEmpty() && job.mirror + 1 < m_baseCandidates.size()) {
            Job retry = job;
            ++retry.mirror;
            retry.url = packFileUrlOn(m_baseCandidates.at(retry.mirror), retry.packPath);
            qWarning().noquote() << QStringLiteral("BerryTrip sync: %1 недоступен (%2), пробую зеркало %3")
                                        .arg(job.diskPath, error, m_baseCandidates.at(retry.mirror));
            retryLater(retry, false);
            startNextDownloads();
            maybeFinish();
            return;
        }
        fail(QStringLiteral("%1: %2").arg(job.diskPath, error));
        if (job.retries < kMaxDownloadRetries) {
            // One dropped connection or a file briefly locked by antivirus
            // must not fail the whole pack update for the player.
            m_errors.removeLast();
            retryLater(job);
            startNextDownloads();
            maybeFinish();
            return;
        }
        completeEntry(job.entryPath);
        startNextDownloads();
        maybeFinish();
        return;
    }

    ++m_changes;
    if (job.kind == Job::Kind::Metafile) {
        onMetafileInstalled(job, QDir(m_root).filePath(job.diskPath));
    } else {
        // Remember the jar itself, not only its metafile: that is what lets a
        // later sync delete a mod the pack dropped.
        if (job.fromMetafile)
            m_installed.insert(job.diskPath, { job.hashFormat, job.hash });
        completeEntry(job.entryPath);
    }

    startNextDownloads();
    maybeFinish();
}

void PackSync::onMetafileInstalled(const Job& job, const QString& localPath)
{
    ++m_pendingMetafiles;
    const QString root = m_root;

    auto* watcher = new QFutureWatcher<MetafileResult>(this);
    connect(watcher, &QFutureWatcher<MetafileResult>::finished, this, [this, watcher, job] {
        const MetafileResult result = watcher->result();
        watcher->deleteLater();
        if (m_pendingMetafiles > 0)
            --m_pendingMetafiles;
        if (!m_running)
            return;

        if (!result.ok) {
            fail(QStringLiteral("%1: %2").arg(job.diskPath, result.error));
            completeEntry(job.entryPath);
        } else if (result.payloadReady) {
            completeEntry(job.entryPath);
        } else if (m_queuedPaths.contains(result.payload.diskPath)) {
            // Another metafile already queued the same payload; still account for this entry.
            completeEntry(job.entryPath);
        } else {
            enqueue(result.payload);
        }

        startNextDownloads();
        maybeFinish();
    });

    // Parsing a downloaded metafile and hashing its jar are also file work;
    // keep them off the UI thread.
    watcher->setFuture(QtConcurrent::run([root, localPath, job] {
        MetafileResult result;
        Job payload;
        QString error;
        // The cache path is not the pack path: the jar goes next to the mod's
        // index entry (mods/), not next to the cached metafile.
        const QString metafilePath = job.entryPath.isEmpty() ? job.diskPath : job.entryPath;
        if (!readMetafile(localPath, metafilePath, &payload, &error)) {
            result.error = error;
            return result;
        }
        if (payload.serverOnly) {
            retireServerOnlyMods(root, payload.diskPath);
            result.ok = true;
            result.payloadReady = true;
            return result;
        }

        payload.entryPath = job.entryPath;
        result.ok = true;
        result.payload = payload;
        const QString payloadPath = QDir(root).filePath(payload.diskPath);
        result.payloadReady = QFileInfo::exists(payloadPath) && hashFile(payloadPath, payload.hashFormat) == payload.hash;
        return result;
    }));
}

void PackSync::completeEntry(const QString& entryPath)
{
    if (!m_running || entryPath.isEmpty() || m_doneEntries.contains(entryPath))
        return;

    m_doneEntries.insert(entryPath);
    ++m_completed;
    emit progress(m_completed, m_total, entryPath);
}

void PackSync::retryLater(const Job& job, bool countRetry)
{
    Job retry = job;
    if (countRetry)
        ++retry.retries;
    ++m_pendingRetries;
    m_queuedPaths.remove(job.diskPath);

    QTimer::singleShot(1500, this, [this, retry] {
        if (m_pendingRetries > 0)
            --m_pendingRetries;
        if (!m_running)
            return;
        enqueue(retry);
        startNextDownloads();
        maybeFinish();
    });
}

void PackSync::maybeFinish()
{
    if (!m_running || !m_queue.isEmpty() || m_inFlight > 0 || m_pendingMetafiles > 0 || m_pendingRetries > 0)
        return;

    m_running = false;
    if (m_errors.isEmpty()) {
        m_changes += purgeRetired();
        saveState();
        if (m_changes > 0)
            emit updated(m_changes);
        emit finished(true, QString());
    }
    else
        emit finished(false, m_errors.join(QLatin1Char('\n')));
}

int PackSync::purgeRetired()
{
    // The list itself is part of the pack, so it was downloaded just now and is
    // always the pack's current opinion of what must not stay installed.
    QFile list(QDir(m_root).filePath(QStringLiteral("berry-retired.txt")));
    if (!list.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;

    int removed = 0;

    const QStringList lines = QString::fromUtf8(list.readAll()).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;

        // "path" alone is enough, "path sha512:<hex>" additionally requires the
        // file to be exactly the one the pack used to ship. Paths may contain
        // spaces (emote names do), so only a trailing " sha...:<hex>" is a hash.
        QString path = line;
        QString spec;
        const int hashAt = line.lastIndexOf(QStringLiteral(" sha"));
        if (hashAt > 0) {
            const QString candidate = line.mid(hashAt + 1).trimmed();
            const int colon = candidate.indexOf(QLatin1Char(':'));
            if (colon > 0 && candidate.left(colon).startsWith(QLatin1String("sha"))) {
                path = line.left(hashAt).trimmed();
                spec = candidate;
            }
        }
        if (path.isEmpty() || !isSafeRelativePath(path))
            continue;
        // Shipped by the current pack (as an entry or as a metafile payload):
        // a stale retired line must not take it away.
        if (m_entries.contains(path) || m_installed.contains(path))
            continue;

        const QString full = QDir(m_root).filePath(path);
        if (!QFileInfo::exists(full))
            continue;

        if (!spec.isEmpty()) {
            const int colon = spec.indexOf(QLatin1Char(':'));
            if (colon <= 0)
                continue;
            const QByteArray expected = QByteArray::fromHex(spec.mid(colon + 1).toLower().toLatin1());
            if (expected.isEmpty() || hashFile(full, spec.left(colon)) != expected)
                continue;  // replaced by the player: not ours to delete
        }

        if (QFile::remove(full)) {
            qInfo().noquote() << QStringLiteral("BerryTrip sync: удалён устаревший файл %1").arg(path);
            ++removed;
        }
    }
    return removed;
}

bool PackSync::readMetafile(const QString& localPath, const QString& metafilePath, Job* payload, QString* error)
{
    toml::table table;
    try {
        table = toml::parse_file(StringUtils::toStdString(localPath));
    } catch (const toml::parse_error& parseError) {
        *error = QString::fromStdString(std::string(parseError.description()));
        return false;
    } catch (const std::exception& exception) {
        *error = QString::fromUtf8(exception.what());
        return false;
    }

    const auto filename = table["filename"].value<std::string>();
    const auto* download = table["download"].as_table();
    if (!filename || filename->empty() || !download) {
        *error = QStringLiteral("метафайл не содержит filename или [download]");
        return false;
    }

    // packwiz marks dedicated-server mods with side = "server". The client
    // launcher must not install them: the server already has its own copy.
    const auto side = table["side"].value<std::string>();
    if (side && *side == "server") {
        payload->serverOnly = true;
        payload->kind = Job::Kind::Blob;
        // Where the jar would live, so an older install can be retired above.
        const QString dir = QFileInfo(metafilePath).path();
        const QString fileName = QString::fromStdString(*filename);
        payload->diskPath =
            (dir.isEmpty() || dir == QLatin1String(".")) ? fileName : dir + QLatin1Char('/') + fileName;
        return true;
    }

    const auto url = (*download)["url"].value<std::string>();
    const auto hash = (*download)["hash"].value<std::string>();
    if (!url || !hash) {
        *error = QStringLiteral("в метафайле нет url или hash");
        return false;
    }

    const QString dir = QFileInfo(metafilePath).path();
    const QString fileName = QString::fromStdString(*filename);

    payload->kind = Job::Kind::Blob;
    payload->fromMetafile = true;
    payload->diskPath = (dir.isEmpty() || dir == QLatin1String(".")) ? fileName : dir + QLatin1Char('/') + fileName;
    if (!isSafeRelativePath(payload->diskPath)) {
        *error = QStringLiteral("файл мода лежит вне папки игры");
        return false;
    }

    const QUrl downloadUrl(QString::fromStdString(*url));
    if (downloadUrl.scheme() != QLatin1String("https") && downloadUrl.scheme() != QLatin1String("http")) {
        *error = QStringLiteral("недопустимый адрес загрузки");
        return false;
    }
    payload->url = downloadUrl;
    payload->hashFormat = QString::fromStdString((*download)["hash-format"].value<std::string>().value_or("sha512"));
    payload->hash = QByteArray::fromHex(QByteArray::fromStdString(*hash).toLower());
    return true;
}

QCryptographicHash::Algorithm PackSync::algorithmFor(const QString& format)
{
    const QString normalized = format.trimmed().toLower();
    if (normalized == QLatin1String("sha512"))
        return QCryptographicHash::Sha512;
    if (normalized == QLatin1String("sha1"))
        return QCryptographicHash::Sha1;
    if (normalized == QLatin1String("md5"))
        return QCryptographicHash::Md5;
    return QCryptographicHash::Sha256;
}

QByteArray PackSync::hashFile(const QString& path, const QString& format)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QCryptographicHash hash(algorithmFor(format));
    if (!hash.addData(&file))
        return {};
    return hash.result();
}

void PackSync::loadState()
{
    m_state.clear();
    m_statePath = QDir(m_root).filePath(QStringLiteral(".berry-sync.json"));
    QFile file(m_statePath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const auto json = QJsonDocument::fromJson(file.readAll()).object();
    const auto files = json.value(QStringLiteral("files")).toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        const QString value = it.value().toString();
        SavedFile saved;
        // Version 1 wrote bare sha256 hex; version 2 prefixes the format so a
        // file dropped from the manifest can still be verified.
        const int colon = value.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            saved.hashFormat = value.left(colon);
            saved.hash = QByteArray::fromHex(value.mid(colon + 1).toLatin1());
        } else {
            saved.hash = QByteArray::fromHex(value.toLatin1());
        }
        if (!saved.hash.isEmpty())
            m_state.insert(it.key(), saved);
    }
}

void PackSync::saveState()
{
    QJsonObject files;
    const auto put = [&files](const QString& path, const QString& format, const QByteArray& hash) {
        files.insert(path, format + QLatin1Char(':') + QString::fromLatin1(hash.toHex()));
    };
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        put(it.key(), it->hashFormat, it->hash);
    for (auto it = m_installed.cbegin(); it != m_installed.cend(); ++it) {
        if (!m_entries.contains(it.key()))
            put(it.key(), it->hashFormat, it->hash);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 2);
    root.insert(QStringLiteral("files"), files);

    QSaveFile file(m_statePath);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.commit();
}

}  // namespace berry
