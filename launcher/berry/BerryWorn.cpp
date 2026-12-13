// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryWorn.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>

#include "Application.h"
#include "FileSystem.h"
#include "archive/ArchiveReader.h"
#include "berry/BerryInstance.h"
#include "minecraft/MinecraftInstance.h"

namespace berry {

namespace {

/// Vanilla assets live in the client jar of the instance's libraries, mod
/// assets in the pack's jars; both are already on disk after the first sync.
QStringList assetJars()
{
    static QStringList cached;
    if (!cached.isEmpty())
        return cached;

    auto* instance = InstanceSetup::find();
    if (!instance)
        return cached;

    const QString jar = QStringLiteral("com/mojang/minecraft/1.21.1/minecraft-1.21.1-client.jar");
    const QStringList libraries{ FS::PathCombine(instance->getLocalLibraryPath(), jar),
                                 FS::PathCombine(APPLICATION->dataRoot(), QStringLiteral("libraries"), jar) };
    for (const QString& path : libraries) {
        if (QFileInfo::exists(path)) {
            cached << path;
            break;
        }
    }

    const QDir mods(FS::PathCombine(instance->gameRoot(), QStringLiteral("mods")));
    for (const QString& name : mods.entryList({ QStringLiteral("*.jar") }, QDir::Files)) {
        cached << FS::PathCombine(mods.absolutePath(), name);
    }
    return cached;
}

/// Слот из ответа сервера (head/chest/legs/feet) — он точнее, чем разбор id.
int slotIndex(const QString& slot)
{
    if (slot == QLatin1String("head"))
        return 0;
    if (slot == QLatin1String("chest"))
        return 1;
    if (slot == QLatin1String("legs"))
        return 2;
    if (slot == QLatin1String("feet"))
        return 3;
    return -1;
}

QByteArray readAsset(const QString& jar, const QString& path)
{
    MMCZip::ArchiveReader reader(jar);
    const auto result = reader.readFile(path);
    return result ? *result : QByteArray();
}

/// Jars whose file name looks like the namespace go first, so a texture of a
/// big pack is usually found on the first try.
QStringList jarsFor(const QString& ns)
{
    QString compact = ns;
    compact.remove('-').remove('_');
    compact = compact.toLower();

    QStringList preferred;
    QStringList rest;
    for (const QString& jar : assetJars()) {
        QString name = QFileInfo(jar).completeBaseName().toLower();
        name.remove('-').remove('_');
        (compact.isEmpty() || !name.contains(compact) ? rest : preferred) << jar;
    }
    preferred << rest;
    return preferred;
}

QByteArray readAssetByNamespace(const QString& ns, const QString& path)
{
    // Vanilla first for minecraft:, otherwise the mod that matches the id.
    for (const QString& jar : jarsFor(ns)) {
        const QByteArray data = readAsset(jar, path);
        if (!data.isEmpty())
            return data;
    }
    return {};
}

QString prettify(const QString& path)
{
    QString text = path;
    text.replace('_', ' ');
    const QStringList words = text.split(' ', Qt::SkipEmptyParts);
    QStringList out;
    for (const QString& word : words) {
        if (out.isEmpty())
            out << word.left(1).toUpper() + word.mid(1).toLower();
        else if (word.size() > 2)
            out << word.toLower();
        else
            out << word.toLower();
    }
    return out.join(' ');
}

/// Модель ждёт раскладку 64x32 по пикселям. Картинку другого размера
/// (например, 128x64) приводим к ней, иначе UV попадут в чужой кусок.
QImage normalizedArmor(const QImage& image)
{
    if (image.isNull())
        return {};
    if (image.width() == 64 && image.height() == 32)
        return image;
    return image.scaled(64, 32, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

/// Моды кладут оба слоя в один файл: первые 32 строки — слой 1, вторые 32 —
/// слой 2, ниже — части своей модели.
QImage stackedLayer(const QImage& image, int layer)
{
    if (image.isNull() || image.width() != 64 || image.height() < 64)
        return {};
    return image.copy(0, layer == 2 ? 32 : 0, 64, 32);
}

/// Выгрузка игры: вещь -> её модель и текстуры. Файл перечитывается только
/// когда игра его перепишет.
QHash<QString, QJsonObject> armorModelItems()
{
    static QMutex mutex;
    static qint64 stamp = -2;
    static QHash<QString, QJsonObject> items;
    QMutexLocker locker(&mutex);

    auto* instance = InstanceSetup::find();
    const QString path = instance ? FS::PathCombine(instance->gameRoot(), QStringLiteral("config/berry-armor-models.json"))
                                  : QString();
    const QFileInfo info(path);
    const qint64 next = path.isEmpty() || !info.exists() ? -1 : info.lastModified().toMSecsSinceEpoch() + info.size();
    if (next == stamp)
        return items;

    stamp = next;
    items.clear();
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonArray list = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("items")).toArray();
        for (const QJsonValue& value : list) {
            const QJsonObject item = value.toObject();
            const QString id = item.value(QStringLiteral("id")).toString();
            if (!id.isEmpty())
                items.insert(id, item);
        }
    }
    return items;
}

/// Текстуры модели по паспортам из выгрузки: слои кладём друг на друга, как
/// делает игра (у крашеной кожи их два).
QImage armorModelTexture(const QJsonObject& item)
{
    QImage result;
    for (const QJsonValue& value : item.value(QStringLiteral("textures")).toArray()) {
        const QString ref = value.toString();
        const int colon = ref.indexOf(':');
        if (colon <= 0)
            continue;
        const QString ns = ref.left(colon);
        const QString path = ref.mid(colon + 1);
        const QByteArray data = readAssetByNamespace(ns, QStringLiteral("assets/%1/%2").arg(ns, path));
        if (data.isEmpty())
            continue;
        const QImage image = QImage::fromData(data);
        if (image.isNull())
            continue;
        if (result.isNull()) {
            result = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            continue;
        }
        if (result.size() != image.size())
            continue;
        QPainter painter(&result);
        painter.drawImage(0, 0, image);
    }
    return result;
}

QString translatedName(const QString& ns, const QString& path)
{
    // Кэш общий для всех потоков: имена готовятся и в фоне, и в UI.
    static QMutex mutex;
    static QHash<QString, QHash<QString, QString>> cache;
    QMutexLocker locker(&mutex);
    auto& lang = cache[ns];
    if (lang.isEmpty()) {
        const QByteArray data = readAssetByNamespace(ns, QStringLiteral("assets/%1/lang/ru_ru.json").arg(ns));
        if (!data.isEmpty()) {
            const QJsonObject object = QJsonDocument::fromJson(data).object();
            for (auto it = object.begin(); it != object.end(); ++it) {
                if (it.value().isString())
                    lang.insert(it.key(), it.value().toString());
            }
        }
        if (lang.isEmpty())
            lang.insert(QStringLiteral("."), QString());  // «уже пробовали»
    }
    const QString itemKey = QStringLiteral("item.%1.%2").arg(ns, path);
    if (lang.contains(itemKey))
        return lang.value(itemKey);
    const QString blockKey = QStringLiteral("block.%1.%2").arg(ns, path);
    return lang.value(blockKey);
}

}  // namespace

QVector<WornPiece> parseWorn(const QJsonObject& profile)
{
    QVector<WornPiece> result;
    if (!profile.value(QStringLiteral("ok")).toBool())
        return result;

    for (const QString& key : { QStringLiteral("armor"), QStringLiteral("curios") }) {
        const bool armor = key == QLatin1String("armor");
        const QJsonArray list = profile.value(key).toArray();
        for (const QJsonValue& value : list) {
            const QJsonObject item = value.toObject();
            const QString id = item.value(QStringLiteral("id")).toString();
            if (id.isEmpty())
                continue;
            result.append({ item.value(QStringLiteral("slot")).toString(), id, armor });
        }
    }
    return result;
}

QString wornSlotName(const QString& slot, bool armor)
{
    if (!armor) {
        if (slot == QLatin1String("head"))
            return QStringLiteral("Голова");
        if (slot == QLatin1String("feet"))
            return QStringLiteral("Ноги");
    }
    static const QHash<QString, QString> names{
        { QStringLiteral("head"), QStringLiteral("Шлем") },
        { QStringLiteral("chest"), QStringLiteral("Нагрудник") },
        { QStringLiteral("legs"), QStringLiteral("Штаны") },
        { QStringLiteral("feet"), QStringLiteral("Ботинки") },
        { QStringLiteral("necklace"), QStringLiteral("Шея") },
        { QStringLiteral("ring"), QStringLiteral("Кольцо") },
        { QStringLiteral("belt"), QStringLiteral("Пояс") },
        { QStringLiteral("hands"), QStringLiteral("Руки") },
        { QStringLiteral("bracelet"), QStringLiteral("Браслет") },
        { QStringLiteral("charm"), QStringLiteral("Оберег") },
        { QStringLiteral("back"), QStringLiteral("Спина") },
        { QStringLiteral("body"), QStringLiteral("Тело") },
        { QStringLiteral("mask"), QStringLiteral("Маска") },
        { QStringLiteral("curio"), QStringLiteral("Курио") },
    };
    return names.value(slot, slot);
}

QString wornItemName(const QString& id)
{
    static QMutex mutex;
    static QHash<QString, QString> cache;
    QMutexLocker locker(&mutex);
    if (cache.contains(id))
        return cache.value(id);

    const int colon = id.indexOf(':');
    const QString ns = colon > 0 ? id.left(colon) : QStringLiteral("minecraft");
    const QString path = colon > 0 ? id.mid(colon + 1) : id;
    QString name = translatedName(ns, path);
    if (name.isEmpty())
        name = prettify(path);
    cache.insert(id, name);
    return name;
}

int wornArmorSlot(const QString& id)
{
    if (id.isEmpty())
        return -1;
    const QString path = id.mid(id.indexOf(':') + 1);
    // Порядок важен: "leggings" не должно ловиться как "legs" и наоборот.
    if (path.contains(QStringLiteral("helmet")) || path.contains(QStringLiteral("_head")))
        return 0;
    if (path.contains(QStringLiteral("chestplate")) || path.contains(QStringLiteral("elytra")) ||
        path.endsWith(QStringLiteral("_chest")))
        return path.contains(QStringLiteral("elytra")) ? -1 : 1;
    if (path.contains(QStringLiteral("leggings")) || path.contains(QStringLiteral("_legs")) ||
        path.contains(QStringLiteral("_pants")))
        return 2;
    if (path.contains(QStringLiteral("boots")) || path.contains(QStringLiteral("_feet")) ||
        path.contains(QStringLiteral("_shoes")))
        return 3;
    return -1;
}

QImage wornArmorTexture(const QString& id, int layer)
{
    if (layer != 1 && layer != 2)
        return {};
    const int colon = id.indexOf(':');
    const QString ns = colon > 0 ? id.left(colon) : QStringLiteral("minecraft");
    QString path = colon > 0 ? id.mid(colon + 1) : id;

    QStringList bases{ path };
    // Моды называют части по-разному: iron_plate_armor_head, miku_helmet,
    // beach_hat. Все эти хвосты не входят в имя текстуры.
    static const QStringList suffixes{
        QStringLiteral("_helmet"),   QStringLiteral("_head"),     QStringLiteral("_chestplate"),
        QStringLiteral("_chest"),    QStringLiteral("_leggings"), QStringLiteral("_legs"),
        QStringLiteral("_pants"),    QStringLiteral("_boots"),    QStringLiteral("_feet"),
        QStringLiteral("_shoes"),    QStringLiteral("_helm"),     QStringLiteral("_hat"),
        QStringLiteral("_hood"),     QStringLiteral("_cap"),      QStringLiteral("_crown"),
        QStringLiteral("_mask"),     QStringLiteral("_visor"),    QStringLiteral("_goggles"),
        QStringLiteral("_headgear"), QStringLiteral("_armor"),    QStringLiteral("_piece"),
    };
    for (const QString& suffix : suffixes) {
        if (path.endsWith(suffix)) {
            bases << path.left(path.size() - suffix.size());
            break;
        }
    }

    // Имена, которые встречаются у модов: со слоем в имени (ванильный стиль)
    // и без него (один файл на все части: botania, armoroftheages).
    struct Candidate {
        QString file;
        bool explicitLayer;
    };
    QVector<Candidate> names;
    for (const QString& base : bases) {
        names.append({ QStringLiteral("%1_layer_%2").arg(base).arg(layer), true });
        names.append({ QStringLiteral("%1_armor_layer_%2").arg(base).arg(layer), true });
        names.append({ QStringLiteral("armor_%1").arg(base), false });
        names.append({ base, false });
    }

    static const QStringList folders{
        QStringLiteral("models/armor"), QStringLiteral("model"),     QStringLiteral("models"),
        QStringLiteral("armor"),        QStringLiteral("entity/equipment/humanoid"),
    };

    for (const Candidate& candidate : names) {
        for (const QString& folder : folders) {
            const QByteArray data = readAssetByNamespace(
                ns, QStringLiteral("assets/%1/textures/%2/%3.png").arg(ns, folder, candidate.file));
            if (data.isEmpty())
                continue;
            const QImage image = QImage::fromData(data);
            if (image.isNull())
                continue;
            if (candidate.explicitLayer)
                return normalizedArmor(image);
            // Файл без слоя в имени: либо готовая раскладка 64x32, либо оба
            // слоя в одном файле. Остальное — части своей модели мода, по
            // ванильной раскладке их не нарисовать.
            if (image.width() == 64 && image.height() == 32)
                return image;
            const QImage stacked = stackedLayer(image, layer);
            if (!stacked.isNull())
                return stacked;
        }
    }
    return {};
}

QImage wornItemImage(const QString& id)
{
    static QMutex mutex;
    static QHash<QString, QImage> cache;
    {
        QMutexLocker locker(&mutex);
        if (cache.contains(id))
            return cache.value(id);
    }

    const int colon = id.indexOf(':');
    const QString ns = colon > 0 ? id.left(colon) : QStringLiteral("minecraft");
    const QString path = colon > 0 ? id.mid(colon + 1) : id;
    QImage image;

    for (const QString& folder : { QStringLiteral("item"), QStringLiteral("block") }) {
        const QByteArray data = readAssetByNamespace(
            ns, QStringLiteral("assets/%1/textures/%2/%3.png").arg(ns, folder, path));
        if (!data.isEmpty()) {
            image = QImage::fromData(data);
            if (!image.isNull())
                break;
        }
    }

    {
        QMutexLocker locker(&mutex);
        cache.insert(id, image);
    }
    return image;
}

ArmorModel wornArmorModel(const QString& id)
{
    const QJsonObject item = armorModelItems().value(id);
    if (item.isEmpty())
        return {};
    return parseArmorModel(item, armorModelTexture(item));
}

/// Слои модов (рога шлема, очки, рюкзак) снимаются игрой для одного надетого
/// набора. Берём их, только если набор на сервере всё ещё тот же.
ArmorExtras wornExtras(const QJsonObject& profile)
{
    auto* instance = InstanceSetup::find();
    if (!instance)
        return {};
    const QString path = FS::PathCombine(instance->gameRoot(), QStringLiteral("config/berry-armor-extras.json"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QHash<QString, QString> worn;
    for (const WornPiece& piece : parseWorn(profile)) {
        if (piece.armor && !worn.contains(piece.slot))
            worn.insert(piece.slot, piece.id);
    }
    const QHash<QString, QString> captured = armorExtrasWorn(root);
    for (auto it = captured.begin(); it != captured.end(); ++it) {
        if (worn.value(it.key()) != it.value())
            return {};
    }
    return parseArmorExtras(root);
}

WornData buildWorn(const QJsonObject& profile)
{
    WornData result;
    for (const WornPiece& worn : parseWorn(profile)) {
        WornPieceView piece;
        piece.slot = worn.slot;
        piece.id = worn.id;
        piece.armor = worn.armor;
        piece.name = wornItemName(worn.id);
        piece.icon = wornItemImage(worn.id);
        if (worn.armor) {
            const int serverSlot = slotIndex(worn.slot);
            const int slot = serverSlot >= 0 ? serverSlot : wornArmorSlot(worn.id);
            if (slot >= 0 && result.armor[slot].isNull() && !result.armorModels[slot].isValid()) {
                // Сначала модель из игры: у модов своя геометрия.
                result.armorModels[slot] = wornArmorModel(worn.id);
                if (!result.armorModels[slot].isValid())
                    result.armor[slot] = wornArmorTexture(worn.id, slot == 2 ? 2 : 1);
            }
        }
        result.pieces.append(piece);
    }
    result.extras = wornExtras(profile);
    return result;
}

}  // namespace berry
