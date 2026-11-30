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
#include <QSaveFile>
#include <QSettings>

#include <utility>

#include "Application.h"
#include "berry/BerryConfig.h"

namespace berry {

namespace {

constexpr auto OffDirName = "berry-off";

QString settingsPath()
{
    return QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("berry.ini"));
}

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

/// DH names LOD folders after the server; Cyrillic names make paths longer than
/// Windows can open, so force IP_ONLY and move old percent-encoded folders over.
void applyDistantHorizons()
{
    const QString configDir = QDir(gameDir()).filePath(QStringLiteral("config"));
    const QString configPath = QDir(configDir).filePath(QStringLiteral("DistantHorizons.toml"));

    if (!QFileInfo::exists(configPath)) {
        QDir().mkpath(configDir);
        QFile bundled(QStringLiteral(":/berry/DistantHorizons.toml"));
        if (bundled.open(QIODevice::ReadOnly)) {
            writeLines(configPath, QString::fromUtf8(bundled.readAll()).split(QLatin1Char('\n')));
        }
    }

    QFile config(configPath);
    if (config.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QStringList lines = QString::fromUtf8(config.readAll()).split(QLatin1Char('\n'));
        config.close();

        bool changed = false;
        for (QString& line : lines) {
            if (!line.trimmed().toLower().startsWith(QStringLiteral("serverfoldernamemode")))
                continue;
            const int equals = line.indexOf(QLatin1Char('='));
            if (equals < 0)
                continue;
            if (line.mid(equals + 1).trimmed().compare(QStringLiteral("\"IP_ONLY\""), Qt::CaseInsensitive) == 0)
                continue;
            line = line.left(equals + 1) + QStringLiteral(" \"IP_ONLY\"");
            changed = true;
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
          QStringLiteral("https://cdn.modrinth.com/data/uCdwusMi/versions/9w34y8ai/DistantHorizons-3.3.3-1.21.1-fabric-neoforge.jar"),
          QStringLiteral("https://mediafilez.forgecdn.net/files/9004/764/DistantHorizons-3.3.3-1.21.1-fabric-neoforge.jar"),
          QStringLiteral("d14b32d3fd143a06514d6ad388eee11e9d657c84e1a937aaf8d033b1137fb43ef8b05cff1011a994cc42f3106823c51234f8bc18d72bb05bc317a20ea83c50ed"),
          QStringLiteral("DistantHorizons-3.3.3-1.21.1-fabric-neoforge.jar"), 28289212 },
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
            current.append(mod);
        }
    }
    loadedKey = key;
    return current;
}

bool Tweaks::modEnabled(const Mod& mod)
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    return settings.value(QStringLiteral("tweaks/mod.") + mod.key, mod.defaultOn).toBool();
}

void Tweaks::setModEnabled(const Mod& mod, bool enabled)
{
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
        const bool force = option.value(QStringLiteral("force")).toBool();
        const QString key = option.value(QStringLiteral("key")).toString().trimmed();
        if (key.isEmpty())
            continue;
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

void ensureTranslationPack()
{
    QSettings settings(settingsPath(), QSettings::IniFormat);
    if (settings.value(QStringLiteral("tweaks/ru_pack_added"), false).toBool())
        return;

    const QString path = QDir(gameDir()).filePath(QStringLiteral("options.txt"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    const QString pack = QStringLiteral("file/BerryTrip-RU.zip");
    int index = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines.at(i).startsWith(QStringLiteral("resourcePacks:"), Qt::CaseInsensitive))
            index = i;
    }
    if (index < 0)
        return;

    if (lines.at(index).contains(pack)) {
        settings.setValue(QStringLiteral("tweaks/ru_pack_added"), true);
        return;
    }

    QString value = lines.at(index).mid(QStringLiteral("resourcePacks:").size()).trimmed();
    if (value.isEmpty() || value == QLatin1String("[]"))
        value = QStringLiteral("[\"%1\"]").arg(pack);
    else if (value.endsWith(QLatin1Char(']')))
        value = value.left(value.size() - 1) + QStringLiteral(", \"%1\"]").arg(pack);
    else
        return;

    lines[index] = QStringLiteral("resourcePacks:") + value;
    if (writeLines(path, lines))
        settings.setValue(QStringLiteral("tweaks/ru_pack_added"), true);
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

    // Required client-side mods: always back in mods/, never toggled by the
    // resource-pack switch (an earlier build moved the entity model/texture
    // mods to berry-off with the packs, which left them disabled forever).
    for (const QString& locked : { QStringLiteral("journeymap"), QStringLiteral("immersive_paintings"),
                                   QStringLiteral("emotecraft"), QStringLiteral("notenoughanimations"),
                                   QStringLiteral("entity_model_features"),
                                   QStringLiteral("entity_texture_features") })
        setEnabled({ locked }, true);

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
    applyIfChanged(QStringLiteral("packs"), packsEnabled(), QStringLiteral("options.txt"),
                   [](bool value) { return applyPacks(value); });
    if (packsEnabled())
        ensureTranslationPack();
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

int Tweaks::modCount()
{
    return jarsIn(modsDir()).size();
}

int Tweaks::offCount()
{
    return jarsIn(offDir()).size();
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
