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
#include <QString>
#include <QVector>

#include "berry/BerryArmorModel.h"

namespace berry {

/// Вещь, которую видно на персонаже на сервере.
struct WornPiece {
    /// Слот: feet, legs, chest, head у брони; necklace, ring и т. п. у curios.
    QString slot;
    QString id;
    /// true — броня, false — curio: у них бывают одинаковые имена слотов.
    bool armor = false;
};

/// Готовая к показу вещь: имя и иконка уже вынуты из джарок сборки.
struct WornPieceView {
    QString slot;
    QString id;
    bool armor = false;
    QString name;
    /// 64x64 (или меньше) картинка вещи; пустая — текстуры в сборке нет.
    QImage icon;
};

/// Всё, что нужно карточке и модели. Собирается в фоновом потоке.
struct WornData {
    QVector<WornPieceView> pieces;
    /// Текстуры модели брони: шлем, нагрудник, штаны, ботинки.
    QImage armor[4];
    /// Модели брони из игры (config/berry-armor-models.json). Пустая модель
    /// значит «показать по старой раскладке» из armor.
    ArmorModel armorModels[4];
    /// Чужие слои рендера из игры (рога шлема и такое прочее).
    ArmorExtras extras;
};

/// Разбор ответа /profile: броня уже с подменой Cosmetic Armor, curios — тоже.
QVector<WornPiece> parseWorn(const QJsonObject& profile);

/// Достаёт из джарок названия, иконки и текстуры брони. Читает файлы сборки
/// и потому вызывается только в фоновом потоке (QPixmap там создавать нельзя).
WornData buildWorn(const QJsonObject& profile);

/// Русское название слота для подписи в подсказке.
QString wornSlotName(const QString& slot, bool armor = true);

/// Название вещи: ru_ru из мода в сборке, иначе аккуратный id.
QString wornItemName(const QString& id);

/// Картинка вещи из текстур мода (или клиента): её можно готовить в фоновом
/// потоке, в отличие от QPixmap.
QImage wornItemImage(const QString& id);

/// 0 — шлем, 1 — нагрудник, 2 — штаны, 3 — ботинки; -1 — не броня
/// (например, элитры или кольцо).
int wornArmorSlot(const QString& id);

/// Текстура модели брони обычной раскладки (layer 1 или 2). Пустая картинка
/// значит, что у мода своя модель и нарисовать её так нельзя.
QImage wornArmorTexture(const QString& id, int layer);

/// Модель брони вещи из выгрузки игры. Пустая — выгрузки нет.
ArmorModel wornArmorModel(const QString& id);

}  // namespace berry
