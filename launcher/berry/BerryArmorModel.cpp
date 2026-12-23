// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryArmorModel.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <algorithm>

namespace berry {

namespace {

qreal number(const QJsonObject& object, const char* key)
{
    return object.value(QLatin1String(key)).toDouble();
}

ArmorNode parseNode(const QJsonObject& object, qreal texW, qreal texH)
{
    ArmorNode node;
    node.x = number(object, "x");
    node.y = number(object, "y");
    node.z = number(object, "z");
    node.rx = number(object, "rx");
    node.ry = number(object, "ry");
    node.rz = number(object, "rz");
    node.visible = object.value(QLatin1String("vis")).toBool(true);

    for (const QJsonValue& cube : object.value(QLatin1String("cubes")).toArray()) {
        for (const QJsonValue& polygon : cube.toArray()) {
            const QJsonArray corners = polygon.toArray();
            if (corners.size() < 4)
                continue;
            ArmorQuad quad;
            bool good = true;
            for (int i = 0; i < 4; ++i) {
                const QJsonArray corner = corners.at(i).toArray();
                if (corner.size() < 5) {
                    good = false;
                    break;
                }
                quad.pos[i][0] = corner.at(0).toDouble();
                quad.pos[i][1] = corner.at(1).toDouble();
                quad.pos[i][2] = corner.at(2).toDouble();
                quad.uv[i] = QPointF(corner.at(3).toDouble() * texW, corner.at(4).toDouble() * texH);
            }
            if (good)
                node.quads.append(quad);
        }
    }

    const QJsonObject children = object.value(QLatin1String("children")).toObject();
    for (auto it = children.begin(); it != children.end(); ++it) {
        ArmorNode child = parseNode(it.value().toObject(), texW, texH);
        child.name = it.key();
        node.children.append(child);
    }
    return node;
}

/// Отпечаток геометрии: с ним тени не пересобираются на каждую перерисовку.
qint64 nodeKey(const ArmorNode& node)
{
    qint64 key = qint64(node.quads.size()) * 31 + node.children.size();
    for (const ArmorQuad& quad : node.quads) {
        key = key * 1000003 + qint64(quad.pos[0][0] * 100) * 7 + qint64(quad.pos[0][1] * 100);
        key = key * 1000003 + qint64(quad.uv[0].x() * 100) + qint64(quad.uv[0].y() * 100) * 13;
    }
    for (const ArmorNode& child : node.children)
        key = key * 1000003 + nodeKey(child);
    return key;
}

}  // namespace

ArmorModel parseArmorModel(const QJsonObject& item, const QImage& texture)
{
    ArmorModel model;
    if (texture.isNull())
        return model;

    const qreal texW = std::max(1, texture.width());
    const qreal texH = std::max(1, texture.height());
    model.texture = texture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    model.slot = item.value(QLatin1String("slot")).toString();
    model.root = parseNode(item.value(QLatin1String("part")).toObject(), texW, texH);
    model.key = texture.cacheKey() * 1000003 + nodeKey(model.root);
    return model;
}

QHash<QString, QString> armorExtrasWorn(const QJsonObject& root)
{
    QHash<QString, QString> worn;
    const QJsonObject object = root.value(QLatin1String("worn")).toObject();
    for (auto it = object.begin(); it != object.end(); ++it)
        worn.insert(it.key(), it.value().toString());
    return worn;
}

ArmorExtras parseArmorExtras(const QJsonObject& root)
{
    ArmorExtras extras;
    // format 2 — вершины в пикселях модели (раньше игра писала доли блока,
    // и слои выходили в 16 раз меньше). Старый формат не читаем.
    if (root.value(QLatin1String("format")).toInt() != 2)
        return extras;

    for (const QJsonValue& value : root.value(QLatin1String("textures")).toArray()) {
        const QByteArray bytes = QByteArray::fromBase64(value.toString().toLatin1());
        QImage image = QImage::fromData(bytes);
        extras.textures.append(image.isNull() ? QImage() : image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    }

    const QJsonObject joints = root.value(QLatin1String("joints")).toObject();
    for (auto it = joints.begin(); it != joints.end(); ++it) {
        QVector<ArmorExtraQuad> quads;
        for (const QJsonValue& value : it.value().toArray()) {
            const QJsonArray array = value.toArray();
            // Первое число — текстура, дальше четыре вершины по пять чисел.
            if (array.size() < 21)
                continue;
            ArmorExtraQuad quad;
            quad.texture = array.at(0).toInt();
            if (quad.texture < 0 || quad.texture >= extras.textures.size() || extras.textures.at(quad.texture).isNull())
                continue;
            for (int i = 0; i < 4; ++i) {
                const int base = 1 + i * 5;
                quad.pos[i][0] = array.at(base).toDouble();
                quad.pos[i][1] = array.at(base + 1).toDouble();
                quad.pos[i][2] = array.at(base + 2).toDouble();
                quad.uv[i] = QPointF(array.at(base + 3).toDouble(), array.at(base + 4).toDouble());
            }
            quads.append(quad);
        }
        if (!quads.isEmpty())
            extras.joints.insert(it.key(), quads);
    }

    qint64 key = extras.textures.size() * 1000003;
    for (auto it = extras.joints.begin(); it != extras.joints.end(); ++it) {
        key = key * 1000003 + it.key().size() + it.value().size();
        for (const ArmorExtraQuad& quad : it.value())
            key = key * 1000003 + quad.texture + qint64(quad.pos[0][0] * 100) + qint64(quad.pos[0][1] * 100) * 7 +
                  qint64(quad.uv[0].x() * 1000) + qint64(quad.uv[0].y() * 1000) * 13;
    }
    extras.key = key;
    return extras;
}

}  // namespace berry
