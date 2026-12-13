// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QHash>
#include <QImage>
#include <QPointF>
#include <QString>
#include <QVector>

class QJsonObject;

namespace berry {

/// Четырёхугольник модели: точки в единицах модели и их куски в текстуре
/// (в пикселях картинки). Порядок точек как в игре.
struct ArmorQuad {
    qreal pos[4][3] = {};
    QPointF uv[4];
};

/// Часть модели мода: своя точка опоры, поворот и кубы. Дети двигаются с ней.
struct ArmorNode {
    QString name;
    qreal x = 0.0, y = 0.0, z = 0.0;
    /// Радианы, как в ModelPart: сначала Z, потом Y, потом X.
    qreal rx = 0.0, ry = 0.0, rz = 0.0;
    bool visible = true;
    QVector<ArmorQuad> quads;
    QVector<ArmorNode> children;
};

/// Броня одной вещи такой, какой её рисует игра: текстура и модель.
struct ArmorModel {
    QImage texture;
    /// Слот вещи: head, chest, legs, feet. По нему видно, какие части рисовать.
    QString slot;
    ArmorNode root;
    /// Отпечаток исходных данных: по нему видно, надо ли пересобирать тени.
    qint64 key = 0;

    bool isValid() const { return !texture.isNull() && !root.children.isEmpty(); }
};

/// Разбор записи вещи из config/berry-armor-models.json. Пустая картинка или
/// пустая модель дают негодную ArmorModel — тогда работает старая раскладка.
ArmorModel parseArmorModel(const QJsonObject& item, const QImage& texture);

/// Четырёхугольник чужого слоя рендера: точки в единицах модели (ось Y вниз,
/// 0 на плечах) и UV в долях своей текстуры.
struct ArmorExtraQuad {
    qreal pos[4][3] = {};
    QPointF uv[4];
    int texture = 0;
};

/// Что моды дорисовывают поверх брони (рога шлема, очки, рюкзак), по суставам.
struct ArmorExtras {
    QVector<QImage> textures;
    QHash<QString, QVector<ArmorExtraQuad>> joints;
    /// Отпечаток исходных данных: по нему видно, надо ли пересобирать тени.
    qint64 key = 0;

    bool isValid() const { return !textures.isEmpty() && !joints.isEmpty(); }
};

/// Для какого надетого набора сняты слои: слот → id вещи.
QHash<QString, QString> armorExtrasWorn(const QJsonObject& root);

/// Разбор config/berry-armor-extras.json. Пустой результат — слоёв нет.
ArmorExtras parseArmorExtras(const QJsonObject& root);

}  // namespace berry
