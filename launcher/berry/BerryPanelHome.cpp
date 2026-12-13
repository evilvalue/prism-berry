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
#include "berry/BerryServers.h"
#include "berry/BerrySkin.h"
#include "berry/BerrySkin3D.h"
#include "berry/BerryTweaks.h"
#include "berry/BerryUpdater.h"
#include "berry/BerryWorn.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/launch/MinecraftTarget.h"

namespace berry {

QWidget* Panel::buildHome()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 24, 30, 26);
    layout->setSpacing(16);

    auto* hero = new Card(Card::Flat, content);
    auto* heroRow = new QHBoxLayout(hero);
    heroRow->setContentsMargins(26, 24, 26, 24);
    heroRow->setSpacing(26);

    auto* left = new QVBoxLayout;
    left->setSpacing(0);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    m_chip = new QLabel(hero);
    setPill(m_chip, tr("Проверяю сборку"), ToneMuted);
    head->addWidget(m_chip, 0, Qt::AlignVCenter);
    head->addStretch(1);
    left->addLayout(head);

    left->addSpacing(14);
    auto* heroTitle = textLabel(QStringLiteral("BerryTrip"), 32, QFont::Bold, theme::Text, hero);
    heroTitle->setWordWrap(false);
    left->addWidget(heroTitle);

    // Login lives here: the account is one nick and one button, it does not
    // deserve a page of its own.
    left->addSpacing(18);
    left->addWidget(textLabel(tr("Ник в Minecraft"), 12, QFont::Medium, theme::Muted, hero));
    left->addSpacing(6);

    auto* nickRow = new QHBoxLayout;
    nickRow->setSpacing(8);
    m_nick = new QLineEdit(hero);
    m_nick->setPlaceholderText(tr("3–16: латиница, цифры, _"));
    m_nick->setToolTip(tr("Ник: 3–16 символов, латиница, цифры и _"));
    m_nick->setMinimumHeight(42);
    m_nick->setFont(theme::ui(14));
    m_nick->setClearButtonEnabled(true);
    connect(m_nick, &QLineEdit::returnPressed, this, &Panel::onAuthClicked);
    nickRow->addWidget(m_nick, 1);

    auto* loginButton = button(tr("Войти"), hero, Button::Primary);
    loginButton->setIconPainter(theme::paintTelegram);
    loginButton->setMinimumWidth(140);
    loginButton->setFixedHeight(42);
    m_login = loginButton;
    connect(m_login, &QPushButton::clicked, this, &Panel::onAuthClicked);
    nickRow->addWidget(m_login, 0);
    left->addLayout(nickRow);

    left->addSpacing(10);
    m_authStatus = new QLabel(hero);
    m_authStatus->setWordWrap(true);
    m_authStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setStatusLabel(m_authStatus, tr("Введи ник и подтверди вход в Telegram."), theme::Dim);
    left->addWidget(m_authStatus);

    auto* accountRow = new QHBoxLayout;
    accountRow->setSpacing(6);
    m_openTelegram = button(tr("Скопировать ссылку"), hero, Button::Ghost, theme::Icon::Copy, true);
    m_openTelegram->hide();
    connect(m_openTelegram, &QPushButton::clicked, this, [this] {
        const QString link = m_auth->pendingLink();
        if (link.isEmpty()) {
            setStatusLabel(m_authStatus, tr("Ссылка ещё не получена — начни вход заново."), theme::Warn);
            return;
        }
        QApplication::clipboard()->setText(link);
        authNote(tr("Ссылка скопирована — открой её в Telegram."), theme::Ok);
    });
    m_logout = button(tr("Выйти"), hero, Button::GhostDanger, theme::Icon::Logout, true);
    connect(m_logout, &QPushButton::clicked, this, [this] {
        m_auth->logout();
        m_authNote.clear();
        refreshAuth();
    });
    accountRow->addWidget(m_openTelegram);
    accountRow->addWidget(m_logout);
    accountRow->addStretch(1);
    left->addLayout(accountRow);

    left->addSpacing(16);
    left->addWidget(divider(hero));
    left->addSpacing(16);

    left->addWidget(textLabel(tr("Сервер"), 12, QFont::Medium, theme::Muted, hero));
    left->addSpacing(6);
    m_server = new QComboBox(hero);
    m_server->setMinimumHeight(44);
    m_server->setFont(theme::ui(14, QFont::Medium));
    m_server->setCursor(Qt::PointingHandCursor);
    m_server->setMaxVisibleItems(10);
    if (m_servers.isEmpty()) {
        m_server->addItem(tr("Сервер не найден"), 0);
        m_server->setEnabled(false);
    } else {
        for (int i = 0; i < m_servers.size(); ++i)
            m_server->addItem(m_servers.at(i).name, i);
    }
    left->addWidget(m_server);

    left->addSpacing(8);
    m_join = button(tr("Подключиться"), hero, Button::Secondary, theme::Icon::Server, true);
    m_join->setFixedHeight(44);
    m_join->setEnabled(false);
    connect(m_join, &QPushButton::clicked, this, &Panel::onJoin);
    left->addWidget(m_join);

    // The status line gets the full card width: sync messages carry a file name
    // and a step counter, and squeezing them next to the button cut them into
    // three short lines.
    left->addSpacing(18);
    m_status = textLabel(tr("Подготовка…"), 12, QFont::Normal, theme::Muted, hero);
    m_status->setWordWrap(true);
    left->addWidget(m_status);

    left->addSpacing(10);
    auto* playRow = new QHBoxLayout;
    playRow->setSpacing(12);
    m_play = button(tr("Играть"), hero, Button::Primary, theme::Icon::Play, true);
    m_play->setMinimumSize(190, 50);
    m_play->setMaximumHeight(50);
    connect(m_play, &QPushButton::clicked, this, &Panel::onPlay);
    playRow->addWidget(m_play, 0, Qt::AlignVCenter);

    m_retry = button(tr("Повторить"), hero, Button::Ghost, theme::Icon::Refresh, true);
    m_retry->setFixedHeight(30);
    // The same button becomes "Отменить" during a pass; without a width from
    // the original label the layout squeezed it into "Повтор…".
    m_retry->setMinimumWidth(m_retry->sizeHint().width());
    m_retry->hide();
    connect(m_retry, &QPushButton::clicked, this, &Panel::onSyncClicked);
    playRow->addWidget(m_retry, 0, Qt::AlignVCenter);
    playRow->addStretch(1);
    left->addLayout(playRow);

    m_progress = new ProgressBar(hero);
    m_progress->setMaximum(100);
    m_progress->setValue(0);
    m_progress->hide();
    left->addSpacing(12);
    left->addWidget(m_progress);
    left->addStretch(1);

    heroRow->addLayout(left, 1);

    auto* edge = new QFrame(hero);
    edge->setFixedWidth(1);
    edge->setStyleSheet(QStringLiteral("background:#1E2633; border:none;"));
    heroRow->addWidget(edge);

    auto* skinCard = plain(new QWidget(hero));
    skinCard->setFixedWidth(320);
    auto* skinLayout = new QVBoxLayout(skinCard);
    skinLayout->setContentsMargins(0, 0, 0, 0);
    skinLayout->setSpacing(10);

    m_skinPreview = new Skin3D(skinCard);
    m_skinPreview->setMinimumWidth(300);
    m_skinPreview->setMinimumHeight(360);
    m_skinPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    skinLayout->addWidget(m_skinPreview, 1);

    // Что надето на персонаже на сервере: броня (с учётом Cosmetic Armor)
    // и curios. Скрытое косметикой сюда не попадает — сервер отдаёт только
    // те вещи, которые видят другие игроки.
    m_wornBox = plain(new QWidget(skinCard));
    auto* wornLayout = new QVBoxLayout(m_wornBox);
    wornLayout->setContentsMargins(0, 0, 0, 0);
    wornLayout->setSpacing(6);
    m_wornCaption = textLabel(tr("Надето на сервере"), 11, QFont::Medium, theme::Muted, m_wornBox);
    wornLayout->addWidget(m_wornCaption);
    m_wornArmorRow = new QHBoxLayout;
    m_wornArmorRow->setSpacing(6);
    wornLayout->addLayout(m_wornArmorRow);
    m_wornCurioRow = new QHBoxLayout;
    m_wornCurioRow->setSpacing(6);
    wornLayout->addLayout(m_wornCurioRow);
    skinLayout->addWidget(m_wornBox);

    auto* openSkins = button(tr("Скины"), skinCard, Button::Secondary, theme::Icon::Shirt, true);
    openSkins->setToolTip(tr("Открыть панель скинов"));
    connect(openSkins, &QPushButton::clicked, this, [this] { toggleSkinDrawer(!m_drawerOpen); });
    skinLayout->addWidget(openSkins);

    heroRow->addWidget(skinCard, 0);
    layout->addWidget(hero);

    auto* links = new Card(Card::Flat, content);
    auto* linksRow = new QHBoxLayout(links);
    linksRow->setContentsMargins(20, 14, 20, 14);
    linksRow->setSpacing(10);
    linksRow->addWidget(textLabel(QStringLiteral("BerryTrip"), 13, QFont::DemiBold, theme::Text, links), 0,
                        Qt::AlignVCenter);
    linksRow->addStretch(1);
    const auto addLink = [&](theme::Icon icon, const QString& label, const QString& url) {
        auto* b = button(label, links, Button::Ghost, icon, true);
        b->setFixedHeight(34);
        connect(b, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        linksRow->addWidget(b);
    };
    addLink(theme::Icon::Telegram, tr("Канал"), QString::fromLatin1(ChannelUrl));
    addLink(theme::Icon::Telegram, tr("Чат"), QString::fromLatin1(ChatUrl));
    addLink(theme::Icon::Globe, tr("Сайт"), QString::fromLatin1(SiteUrl));
    layout->addWidget(links);
    layout->addStretch(1);

    return page(content);
}

}  // namespace berry
