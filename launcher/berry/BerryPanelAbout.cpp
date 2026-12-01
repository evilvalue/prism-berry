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
#include <QDesktopServices>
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

QWidget* Panel::buildAbout()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("О лаунчере"), QString()));

    auto* head = new Card(Card::Flat, content);
    auto* headRow = new QHBoxLayout(head);
    headRow->setContentsMargins(24, 22, 24, 22);
    headRow->setSpacing(18);

    auto* logo = new QLabel(head);
    logo->setPixmap(QPixmap(QStringLiteral(":/berry/app-icon.png"))
                        .scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    logo->setFixedSize(64, 64);
    headRow->addWidget(logo, 0, Qt::AlignVCenter);

    auto* text = new QVBoxLayout;
    text->setSpacing(4);
    text->addWidget(textLabel(QStringLiteral("BerryTrip"), 20, QFont::DemiBold, theme::Text, head));
    text->addWidget(textLabel(tr("Версия %1").arg(Config::version()), 12, QFont::Normal, theme::Dim, head));
    headRow->addLayout(text, 1);
    layout->addWidget(head);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* links = new Card(Card::Flat, content);
    auto* linksLayout = new QVBoxLayout(links);
    linksLayout->setContentsMargins(20, 18, 20, 18);
    linksLayout->setSpacing(4);
    linksLayout->addWidget(sectionTitle(tr("Ссылки"), links));
    linksLayout->addSpacing(8);

    const auto addLink = [&](theme::Icon icon, const QString& text, const QString& url) {
        auto* b = button(text, links, Button::Ghost, icon, true);
        b->setFixedHeight(38);
        connect(b, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        linksLayout->addWidget(b);
    };
    addLink(theme::Icon::Telegram, tr("Канал"), QString::fromLatin1(ChannelUrl));
    addLink(theme::Icon::Telegram, tr("Чат"), QString::fromLatin1(ChatUrl));
    addLink(theme::Icon::Globe, tr("Сайт"), QString::fromLatin1(SiteUrl));
    addLink(theme::Icon::External, tr("Исходники (GPL-3.0)"), QString::fromLatin1(SourcesUrl));
    addLink(theme::Icon::External, tr("Prism Launcher — оригинал"), QString::fromLatin1(UpstreamUrl));
    links->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    columns->addWidget(links, 1, Qt::AlignTop);

    auto* right = new QVBoxLayout;
    right->setSpacing(16);

    auto* updateCard = new Card(Card::Flat, content);
    auto* updateLayout = new QVBoxLayout(updateCard);
    updateLayout->setContentsMargins(20, 18, 20, 18);
    updateLayout->setSpacing(10);
    updateLayout->addWidget(sectionTitle(tr("Обновление"), updateCard));
    auto* check = button(tr("Проверить обновление"), updateCard, Button::Primary, theme::Icon::Refresh, true);
    check->setFixedHeight(38);
    connect(check, &QPushButton::clicked, this, &Panel::checkUpdates);
    updateLayout->addWidget(check, 0, Qt::AlignLeft);
    m_aboutUpdate = button(tr("Скачать обновление"), updateCard, Button::Secondary, theme::Icon::Download, true);
    m_aboutUpdate->setFixedHeight(36);
    m_aboutUpdate->hide();
    connect(m_aboutUpdate, &QPushButton::clicked, this, &Panel::installUpdate);
    updateLayout->addWidget(m_aboutUpdate, 0, Qt::AlignLeft);
    m_autoUpdate = new QCheckBox(tr("Обновляться автоматически"), updateCard);
    m_autoUpdate->setChecked(autoUpdateWanted());
    m_autoUpdate->setToolTip(tr("Лаунчер сам проверяет и скачивает обновление в фоне. "
                               "Установка — по кнопке, игра при этом не прерывается."));
    connect(m_autoUpdate, &QCheckBox::toggled, this, [this](bool on) {
        if (m_instance && m_instance->settings())
            m_instance->settings()->set(QStringLiteral("BerryAutoUpdate"), on);
        if (on && m_updateCanAuto && !m_updateReady && m_updater && !m_updater->isDownloading()) {
            if (m_aboutStatus)
                m_aboutStatus->setText(tr("Скачиваю обновление в фоне…"));
            m_updater->download();
        }
    });
    updateLayout->addWidget(m_autoUpdate, 0, Qt::AlignLeft);
    m_aboutStatus = textLabel(QString(), 12, QFont::Normal, theme::Dim, updateCard);
    updateLayout->addWidget(m_aboutStatus);
    right->addWidget(updateCard);

    auto* legal = new Card(Card::Flat, content);
    auto* legalLayout = new QVBoxLayout(legal);
    legalLayout->setContentsMargins(20, 18, 20, 18);
    legalLayout->setSpacing(8);
    legalLayout->addWidget(sectionTitle(tr("Лицензия"), legal));
    legalLayout->addWidget(textLabel(
        tr("GNU GPL v3. Исходный код: github.com/evilvalue/prism-berry, ветка berry, тег v%1 — он "
           "соответствует полученному файлу. © 2022-2026 Prism Launcher Contributors, © 2021-2022 PolyMC "
           "Contributors, © 2012-2021 MultiMC Contributors, © 2026 BerryTrip.\n\n"
           "Minecraft — торговая марка Mojang Studios. Проект не связан с Mojang и Microsoft.")
            .arg(Config::version()),
        12, QFont::Normal, theme::Dim, legal));
    right->addWidget(legal);
    right->addStretch(1);

    columns->addLayout(right, 1);
    layout->addLayout(columns);
    layout->addStretch(1);

    return page(content);
}

}  // namespace berry
