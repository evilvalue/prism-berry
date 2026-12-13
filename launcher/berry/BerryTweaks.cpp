// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryTweaks.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QSaveFile>
#include <QSettings>

#include <utility>

#include "Application.h"
#include "berry/BerryConfig.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace berry {

// Defined below, next to the file writers they belong to.
bool setOptionValue(QStringList& lines, const QString& key, const QString& value);
bool applyLowOptions(const QString& path);
bool applyLowSodium(const QString& path);

namespace {

constexpr auto OffDirName = "berry-off";
constexpr auto GpuSetting = "gpu/high_performance";
constexpr auto GpuBackup = "gpu/backup";
#ifdef Q_OS_WIN
constexpr auto GpuRegistry = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
constexpr auto GpuHigh = "GpuPreference=2;";
#endif

QString settingsPath()
{
    return QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("berry.ini"));
}

#ifdef Q_OS_WIN
/// The registry keeps one string per executable path. QSettings treats a
/// backslash as a group separator, so the Win32 calls are used here: the value
/// name itself contains the whole path.
bool registryRead(HKEY key, const QString& name, QString* value)
{
    DWORD type = 0;
    DWORD bytes = 0;
    const std::wstring wide = name.toStdWString();
    if (RegQueryValueExW(key, wide.c_str(), nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS)
        return false;
    if (type != REG_SZ || bytes < sizeof(wchar_t))
        return false;
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(key, wide.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(buffer.data()), &bytes) !=
        ERROR_SUCCESS)
        return false;
    while (!buffer.empty() && buffer.back() == L'\0')
        buffer.pop_back();
    *value = QString::fromStdWString(buffer);
    return true;
}

bool registryWrite(HKEY key, const QString& name, const QString& value)
{
    const std::wstring wideName = name.toStdWString();
    const std::wstring wideValue = value.toStdWString();
    return RegSetValueExW(key, wideName.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(wideValue.c_str()),
                          static_cast<DWORD>((wideValue.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

QJsonObject gpuBackup()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    const QJsonDocument document =
        QJsonDocument::fromJson(settings.value(QString::fromLatin1(GpuBackup)).toString().toUtf8());
    return document.isObject() ? document.object() : QJsonObject{};
}

void saveGpuBackup(const QJsonObject& backup)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QString::fromLatin1(GpuBackup),
                      QString::fromUtf8(QJsonDocument(backup).toJson(QJsonDocument::Compact)));
}
#endif

QString gameDir()
{
    return Config::gameRoot();
}

QString modsDir()
{
    return QDir(gameDir()).filePath(QStringLiteral("mods"));
}

QString offDir()
{
    return QDir(gameDir()).filePath(QString::fromLatin1(OffDirName));
}

QStringList jarsIn(const QString& dir)
{
    QStringList names;
    const QDir folder(dir);
    if (!folder.exists())
        return names;
    for (const auto& entry : folder.entryList({ QStringLiteral("*.jar") }, QDir::Files))
        names.append(entry);
    return names;
}

/// Jar names in the pack are written the way their authors chose:
/// "entity-model-features.jar", "entity_texture_features-...", "Quick_Skin_-_...".
/// A prefix written with underscores therefore never matched the hyphenated
/// jar, and its toggle silently did nothing. Compare letters and digits only.
QString normalizedName(const QString& value)
{
    QString out;
    out.reserve(value.size());
    for (const QChar character : value) {
        if (character.isLetterOrNumber())
            out.append(character.toLower());
    }
    return out;
}

bool matchesPrefix(const QString& fileName, const QStringList& prefixes)
{
    const QString name = normalizedName(fileName);
    for (const QString& prefix : prefixes) {
        const QString wanted = normalizedName(prefix);
        if (!wanted.isEmpty() && name.startsWith(wanted))
            return true;
    }
    return false;
}

bool moveFile(const QString& from, const QString& to)
{
    if (QFileInfo::exists(to) && !QFile::remove(to))
        return false;
    return QFile::rename(from, to);
}

int setEnabled(const QStringList& prefixes, bool enabled)
{
    const QString mods = modsDir();
    const QString off = offDir();
    if (!enabled)
        QDir().mkpath(off);

    int moved = 0;
    if (!enabled) {
        for (const QString& name : jarsIn(mods)) {
            if (!matchesPrefix(name, prefixes))
                continue;
            if (moveFile(QDir(mods).filePath(name), QDir(off).filePath(name)))
                ++moved;
        }
        return moved;
    }

    // While a mod is switched off the pack may update it, and the new jar is
    // downloaded and moved to berry-off as well. berry-off then holds two
    // versions, and moving both back put two jars with the same mod id into
    // mods/ — NeoForge refuses to start on that. Return only the newest jar
    // for each prefix; older versions stay in berry-off.
    QStringList remaining = jarsIn(off);
    for (const QString& prefix : prefixes) {
        QString newest;
        QDateTime newestTime;
        for (const QString& name : remaining) {
            if (!matchesPrefix(name, { prefix }))
                continue;
            const QDateTime modified = QFileInfo(QDir(off).filePath(name)).lastModified();
            if (newest.isEmpty() || modified > newestTime) {
                newest = name;
                newestTime = modified;
            }
        }
        if (newest.isEmpty())
            continue;
        remaining.removeAll(newest);
        if (moveFile(QDir(off).filePath(newest), QDir(mods).filePath(newest)))
            ++moved;
    }
    return moved;
}

/// QSaveFile writes next to the target as "<file>.XXXXXX". A commit that fails
/// because the game still holds the file open left those behind, and twelve
/// stale options.txt.XXXXXX piled up in one game folder. Removing them first
/// keeps the folder clean and is safe: nothing else uses that name.
void removeStaleTemps(const QString& path)
{
    const QFileInfo info(path);
    const QDir dir = info.absoluteDir();
    const QString pattern = info.fileName() + QStringLiteral(".??????");
    for (const QString& name : dir.entryList({ pattern }, QDir::Files))
        QFile::remove(dir.filePath(name));
}

bool writeLines(const QString& path, const QStringList& lines)
{
    removeStaleTemps(path);

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning().noquote() << QStringLiteral("BerryTrip: не удалось открыть %1: %2").arg(path, out.errorString());
        return false;
    }
    const QByteArray data = lines.join(QLatin1Char('\n')).toUtf8();
    if (out.write(data) != data.size() || !out.commit()) {
        qWarning().noquote() << QStringLiteral("BerryTrip: не удалось записать %1: %2").arg(path, out.errorString());
        out.cancelWriting();
        return false;
    }
    return true;
}

void deleteIfEmpty(const QString& path)
{
    QDir dir(path);
    if (dir.exists() && dir.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty())
        dir.removeRecursively();
}

bool applyPacks(bool enabled)
{
    const QString path = QDir(gameDir()).filePath(QStringLiteral("options.txt"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    int packsIndex = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines.at(i).startsWith(QStringLiteral("resourcePacks:"), Qt::CaseInsensitive))
            packsIndex = i;
    }
    if (packsIndex < 0)
        return false;

    if (enabled) {
        QSettings settings(settingsPath(), QSettings::IniFormat);
        const QString saved = settings.value(QStringLiteral("tweaks/packs_saved")).toString();
        if (!saved.isEmpty())
            lines[packsIndex] = QStringLiteral("resourcePacks:") + saved;
    } else {
        const QString current = lines.at(packsIndex).mid(QStringLiteral("resourcePacks:").size());
        if (current != QLatin1String("[]")) {
            QSettings settings(settingsPath(), QSettings::IniFormat);
            settings.setValue(QStringLiteral("tweaks/packs_saved"), current);
        }
        lines[packsIndex] = QStringLiteral("resourcePacks:[]");
    }

    return writeLines(path, lines);
}

bool applyShaders(bool enabled)
{
    const QString path = QDir(gameDir()).filePath(QStringLiteral("config/iris.properties"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    bool found = false;
    for (QString& line : lines) {
        if (line.trimmed().toLower().startsWith(QStringLiteral("enableshaders="))) {
            line = QStringLiteral("enableShaders=") + (enabled ? QStringLiteral("true") : QStringLiteral("false"));
            found = true;
        }
    }
    if (!found)
        lines.append(QStringLiteral("enableShaders=") + (enabled ? QStringLiteral("true") : QStringLiteral("false")));

    return writeLines(path, lines);
}

/// One set of Distant Horizons settings for every player. A client that kept
/// 256 chunks of LODs with HIGH quality lags on a weak PC, and the mod's own
/// updater replaces the jar the pack pinned, so the version stops matching the
/// server. Keys are unique in the file, so they are patched by name.
struct DhSetting {
    const char* key;
    const char* value;
};

constexpr DhSetting DH_SETTINGS[] = {
    { "realTimeUpdateDistanceRadiusInChunks", "128" },
    { "maxGenerationRequestDistance", "1024" },
    { "maxSyncOnLoadRequestDistance", "1024" },
    { "enableAutoUpdater", "false" },
    { "enableSilentUpdates", "false" },
    { "enableAntiAliasing", "false" },
    { "enableSsao", "false" },
    { "lodChunkRenderDistanceRadius", "128" },
    { "horizontalQuality", "\"MEDIUM\"" },
    { "verticalQuality", "\"MEDIUM\"" },
    { "transparency", "\"FAKE\"" },
    { "lodBiomeBlending", "2" },
};

/// DH names LOD folders after the server; Cyrillic names make paths longer than
/// Windows can open, so force IP_ONLY and move old percent-encoded folders over.
void applyDistantHorizons()
{
    const QString configDir = QDir(gameDir()).filePath(QStringLiteral("config"));
    const QString configPath = QDir(configDir).filePath(QStringLiteral("DistantHorizons.toml"));

    const bool dhInstalled =
        !QDir(modsDir()).entryList({ QStringLiteral("DistantHorizons*") }, QDir::Files).isEmpty();
    if (!dhInstalled)
        return;

    // A new client has no file yet: Distant Horizons writes it on the first
    // launch, and the next launcher start patches it. A bundled full file is
    // not used on purpose, it would also pin machine-dependent values such as
    // the thread count.
    QFile config(configPath);
    if (config.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QStringList lines = QString::fromUtf8(config.readAll()).split(QLatin1Char('\n'));
        config.close();

        bool changed = false;
        for (QString& line : lines) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1Char('#')) || trimmed.startsWith(QLatin1Char('[')))
                continue;
            const int equals = line.indexOf(QLatin1Char('='));
            if (equals < 0)
                continue;
            const QString key = line.left(equals).trimmed();
            for (const DhSetting& setting : DH_SETTINGS) {
                if (key != QLatin1String(setting.key))
                    continue;
                const QString wanted = line.left(equals + 1) + QLatin1Char(' ') + QLatin1String(setting.value);
                if (line != wanted) {
                    line = wanted;
                    changed = true;
                }
                break;
            }
        }
        if (changed)
            writeLines(configPath, lines);
    }

    const QString root = QDir(gameDir()).filePath(QStringLiteral("Distant_Horizons_server_data"));
    QDir rootDir(root);
    if (!rootDir.exists())
        return;

    const QString target = QDir(root).filePath(Config::serverHost());
    for (const QString& name : rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!name.contains(QLatin1Char('%')))
            continue;
        const QString source = QDir(root).filePath(name);
        QDir().mkpath(target);
        QDirIterator it(source, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        bool movedEverything = true;
        while (it.hasNext()) {
            const QString path = it.next();
            const QString relative = QDir(source).relativeFilePath(path);
            const QString destination = QDir(target).filePath(relative);
            if (QFileInfo(path).isDir()) {
                QDir().mkpath(destination);
            } else if (!QFileInfo::exists(destination)) {
                QDir().mkpath(QFileInfo(destination).absolutePath());
                // A locked file cannot be moved; deleting the source folder
                // afterwards would silently drop that LOD chunk. Keep whatever
                // did not make it and let the next launch retry.
                if (!QFile::rename(path, destination))
                    movedEverything = false;
            }
        }
        if (movedEverything)
            QDir(source).removeRecursively();
    }
}

QByteArray hashFile(const QString& path, QCryptographicHash::Algorithm algorithm)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(algorithm);
    if (!hash.addData(&file))
        return {};
    return hash.result();
}

void download(const QUrl& url, const QString& target, std::function<void(bool, const QString&)> done)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);

    auto* file = new QSaveFile(target);
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (!file->open(QIODevice::WriteOnly)) {
        delete file;
        done(false, QStringLiteral("не удалось открыть файл"));
        return;
    }

    auto* reply = APPLICATION->network()->get(request);
    // If the reply is destroyed before finishing (window closes, request
    // aborted) the helper was never deleted and its temp file stayed behind.
    file->setParent(reply);

    QObject::connect(reply, &QNetworkReply::readyRead, file, [reply, file] { file->write(reply->readAll()); });
    QObject::connect(reply, &QNetworkReply::finished, file, [reply, file, target, done = std::move(done)] {
        file->write(reply->readAll());
        const bool ok = reply->error() == QNetworkReply::NoError && file->commit();
        const QString error = ok ? QString() : reply->errorString();
        file->deleteLater();
        reply->deleteLater();
        done(ok, error);
    });
}

QJsonObject clientsFile()
{
    const QString path = Tweaks::definitionsPath();
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool clientsDefault(const QString& section, bool fallback)
{
    const QJsonObject block = clientsFile().value(section).toObject();
    if (!block.contains(QStringLiteral("default")))
        return fallback;
    return block.value(QStringLiteral("default")).toBool(fallback);
}

QVector<Tweaks::Mod> builtinMods()
{
    return {
        { QStringLiteral("shouldersurfing"), QStringLiteral("ShoulderSurfing"), QStringLiteral("вид от плеча"), true,
          { QStringLiteral("shouldersurfing") }, {}, {}, {}, {}, 0 },
        { QStringLiteral("lights"), QStringLiteral("LambDynamicLights"), QStringLiteral("динамический свет"), true,
          { QStringLiteral("lambdynamiclights") }, {}, {}, {}, {}, 0 },
        { QStringLiteral("tooltips"), QStringLiteral("Obscure Tooltips"), QStringLiteral("подсказки предметов"), true,
          { QStringLiteral("obscure_tooltips") }, {}, {}, {}, {}, 0 },
        { QStringLiteral("quickskin"), QStringLiteral("Мод скинов"), QStringLiteral("скины игроков"), true,
          { QStringLiteral("quick_skin") }, {}, {}, {}, {}, 0 },
        { QStringLiteral("distanthorizons"), QStringLiteral("Distant Horizons"),
          QStringLiteral("дальние чанки; по умолчанию выключен"), false, { QStringLiteral("distanthorizons") },
          QStringLiteral("https://cdn.modrinth.com/data/uCdwusMi/versions/BoqqUsRP/DistantHorizons-3.4.1-1.21.1-fabric-neoforge.jar"),
          {},
          QStringLiteral("42c3f6ccb2b29f32e6c11d148dc5c2dae1e88df5571968807d089187ba765eee01b20d201bb0771054a731011c680820b29865ad38a7a57c77c0a04fcc236935"),
          QStringLiteral("DistantHorizons-3.4.1-1.21.1-fabric-neoforge.jar"), 30175105, {} },
    };
}

}  // namespace

QString Tweaks::definitionsPath()
{
    if (gameDir().isEmpty())
        return {};
    return QDir(gameDir()).filePath(QStringLiteral("berry-clients.json"));
}

const QVector<Tweaks::Mod>& Tweaks::mods()
{
    // Re-read when the published file changes: the author adds and removes
    // optional mods at any time, and the list must follow the pack.
    static QVector<Mod> current;
    static QString loadedKey;

    const QFileInfo info(definitionsPath());
    const QString key = info.exists()
                            ? QStringLiteral("%1:%2").arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size())
                            : QStringLiteral("builtin");
    if (key == loadedKey && !current.isEmpty())
        return current;

    current = builtinMods();
    const QJsonObject root = clientsFile();
    if (root.contains(QStringLiteral("mods"))) {
        current.clear();
        for (const auto& value : root.value(QStringLiteral("mods")).toArray()) {
            const QJsonObject item = value.toObject();
            Mod mod;
            mod.key = item.value(QStringLiteral("key")).toString().trimmed();
            if (mod.key.isEmpty())
                continue;
            mod.label = item.value(QStringLiteral("label")).toString(mod.key);
            mod.hint = item.value(QStringLiteral("hint")).toString();
            mod.defaultOn = item.value(QStringLiteral("default")).toBool(true);
            for (const auto& prefix : item.value(QStringLiteral("prefixes")).toArray()) {
                const QString text = prefix.toString().trimmed();
                if (!text.isEmpty())
                    mod.prefixes.append(text);
            }
            if (mod.prefixes.isEmpty())
                mod.prefixes.append(mod.key);
            mod.url = item.value(QStringLiteral("url")).toString();
            mod.urlFallback = item.value(QStringLiteral("urlFallback")).toString();
            mod.sha512 = item.value(QStringLiteral("sha512")).toString();
            mod.filename = item.value(QStringLiteral("filename")).toString();
            mod.size = static_cast<qint64>(item.value(QStringLiteral("size")).toDouble());
            mod.companion = item.value(QStringLiteral("companion")).toString().trimmed();
            current.append(mod);
        }
    }
    loadedKey = key;
    return current;
}

bool Tweaks::modEnabled(const Mod& mod)
{
    // A companion is not a separate choice: it follows its parent exactly.
    // Refuse nested companions as well, so a malformed definition cannot
    // recurse through the mod list.
    if (!mod.companion.isEmpty()) {
        for (const Mod& parent : mods()) {
            if (parent.key == mod.companion)
                return parent.companion.isEmpty() && modEnabled(parent);
        }
        return false;
    }

    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/mod.") + mod.key, mod.defaultOn).toBool();
}

void Tweaks::setModEnabled(const Mod& mod, bool enabled)
{
    if (!mod.companion.isEmpty()) {
        Q_UNUSED(enabled);
        return;
    }

    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("tweaks/mod.") + mod.key, enabled);
}

bool Tweaks::packsEnabled()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/packs"), clientsDefault(QStringLiteral("packs"), true)).toBool();
}

void Tweaks::setPacksEnabled(bool enabled)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("tweaks/packs"), enabled);
}

bool Tweaks::shadersEnabled()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/shaders"), clientsDefault(QStringLiteral("shaders"), false)).toBool();
}

bool Tweaks::gpuPreferenceEnabled()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QString::fromLatin1(GpuSetting), true).toBool();
}

void Tweaks::setGpuPreferenceEnabled(bool enabled)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QString::fromLatin1(GpuSetting), enabled);
#ifdef Q_OS_WIN
    if (enabled)
        return;
    // Put back exactly what was there before the first write. A value that did
    // not exist is deleted, so a player's own choice returns untouched.
    const QJsonObject backup = gpuBackup();
    if (backup.isEmpty())
        return;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GpuRegistry, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    for (auto it = backup.begin(); it != backup.end(); ++it) {
        const QString previous = it.value().toString();
        if (previous.isEmpty()) {
            const std::wstring wide = it.key().toStdWString();
            RegDeleteValueW(key, wide.c_str());
        } else {
            registryWrite(key, it.key(), previous);
        }
    }
    RegCloseKey(key);
    saveGpuBackup(QJsonObject{});
#endif
}

bool Tweaks::applyGpuPreference(const QString& javaPath)
{
#ifndef Q_OS_WIN
    Q_UNUSED(javaPath);
    return false;
#else
    if (!gpuPreferenceEnabled() || javaPath.isEmpty())
        return false;

    const QFileInfo java(javaPath);
    if (!java.exists())
        return false;
    const QDir bin = java.absoluteDir();
    QStringList targets;
    for (const QString& name : { java.fileName(), QStringLiteral("javaw.exe"), QStringLiteral("java.exe") }) {
        const QString path = QDir::toNativeSeparators(bin.absoluteFilePath(name));
        if (QFileInfo::exists(path) && !targets.contains(path, Qt::CaseInsensitive))
            targets.append(path);
    }
    if (targets.isEmpty())
        return false;

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GpuRegistry, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;

    QJsonObject backup = gpuBackup();
    bool ok = true;
    for (const QString& target : targets) {
        if (!backup.contains(target)) {
            QString previous;
            const bool had = registryRead(key, target, &previous);
            backup.insert(target, had ? previous : QString());
        }
        if (!registryWrite(key, target, QString::fromLatin1(GpuHigh)))
            ok = false;
    }
    RegCloseKey(key);
    if (ok)
        saveGpuBackup(backup);
    return ok;
#endif
}

QString Tweaks::gpuPreferenceSummary()
{
    if (!gpuPreferenceEnabled())
        return QStringLiteral("выбор Windows");
#ifdef Q_OS_WIN
    return gpuBackup().isEmpty() ? QStringLiteral("включится при запуске")
                                 : QStringLiteral("высокая производительность");
#else
    return QStringLiteral("только Windows");
#endif
}

void Tweaks::applyManagedOptions()
{
    const QJsonObject root = clientsFile();
    const QJsonArray options = root.value(QStringLiteral("options")).toArray();
    if (options.isEmpty())
        return;

    // The revision is the author's "push this to everyone" button: once it is
    // applied the player may change the value again in game, and the launcher
    // will not fight them until the next published revision.
    const int revision = root.value(QStringLiteral("revision")).toInt(0);
    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(QStringLiteral("tweaks/clients_revision"), -1).toInt() == revision)
        return;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("options.txt"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;  // the game has not written its options yet; retry next launch
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    int changed = 0;
    for (const auto& value : options) {
        const QJsonObject option = value.toObject();
        // "force" is the author's push: it overwrites the line once per
        // revision. Without it the value is only a default for a key the
        // player does not have yet, so a shipped option never undoes a choice
        // the player made in game.
        const QString key = option.value(QStringLiteral("key")).toString().trimmed();
        if (key.isEmpty())
            continue;
        // Key bindings are the player's own, always. A pack revision that
        // forces them (and an old revision applied before the sync replaces
        // berry-clients.json) wiped the binds players set in game, so a
        // key_* entry may only fill a key that is missing.
        const bool force = !key.startsWith(QLatin1String("key_")) &&
                           option.value(QStringLiteral("force")).toBool();
        const QString wanted = option.value(QStringLiteral("value")).toString();
        const QString line = key + QLatin1Char(':') + wanted;

        int index = -1;
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).startsWith(key + QLatin1Char(':'))) {
                index = i;
                break;
            }
        }
        if (index >= 0) {
            if (!force)
                continue;
            if (lines.at(index) != line) {
                lines[index] = line;
                ++changed;
            }
        } else {
            lines.append(line);
            ++changed;
        }
    }

    // A file the game still holds open must be retried, not marked as applied.
    if (changed > 0 && !writeLines(path, lines))
        return;
    settings.setValue(QStringLiteral("tweaks/clients_revision"), revision);
}

void Tweaks::setShadersEnabled(bool enabled)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("tweaks/shaders"), enabled);
}

bool Tweaks::lowSettingsEnabled()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/low"), false).toBool();
}

bool Tweaks::setLowSettingsEnabled(bool enabled)
{
    if (gameDir().isEmpty())
        return false;

    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(QStringLiteral("tweaks/low"), false).toBool() == enabled)
        return true;

    const QString optionsPath = QDir(gameDir()).filePath(QStringLiteral("options.txt"));
    const QString sodiumPath = QDir(gameDir()).filePath(QStringLiteral("config/sodium-options.json"));
    const QString irisPath = QDir(gameDir()).filePath(QStringLiteral("config/iris.properties"));

    if (!enabled) {
        const QString backup = settings.value(QStringLiteral("tweaks/low_backup")).toString();
        if (backup.isEmpty() || !QDir(backup).exists())
            return false;

        bool ok = true;
        const auto restore = [&ok, &backup](const QString& relative, const QString& target) {
            const QString from = QDir(backup).filePath(relative);
            if (!QFileInfo::exists(from))
                return;
            if (QFileInfo::exists(target) && !QFile::remove(target)) {
                ok = false;
                return;
            }
            ok = ok && QFile::copy(from, target);
        };
        restore(QStringLiteral("options.txt"), optionsPath);
        restore(QStringLiteral("config/sodium-options.json"), sodiumPath);
        restore(QStringLiteral("config/iris.properties"), irisPath);
        if (!ok)
            return false;

        settings.setValue(QStringLiteral("tweaks/low"), false);
        return true;
    }

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
    const QString backup = QDir(QDir(Config::instanceRoot()).filePath(QStringLiteral("berry-config-backup")))
                               .filePath(QStringLiteral("low-") + stamp);
    if (!QDir().mkpath(QDir(backup).filePath(QStringLiteral("config"))))
        return false;

    const auto save = [&backup](const QString& relative) {
        const QString source = QDir(gameDir()).filePath(relative);
        if (!QFileInfo::exists(source))
            return true;
        return QFile::copy(source, QDir(backup).filePath(relative));
    };
    if (!save(QStringLiteral("options.txt")) || !save(QStringLiteral("config/sodium-options.json")) ||
        !save(QStringLiteral("config/iris.properties")))
        return false;

    if (QFileInfo::exists(optionsPath) && !applyLowOptions(optionsPath))
        return false;
    if (QFileInfo::exists(sodiumPath) && !applyLowSodium(sodiumPath))
        return false;
    if (QFileInfo::exists(irisPath))
        applyShaders(false);

    settings.setValue(QStringLiteral("tweaks/low_backup"), backup);
    settings.setValue(QStringLiteral("tweaks/low"), true);
    return true;
}

bool Tweaks::sharedMapEnabled()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/shared_map"), true).toBool();
}

bool Tweaks::setSharedMapEnabled(bool enabled)
{
    if (gameDir().isEmpty())
        return false;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("config/jmsharedmaps-common.toml"));
    QStringList lines;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
        file.close();
    }

    // The mod's common config is a flat TOML: one "enabled = ..." line.
    QStringList rebuilt;
    bool replaced = false;
    for (const QString& line : lines) {
        if (line.trimmed().startsWith(QLatin1String("enabled"))) {
            rebuilt.append(QStringLiteral("enabled = ") + (enabled ? QStringLiteral("true") : QStringLiteral("false")));
            replaced = true;
        } else {
            rebuilt.append(line);
        }
    }
    if (!replaced)
        rebuilt.append(QStringLiteral("enabled = ") + (enabled ? QStringLiteral("true") : QStringLiteral("false")));

    if (!writeLines(path, rebuilt))
        return false;

    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("tweaks/shared_map"), enabled);
    return true;
}

/// Replaces one value under a TOML section, keeping the rest of the file that
/// the mod wrote (comments, order, line endings) untouched.
bool setTomlValue(const QString& path, const QString& section, const QString& key, const QString& value)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    QString current;
    int last = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const QString bare = lines.at(i).trimmed();
        if (bare.startsWith(QLatin1Char('[')) && bare.endsWith(QLatin1Char(']'))) {
            current = bare.mid(1, bare.size() - 2);
            continue;
        }
        if (current != section)
            continue;
        last = i;
        if (bare.startsWith(key + QLatin1String(" ="))) {
            lines[i] = QLatin1Char('\t') + key + QStringLiteral(" = ") + value;
            return writeLines(path, lines);
        }
    }
    if (last < 0)
        return false;
    lines.insert(last + 1, QLatin1Char('\t') + key + QStringLiteral(" = ") + value);
    return writeLines(path, lines);
}

/// Replaces one "key:value" line of options.txt, or appends it when the key is
/// not there yet. Other lines are never rewritten.
bool setOptionValue(QStringList& lines, const QString& key, const QString& value)
{
    // Player key bindings live in the same file and are never ours to change.
    if (key.startsWith(QLatin1String("key_")))
        return false;
    const QString line = key + QLatin1Char(':') + value;
    for (QString& current : lines) {
        if (current.startsWith(key + QLatin1Char(':'))) {
            current = line;
            return true;
        }
    }
    lines.append(line);
    return true;
}

/// Writes the low-end preset into options.txt. Only the keys below are
/// replaced; every other line, including key bindings, stays as the player
/// left it.
bool applyLowOptions(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    const QVector<QPair<QString, QString>> wanted{
        { QStringLiteral("graphics"), QStringLiteral("fast") },
        { QStringLiteral("renderDistance"), QStringLiteral("8") },
        { QStringLiteral("simulationDistance"), QStringLiteral("6") },
        { QStringLiteral("particles"), QStringLiteral("2") },
        { QStringLiteral("renderClouds"), QStringLiteral("false") },
        { QStringLiteral("biomeBlendRadius"), QStringLiteral("0") },
        { QStringLiteral("entityDistanceScaling"), QStringLiteral("0.5") },
        { QStringLiteral("mipmapLevels"), QStringLiteral("2") },
        { QStringLiteral("entityShadows"), QStringLiteral("false") },
        { QStringLiteral("maxFps"), QStringLiteral("60") },
    };
    for (const auto& pair : wanted)
        setOptionValue(lines, pair.first, pair.second);

    return writeLines(path, lines);
}

bool applyLowSodium(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return true;  // Sodium is not installed here; nothing to change.
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;

    QJsonObject root = document.object();
    QJsonObject quality = root.value(QStringLiteral("quality")).toObject();
    quality.insert(QStringLiteral("leaves_quality"), QStringLiteral("FAST"));
    quality.insert(QStringLiteral("weather_quality"), QStringLiteral("FAST"));
    quality.insert(QStringLiteral("enable_vignette"), false);
    root.insert(QStringLiteral("quality"), quality);

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (out.write(data) != data.size() || !out.commit()) {
        out.cancelWriting();
        return false;
    }
    return true;
}

void ensureSolBerryLook()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(QStringLiteral("tweaks/sol_look_v1"), false).toBool())
        return;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("config/spice_of_life_berry/client.toml"));
    if (!QFileInfo::exists(path))
        return;

    // One pass only: after this the player's own Spice of Life settings win.
    // Before it, installations that synced the old pack got the heavy GUI blur
    // and no craving particles, because configs are never overwritten on sync.
    const bool ok =
        setTomlValue(path, QStringLiteral("compat.visuals.craving_particles"), QStringLiteral("enabled"), QStringLiteral("true")) &&
        setTomlValue(path, QStringLiteral("compat.motion_blur"), QStringLiteral("guiStrength"), QStringLiteral("0.35")) &&
        setTomlValue(path, QStringLiteral("compat.starvation_motion_blur"), QStringLiteral("enabled"), QStringLiteral("false")) &&
        setTomlValue(path, QStringLiteral("presets_ui_state"), QStringLiteral("presetsIntroSeen"), QStringLiteral("true"));
    if (ok)
        settings.setValue(QStringLiteral("tweaks/sol_look_v1"), true);
}

/// Puts the given packs (file names inside resourcepacks/) into the player's
/// options.txt list, once per install: a pack they have not enabled yet is
/// added, one they switched off afterwards stays off. `atEnd` picks the
/// priority — the last entry wins, so language packs go to the end and packs
/// that only replace the quest book's own textures stay at the bottom.
bool ensurePacksAdded(const QString& appliedKey, const QStringList& packs, bool atEnd)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(appliedKey, false).toBool())
        return true;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("options.txt"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    int index = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines.at(i).startsWith(QStringLiteral("resourcePacks:"), Qt::CaseInsensitive))
            index = i;
    }
    if (index < 0)
        return false;

    QStringList refs;
    for (const QString& pack : packs) {
        const QString ref = QStringLiteral("file/%1").arg(pack);
        if (!lines.at(index).contains(ref))
            refs.append(QStringLiteral("\"%1\"").arg(ref));
    }
    if (refs.isEmpty()) {
        settings.setValue(appliedKey, true);
        return true;
    }

    QString value = lines.at(index).mid(QStringLiteral("resourcePacks:").size()).trimmed();
    const QString added = refs.join(QStringLiteral(", "));
    if (value.isEmpty() || value == QLatin1String("[]"))
        value = QStringLiteral("[%1]").arg(added);
    else if (value.endsWith(QLatin1Char(']')) && atEnd)
        value = value.left(value.size() - 1) + QStringLiteral(", %1]").arg(added);
    else if (value.startsWith(QLatin1Char('[')))
        value = QStringLiteral("[%1, %2").arg(added, value.mid(1));
    else
        return false;

    lines[index] = QStringLiteral("resourcePacks:") + value;
    if (!writeLines(path, lines))
        return false;
    settings.setValue(appliedKey, true);
    return true;
}

void ensureTranslationPack()
{
    ensurePacksAdded(QStringLiteral("tweaks/ru_pack_added"), { QStringLiteral("BerryTrip-RU.zip") }, true);
}

/// The quest book's banner and theme textures ship as their own resource packs.
/// A fresh install has them in options.txt, but an installation that synced the
/// pack before they existed never enabled them and saw the plain book.
void ensureQuestPacks()
{
    ensurePacksAdded(QStringLiteral("tweaks/quest_packs_v1"),
                     { QStringLiteral("BerryTrip-QuestBanner.zip"), QStringLiteral("BerryTrip-QuestTheme.zip") },
                     false);
}

/// Voice chat reaches everyone already connected: the mod writes
/// "disabled=false" on a fresh install, but a player who switched it off once
/// (or dismissed the onboarding with it off) stayed unreachable forever,
/// because config/ belongs to the player and sync never overwrites it. This
/// turns it on exactly once per install and leaves the microphone muted, so a
/// player who never touched the settings is audible only after enabling it.
void ensureVoiceChat()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(QStringLiteral("tweaks/voicechat_v1"), false).toBool())
        return;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("config/voicechat/voicechat-client.properties"));
    if (!QFileInfo::exists(path))
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    bool disabled = false;
    bool mutedOnJoin = false;
    for (const QString& line : lines) {
        if (line.startsWith(QStringLiteral("disabled=")))
            disabled = line.trimmed().endsWith(QStringLiteral("=true"));
        else if (line.startsWith(QStringLiteral("mute_on_join=")))
            mutedOnJoin = line.trimmed().endsWith(QStringLiteral("=true"));
    }
    if (!disabled && mutedOnJoin) {
        settings.setValue(QStringLiteral("tweaks/voicechat_v1"), true);
        return;
    }

    for (int i = 0; i < lines.size(); ++i) {
        if (lines.at(i).startsWith(QStringLiteral("disabled=")))
            lines[i] = QStringLiteral("disabled=false");
        else if (lines.at(i).startsWith(QStringLiteral("mute_on_join=")))
            lines[i] = QStringLiteral("mute_on_join=true");
    }
    if (writeLines(path, lines))
        settings.setValue(QStringLiteral("tweaks/voicechat_v1"), true);
}

void Tweaks::applyAll()
{
    if (gameDir().isEmpty())
        return;

    for (const Mod& mod : mods())
        setEnabled(mod.prefixes, modEnabled(mod));

    // A downloadable mod is shipped under its exact file name. When the author
    // publishes a new version, the old jar stays in mods/ and NeoForge refuses
    // to start with two jars of the same mod. Keep only the expected file.
    for (const Mod& mod : mods()) {
        if (mod.filename.isEmpty() || !modEnabled(mod))
            continue;
        for (const QString& name : jarsIn(modsDir())) {
            if (name == mod.filename || !matchesPrefix(name, mod.prefixes))
                continue;
            if (moveFile(QDir(modsDir()).filePath(name), QDir(offDir()).filePath(name)))
                qInfo().noquote() << QStringLiteral("BerryTrip: старая версия %1 убрана").arg(name);
        }
    }

    // Required client-side mods: always back in mods/. The entity model and
    // texture mods are not here any more: they only serve the shipped packs
    // and follow the resource-pack switch below.
    for (const QString& locked : { QStringLiteral("journeymap"), QStringLiteral("immersive_paintings"),
                                   QStringLiteral("emotecraft"), QStringLiteral("notenoughanimations") })
        setEnabled({ locked }, true);

    // Mods that exist only for the shipped resource packs. FreshAnimations and
    // its patches need EMF and ETF for their 3D entity models and textures,
    // the OptiFine CTM and colour files of Nature X and Stay True need
    // Continuity (plus our FramedBlocks compat) and Polytone for colormaps.
    // With the packs off they are moved to berry-off too, so the client does
    // not load that machinery for nothing. This runs on every launch, so the
    // jars return with the switch.
    const bool packsOn = packsEnabled();
    for (const QString& packOnly : { QStringLiteral("entity_model_features"),
                                     QStringLiteral("entity_texture_features"),
                                     QStringLiteral("continuity"),
                                     QStringLiteral("berry-continuity-framedblocks"),
                                     QStringLiteral("polytone") })
        setEnabled({ packOnly }, packsOn);

    // Shaders off means no Iris: the jar waits in berry-off and comes back
    // with the switch. Sodium keeps rendering on its own without it.
    setEnabled({ QStringLiteral("iris") }, shadersEnabled());

    // Resource packs and shaders are written only when the launcher toggle
    // changes. Rewriting them on every launch also reverted the choices the
    // player made in game, which looked like settings being reset.
    QSettings settings(settingsPath(), QSettings::IniFormat);
    const auto applyIfChanged = [&](const QString& key, bool value, const QString& probeFile,
                                    const std::function<bool(bool)>& apply) {
        const QString appliedKey = QStringLiteral("tweaks/%1_applied").arg(key);
        const bool known = settings.contains(appliedKey);
        if (known && settings.value(appliedKey).toBool() == value)
            return;
        if (!known && QFileInfo::exists(QDir(gameDir()).filePath(probeFile))) {
            // Existing install: record the state, but do not touch the files.
            settings.setValue(appliedKey, value);
            return;
        }
        // A file the game still holds open cannot be rewritten. Remembering the
        // choice anyway silently lost the toggle, so record it only once the
        // write went through and let the next launch try again.
        if (apply(value))
            settings.setValue(appliedKey, value);
    };
    applyIfChanged(QStringLiteral("packs"), packsOn, QStringLiteral("options.txt"),
                   [](bool value) { return applyPacks(value); });
    if (packsOn) {
        ensureTranslationPack();
        ensureQuestPacks();
    }
    ensureSolBerryLook();
    applyIfChanged(QStringLiteral("shaders"), shadersEnabled(), QStringLiteral("config/iris.properties"),
                   [](bool value) { return applyShaders(value); });
    applyDistantHorizons();
    ensureVoiceChat();
    applyManagedOptions();
    deleteIfEmpty(offDir());
}

void Tweaks::installOptionalMod(const Mod& mod, std::function<void(bool, const QString&)> done)
{
    if (!mod.downloadable()) {
        done(false, QStringLiteral("для мода не задан адрес загрузки"));
        return;
    }

    const QString target = QDir(modsDir()).filePath(mod.filename);
    QDir().mkpath(modsDir());

    const auto verified = [&mod](const QString& path) {
        return QFileInfo::exists(path) && (mod.size <= 0 || QFileInfo(path).size() == mod.size) &&
               !mod.sha512.isEmpty() &&
               hashFile(path, QCryptographicHash::Sha512).toHex() == mod.sha512.toLatin1();
    };
    if (verified(target)) {
        done(true, QString());
        return;
    }
    // The mod may simply be switched off (its jar sits in berry-off). Move the
    // verified copy back instead of downloading the same 28 MB again.
    const QString disabled = QDir(offDir()).filePath(mod.filename);
    if (verified(disabled) && moveFile(disabled, target)) {
        done(true, QString());
        return;
    }

    const auto verifyAndFinish = [mod, target, done](bool ok, const QString& error) {
        if (!ok) {
            done(false, error);
            return;
        }
        const QString actual = QString::fromLatin1(hashFile(target, QCryptographicHash::Sha512).toHex());
        if (!mod.sha512.isEmpty() && actual.compare(mod.sha512, Qt::CaseInsensitive) != 0) {
            QFile::remove(target);
            done(false, QStringLiteral("файл не совпал по SHA-512"));
            return;
        }
        done(true, QString());
    };

    if (!mod.urlFallback.isEmpty()) {
        download(QUrl(mod.url), target, [mod, target, verifyAndFinish](bool ok, const QString& error) {
            if (ok) {
                verifyAndFinish(true, QString());
                return;
            }
            download(QUrl(mod.urlFallback), target, verifyAndFinish);
        });
    } else {
        download(QUrl(mod.url), target, verifyAndFinish);
    }
}

bool Tweaks::modPresent(const Mod& mod)
{
    if (mod.prefixes.isEmpty())
        return false;
    for (const QString& dir : { modsDir(), offDir() }) {
        for (const QString& name : jarsIn(dir)) {
            if (matchesPrefix(name, mod.prefixes))
                return true;
        }
    }
    return false;
}

bool Tweaks::modNeedsInstall(const Mod& mod)
{
    if (!mod.downloadable() || !modEnabled(mod))
        return false;

    const QString target = QDir(modsDir()).filePath(mod.filename);
    if (!QFileInfo::exists(target))
        return true;
    if (mod.size > 0 && QFileInfo(target).size() != mod.size)
        return true;
    if (mod.sha512.isEmpty())
        return false;
    return QString::fromLatin1(hashFile(target, QCryptographicHash::Sha512).toHex())
               .compare(mod.sha512, Qt::CaseInsensitive) != 0;
}

int Tweaks::modCount()
{
    return jarsIn(modsDir()).size();
}

int Tweaks::offCount()
{
    return jarsIn(offDir()).size();
}

QStringList Tweaks::removeForeignMods(const QStringList& shippedJars)
{
    // An empty manifest answer must never wipe the folder: the caller only
    // gets here after a pass that read the pack, and a pass without jars is a
    // broken pack, not an empty one.
    if (shippedJars.isEmpty())
        return {};

    const QString dir = modsDir();
    if (dir.isEmpty() || !QDir(dir).exists())
        return {};

    // The pack ships jars under the author's own names; the optional client
    // mods have their own file names and toggles match by prefix. Both forms
    // keep a jar: deleting a mod the player still needs breaks the build.
    QStringList keepFiles = shippedJars;
    QStringList keepPrefixes;
    for (const Mod& mod : mods()) {
        if (!mod.filename.isEmpty())
            keepFiles.append(mod.filename);
        keepPrefixes.append(mod.prefixes);
    }

    // berry-worn is installed as a helper, not listed in the server pack or
    // berry-clients.json. It exports Minecraft's baked armor models for the
    // launcher and must stay in mods/ across the foreign-mod cleanup.
    keepPrefixes.append(QStringLiteral("berryworn"));

    QStringList removed;
    for (const QString& name : jarsIn(dir)) {
        bool keep = false;
        for (const QString& wanted : keepFiles) {
            if (wanted.compare(name, Qt::CaseInsensitive) == 0) {
                keep = true;
                break;
            }
        }
        if (!keep && !keepPrefixes.isEmpty() && matchesPrefix(name, keepPrefixes))
            keep = true;
        if (keep)
            continue;
        if (QFile::remove(QDir(dir).filePath(name))) {
            qInfo().noquote() << QStringLiteral("BerryTrip: удалён лишний мод %1").arg(name);
            removed.append(name);
        }
    }
    return removed;
}

QString Tweaks::resetConfigs()
{
    const QString root = gameDir();
    if (root.isEmpty())
        return {};

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
    const QString backup = QDir(Config::instanceRoot()).filePath(QStringLiteral("berry-config-backup/") + stamp);
    QDir().mkpath(backup);

    const QString tokenPath = QDir(root).filePath(QStringLiteral("config/berryauth-token.json"));
    QByteArray token;
    if (QFile file(tokenPath); file.open(QIODevice::ReadOnly))
        token = file.readAll();

    const QStringList files{ QStringLiteral("options.txt"), QStringLiteral("servers.dat"),
                             QStringLiteral("servers.dat_old"), QStringLiteral("keybindings.txt") };
    const QStringList dirs{ QStringLiteral("config"), QStringLiteral("defaultconfigs") };

    for (const QString& file : files) {
        const QString path = QDir(root).filePath(file);
        if (QFileInfo::exists(path)) {
            QFile::copy(path, QDir(backup).filePath(file));
            QFile::remove(path);
        }
        // Copies the pack left behind for an edited config are stale now too.
        const QString sidecar = path + QStringLiteral(".new");
        if (QFileInfo::exists(sidecar))
            QFile::remove(sidecar);
    }
    for (const QString& dir : dirs) {
        const QString path = QDir(root).filePath(dir);
        if (!QFileInfo::exists(path))
            continue;
        QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            const QString target = QDir(backup).filePath(QDir(root).relativeFilePath(file));
            QDir().mkpath(QFileInfo(target).absolutePath());
            QFile::copy(file, target);
        }
        QDir(path).removeRecursively();
    }

    if (!token.isEmpty()) {
        QDir().mkpath(QFileInfo(tokenPath).absolutePath());
        QSaveFile out(tokenPath);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(token);
            out.commit();
        }
    }

    // The configs are gone now, so the next applyAll() must rewrite the
    // launcher-managed keys instead of assuming they are still in place.
    QSettings settings(settingsPath(), QSettings::IniFormat);
    settings.remove(QStringLiteral("tweaks/packs_applied"));
    settings.remove(QStringLiteral("tweaks/shaders_applied"));
    settings.remove(QStringLiteral("tweaks/clients_revision"));

    return backup;
}

QString Tweaks::summary()
{
    return QStringLiteral("%1 модов · %2 в berry-off · ресурспаки %3 · шейдеры %4")
        .arg(modCount())
        .arg(offCount())
        .arg(packsEnabled() ? QStringLiteral("вкл") : QStringLiteral("выкл"))
        .arg(shadersEnabled() ? QStringLiteral("вкл") : QStringLiteral("выкл"));
}

}  // namespace berry
