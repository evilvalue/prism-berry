// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryPanel.h"
#include "berry/BerryPanelUi.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPair>
#include <QPixmap>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadialGradient>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>

#include "Application.h"
#include "LaunchMode.h"
#include "berry/BerryAuth.h"
#include "berry/BerryConfig.h"
#include "berry/BerryDevTools.h"
#include "berry/BerryInstance.h"
#include "berry/BerryPackSync.h"
#include "berry/BerryPing.h"
#include "berry/BerryPublishPage.h"
#include "berry/BerryServers.h"
#include "berry/BerrySkin.h"
#include "berry/BerrySkin3D.h"
#include "berry/BerryTweaks.h"
#include "berry/BerryUpdater.h"
#include "berry/DevConsole.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/launch/MinecraftTarget.h"

namespace berry {

QWidget* Panel::buildSkinDrawer()
{
    m_drawerScrim = new Scrim(this);
    m_drawerScrim->hide();
    static_cast<Scrim*>(m_drawerScrim)->onClick = [this] { toggleSkinDrawer(false); };
    m_scrimEffect = new QGraphicsOpacityEffect(m_drawerScrim);
    m_scrimEffect->setOpacity(0.0);
    m_drawerScrim->setGraphicsEffect(m_scrimEffect);

    m_drawer = new Card(Card::Flat, this);
    m_drawer->hide();
    auto* outer = new QVBoxLayout(m_drawer);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(m_drawer);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;border:none;}"));
    scroll->viewport()->setAutoFillBackground(false);

    auto* content = new QWidget(scroll);
    content->setAttribute(Qt::WA_StyledBackground, false);
    content->setStyleSheet(QStringLiteral("background:transparent;"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    head->addWidget(textLabel(tr("Скины"), 20, QFont::DemiBold, theme::Text, content), 1);
    auto* closeDrawer = button(QString(), content, Button::IconOnly, theme::Icon::Close, true);
    closeDrawer->setFixedSize(34, 30);
    closeDrawer->setToolTip(tr("Закрыть"));
    connect(closeDrawer, &QPushButton::clicked, this, [this] { toggleSkinDrawer(false); });
    head->addWidget(closeDrawer, 0, Qt::AlignVCenter);
    layout->addLayout(head);

    auto* modelGroup = new QButtonGroup(content);
    modelGroup->setExclusive(true);
    auto* modelRow = new QHBoxLayout;
    modelRow->setSpacing(8);
    const auto addModel = [&](const QString& text, const QString& value) {
        auto* b = button(text, content, Button::Segment);
        b->setCheckable(true);
        modelGroup->addButton(b);
        connect(b, &QPushButton::clicked, this, [this, value] {
            Skins::setModel(value);
            refreshSkins();
        });
        modelRow->addWidget(b, 1);
        return b;
    };
    m_modelAuto = addModel(tr("Авто"), QStringLiteral("auto"));
    m_modelClassic = addModel(tr("Классическая"), QStringLiteral("classic"));
    m_modelSlim = addModel(tr("Тонкая"), QStringLiteral("slim"));
    layout->addLayout(modelRow);

    m_skinPagePreview = new Skin3D(content);
    m_skinPagePreview->setFixedHeight(340);
    m_skinPagePreview->setToolTip(tr("Крути модель мышью, двойной клик — сброс"));
    m_skinPagePreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    layout->addWidget(m_skinPagePreview);

    auto* skinActions = new QHBoxLayout;
    skinActions->setSpacing(8);
    auto* pickSkinButton = button(tr("Файл"), content, Button::Ghost, theme::Icon::Folder, true);
    pickSkinButton->setFixedHeight(36);
    connect(pickSkinButton, &QPushButton::clicked, this, &Panel::pickSkin);
    auto* applySkinButton = button(tr("Применить"), content, Button::Primary);
    applySkinButton->setFixedHeight(36);
    connect(applySkinButton, &QPushButton::clicked, this, &Panel::applySelectedSkin);
    skinActions->addWidget(pickSkinButton);
    skinActions->addWidget(applySkinButton, 1);
    layout->addLayout(skinActions);

    m_skinList = new QListWidget(content);
    m_skinList->setFont(theme::ui(13));
    m_skinList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_skinList->setFixedHeight(148);
    m_skinList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_skinList);

    layout->addWidget(divider(content));

    auto* capeHead = new QHBoxLayout;
    capeHead->setSpacing(6);
    capeHead->addWidget(textLabel(tr("Плащи"), 13, QFont::DemiBold, theme::Text, content), 1);
    auto* clearCape = button(QString(), content, Button::IconOnly, theme::Icon::Trash, true);
    clearCape->setFixedSize(34, 30);
    clearCape->setToolTip(tr("Убрать плащ"));
    connect(clearCape, &QPushButton::clicked, this, [this] {
        Skins::clearCape();
        setStatusLabel(m_skinStatus, tr("Плащ выключен."), theme::Ok);
        refreshSkins();
    });
    auto* pickCapeButton = button(tr("Файл"), content, Button::Ghost, theme::Icon::Folder, true);
    pickCapeButton->setFixedHeight(32);
    connect(pickCapeButton, &QPushButton::clicked, this, &Panel::pickCape);
    auto* applyCape = button(tr("Включить"), content, Button::Secondary);
    applyCape->setFixedHeight(32);
    connect(applyCape, &QPushButton::clicked, this, [this] {
        auto* item = m_capeList ? m_capeList->currentItem() : nullptr;
        if (!item) {
            setStatusLabel(m_skinStatus, tr("Выбери плащ в списке."), theme::Warn);
            return;
        }
        QString error;
        if (!Skins::activateCape(item->data(Qt::UserRole).toString(), &error)) {
            setStatusLabel(m_skinStatus, error, theme::Err);
            return;
        }
        setStatusLabel(m_skinStatus, tr("Плащ включён."), theme::Ok);
        refreshSkins();
    });
    capeHead->addWidget(pickCapeButton);
    capeHead->addWidget(applyCape);
    capeHead->addWidget(clearCape);
    layout->addLayout(capeHead);

    m_capeList = new QListWidget(content);
    m_capeList->setFont(theme::ui(13));
    m_capeList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_capeList->setFixedHeight(110);
    m_capeList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_capeList);

    m_skinStatus = new QLabel(content);
    m_skinStatus->setWordWrap(true);
    setStatusLabel(m_skinStatus, tr("Проверяю скины…"), theme::Dim);
    layout->addWidget(m_skinStatus);
    layout->addStretch(1);

    connect(m_skinList, &QListWidget::itemSelectionChanged, this, [this] {
        if (auto* item = m_skinList->currentItem())
            refreshSkinPreview(item->data(Qt::UserRole).toString());
    });

    scroll->setWidget(content);
    outer->addWidget(scroll);

    m_drawerSlide = new QPropertyAnimation(m_drawer, "geometry", this);
    m_drawerSlide->setDuration(260);
    m_drawerSlide->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_drawerSlide, &QPropertyAnimation::finished, this, [this] {
        if (!m_drawerOpen && m_drawer) {
            m_drawer->hide();
            if (m_drawerScrim)
                m_drawerScrim->hide();
        }
    });

    m_drawerFade = new QPropertyAnimation(m_scrimEffect, "opacity", this);
    m_drawerFade->setDuration(220);
    m_drawerFade->setEasingCurve(QEasingCurve::OutCubic);

    return m_drawer;
}

void Panel::layoutSkinDrawer()
{
    if (!m_drawer || !m_drawerScrim)
        return;
    constexpr int top = 48;
    constexpr int margin = 12;
    const int drawerWidth = qMin(430, qMax(330, width() - margin * 2));
    m_drawerScrim->setGeometry(0, top, width(), qMax(0, height() - top));
    m_drawerRect = QRect(width() - drawerWidth - margin, top + margin, drawerWidth,
                         qMax(0, height() - top - margin * 2));
    if (m_drawerSlide && m_drawerSlide->state() == QAbstractAnimation::Running)
        return;
    m_drawer->setGeometry(m_drawerOpen ? m_drawerRect : m_drawerRect.translated(drawerWidth + margin, 0));
}

void Panel::toggleSkinDrawer(bool open)
{
    if (!m_drawer || !m_drawerSlide)
        return;
    if (open == m_drawerOpen && m_drawerSlide->state() != QAbstractAnimation::Running) {
        if (open)
            refreshSkins();
        return;
    }

    layoutSkinDrawer();
    const QRect openRect = m_drawerRect;
    const QRect closedRect = openRect.translated(openRect.width() + 24, 0);
    m_drawerOpen = open;

    if (open) {
        refreshSkins();
        m_drawerScrim->show();
        m_drawerScrim->raise();
        m_drawer->show();
        m_drawer->raise();
    }

    if (m_shot) {
        m_drawer->setGeometry(open ? openRect : closedRect);
        if (m_scrimEffect)
            m_scrimEffect->setOpacity(open ? 1.0 : 0.0);
        if (!open) {
            m_drawer->hide();
            m_drawerScrim->hide();
        }
        return;
    }

    m_drawerSlide->stop();
    m_drawerSlide->setStartValue(m_drawer->geometry());
    m_drawerSlide->setEndValue(open ? openRect : closedRect);
    m_drawerSlide->start();

    m_drawerFade->stop();
    m_drawerFade->setStartValue(m_scrimEffect->opacity());
    m_drawerFade->setEndValue(open ? 1.0 : 0.0);
    m_drawerFade->start();
}

QString Panel::modelValue() const
{
    return Skins::model();
}

void Panel::refreshSkins()
{
    if (!m_skinList || !m_capeList)
        return;

    const QString available = Skins::availability();
    if (!available.isEmpty())
        setStatusLabel(m_skinStatus, available, theme::Warn);

    const QString model = modelValue();
    m_modelAuto->setChecked(model == QLatin1String("auto"));
    m_modelClassic->setChecked(model == QLatin1String("classic"));
    m_modelSlim->setChecked(model == QLatin1String("slim"));

    m_skinList->clear();
    QListWidgetItem* activeSkinItem = nullptr;
    for (const auto& entry : Skins::entries(false)) {
        auto* item = new QListWidgetItem((entry.active ? QStringLiteral("●  ") : QStringLiteral("     ")) + entry.name,
                                         m_skinList);
        item->setData(Qt::UserRole, entry.path);
        item->setToolTip(entry.size + QChar(10) + entry.path);
        if (entry.active)
            activeSkinItem = item;
    }
    if (activeSkinItem)
        m_skinList->setCurrentItem(activeSkinItem);

    m_capeList->clear();
    QListWidgetItem* activeCapeItem = nullptr;
    for (const auto& entry : Skins::entries(true)) {
        auto* item = new QListWidgetItem((entry.active ? QStringLiteral("●  ") : QStringLiteral("     ")) + entry.name,
                                         m_capeList);
        item->setData(Qt::UserRole, entry.path);
        item->setToolTip(entry.size + QChar(10) + entry.path);
        if (entry.active)
            activeCapeItem = item;
    }
    if (activeCapeItem)
        m_capeList->setCurrentItem(activeCapeItem);

    const QString current = Skins::currentSkin();
    refreshSkinPreview(current);

    if (available.isEmpty())
        setStatusLabel(m_skinStatus, tr("Скины готовы: изменения видны в игре без перезапуска лаунчера."), theme::Ok);
}

void Panel::refreshSkinPreview(const QString& path)
{
    if (!m_skinPreview)
        return;

    QImageReader reader(path);
    const QImage image = reader.read();
    const bool slim = modelValue() == QLatin1String("slim") ||
                      (modelValue() == QLatin1String("auto") && Skins::detectSlim(image));
    m_skinPreview->setSlim(slim);
    m_skinPreview->setSkin(image);

    const QString capePath = Skins::currentCape();
    m_skinPreview->setCape(capePath.isEmpty() ? QImage() : QImage(capePath));
    if (m_skinPagePreview) {
        m_skinPagePreview->setSlim(slim);
        m_skinPagePreview->setSkin(image);
        m_skinPagePreview->setCape(capePath.isEmpty() ? QImage() : QImage(capePath));
    }
}

void Panel::pickSkin()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Выбери скин"), QString(),
                                                      tr("Изображения (*.png *.gif)"), nullptr,
                                                      QFileDialog::DontUseNativeDialog);
    if (file.isEmpty())
        return;

    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();
    QString error;
    if (!Skins::applySkin(file, nick, modelValue(), &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    m_pickedSkin = file;
    setStatusLabel(m_skinStatus, tr("Скин установлен: %1").arg(QFileInfo(file).fileName()), theme::Ok);
    refreshSkins();
}

void Panel::applySelectedSkin()
{
    auto* item = m_skinList ? m_skinList->currentItem() : nullptr;
    if (!item) {
        setStatusLabel(m_skinStatus, tr("Выбери скин в списке или нажми «Выбрать файл»."), theme::Warn);
        return;
    }

    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();
    QString error;
    if (!Skins::activateSkin(item->data(Qt::UserRole).toString(), nick, modelValue(), &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    setStatusLabel(m_skinStatus, tr("Скин включён: %1").arg(item->text().mid(3)), theme::Ok);
    refreshSkins();
}

void Panel::pickCape()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Выбери плащ"), QString(),
                                                      tr("Изображения (*.png *.gif)"), nullptr,
                                                      QFileDialog::DontUseNativeDialog);
    if (file.isEmpty())
        return;
    QString error;
    if (!Skins::applyCape(file, &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    setStatusLabel(m_skinStatus, tr("Плащ установлен: %1").arg(QFileInfo(file).fileName()), theme::Ok);
    refreshSkins();
}

}  // namespace berry
