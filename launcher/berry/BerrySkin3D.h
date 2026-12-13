// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QMatrix4x4>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QVector>
#include <QWidget>

#include "berry/BerryArmorModel.h"

class QMouseEvent;
class QShowEvent;
class QHideEvent;
class QTimer;

namespace berry {

/// Поза модели: те же малые наклоны, что у скина без брони.
struct ArmorPose {
    qreal headX = 0.0, headY = 0.0, headZ = 0.0;
    qreal bodyX = 0.0;
    qreal armSwing = 0.0;
    qreal armOut = 0.0;
};

/// Preview of a Minecraft skin, ported from Quick Skin's in-game preview:
/// the vanilla 64x64 player model with its 0.25 px outer layers and 0.5 px
/// hat, vanilla-style face lighting, the CALM idle stance and drag-to-turn.
class Skin3D : public QWidget {
    Q_OBJECT

   public:
    explicit Skin3D(QWidget* parent = nullptr);

    /// Броня, которая видна на сервере: по текстуре на каждую часть. Пустая
    /// картинка означает «этой части нет».
    void setArmor(const QImage& head, const QImage& chest, const QImage& legs, const QImage& feet);

    /// Модели брони из игры по слотам: шлем, нагрудник, штаны, ботинки.
    /// Годная модель важнее: её и рисуем вместо раскладки из setArmor.
    void setArmorModels(const ArmorModel (&models)[4]);

    /// Чужие слои рендера из игры: рога шлема, очки, рюкзак.
    void setArmorExtras(const ArmorExtras& extras);

    void setSkin(const QImage& skin);
    void setCape(const QImage& cape);
    void setSlim(bool slim);
    void setYaw(qreal degrees);
    void resetView();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

   protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

   private:
    /// Грань в экранных координатах с глубиной на каждую вершину: модель
    /// рисуется через буфер глубины, поэтому поворот не меняет порядок слоёв.
    struct Face {
        QPointF screen[4];
        qreal z[4] = { 0.0, 0.0, 0.0, 0.0 };
        QRectF uv;
        /// У модели мода свой кусок текстуры на каждую вершину.
        QPolygonF uvQuad;
        QImage texture;
    };

    void rebuildShades();
    void collectModel(QVector<Face>& faces) const;
    void collectExtras(QVector<Face>& faces, const ArmorPose& pose) const;

    void collectArmor(QVector<Face>& faces, const ArmorModel& model, const QVector<QImage>& textures,
                      const ArmorPose& pose) const;
    void collectArmorNode(QVector<Face>& faces, const ArmorNode& node, const QMatrix4x4& parent,
                          const QVector<QImage>& textures, const ArmorPose& pose, bool joint) const;
    void collectPart(QVector<Face>& faces, const QVector<QImage>& textures, qreal w, qreal h, qreal d,
                     qreal cx, qreal cy, qreal cz, qreal px, qreal py, qreal pz, qreal rx, qreal ry,
                     qreal rz, QPoint uvBase, qreal inflate) const;
    void drawModel(QPainter& painter);
    void fillTriangle(const QPointF* point, const qreal* z, const QPointF* uv, int a, int b, int c,
                      const QImage& texture);

    QImage m_skin;
    QImage m_cape;
    QVector<QImage> m_skinShades;
    QVector<QImage> m_capeShades;
    /// Чужие слои и их затенённые копии: по набору на сустав.
    ArmorExtras m_extras;
    QVector<QVector<QImage>> m_extrasShades;
    QImage m_armor[4];
    ArmorModel m_armorModels[4];
    /// Картинка модели и буфер глубины: ближняя грань затирает дальнюю.
    QImage m_canvas;
    QVector<float> m_depth;
    /// Ключи исходных картинок: с ними повторная установка той же брони дешева.
    qint64 m_armorKeys[4] = { 0, 0, 0, 0 };
    QVector<QImage> m_armorShades[4];
    bool m_slim = false;
    /// Старый скин 64x32: общая текстура конечностей и без внешнего слоя.
    bool m_legacySkin = false;
    qreal m_yaw = 20.0;
    qreal m_targetYaw = 20.0;
    QPointF m_drag;
    bool m_dragging = false;
    QElapsedTimer m_clock;
    QTimer* m_timer = nullptr;
};

}  // namespace berry
