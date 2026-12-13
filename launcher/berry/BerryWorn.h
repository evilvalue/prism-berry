// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QImage>
#include <QPixmap>
#include <QString>
#include <QVector>

namespace berry {

/// Вещь, которую видно на персонаже на сервере.
struct WornPiece {
    /// Слот: feet, legs, chest, head у брони; necklace, ring и т. п. у curios.
    QString slot;
    QString id;
    /// true — броня, false — curio: у них бывают одинаковые имена слотов.
    bool armor = false;
};

/// Разбор ответа /profile: броня уже с подменой Cosmetic Armor, curios — тоже.
QVector<WornPiece> parseWorn(const QJsonObject& profile);

/// Русское название слота для подписи в подсказке.
QString wornSlotName(const QString& slot, bool armor = true);

/// Название вещи: ru_ru из мода в сборке, иначе аккуратный id.
QString wornItemName(const QString& id);

/// Иконка вещи из текстур мода (или клиента), пустая — если не нашлась.
QPixmap wornItemIcon(const QString& id, int size);

/// 0 — шлем, 1 — нагрудник, 2 — штаны, 3 — ботинки; -1 — не броня
/// (например, элитры или кольцо).
int wornArmorSlot(const QString& id);

/// Текстура модели брони обычной раскладки (layer 1 или 2). Пустая картинка
/// значит, что у мода своя модель и нарисовать её так нельзя.
QImage wornArmorTexture(const QString& id, int layer);

}  // namespace berry
