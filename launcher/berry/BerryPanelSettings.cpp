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

QWidget* Panel::buildSettings()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("Настройки"), QString()));

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* left = new QVBoxLayout;
    left->setSpacing(16);

    auto* graphics = new Card(Card::Flat, content);
    auto* graphicsLayout = new QVBoxLayout(graphics);
    graphicsLayout->setContentsMargins(20, 18, 20, 18);
    graphicsLayout->setSpacing(10);
    graphicsLayout->addWidget(sectionTitle(tr("Графика"), graphics));
    m_packs = new Switch(tr("Ресурспаки"), graphics);
    m_shaders = new Switch(tr("Шейдеры"), graphics);
    connect(m_packs, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        Tweaks::setPacksEnabled(on);
        applyTweaks(tr("Ресурспаки"));
    });
    connect(m_shaders, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        Tweaks::setShadersEnabled(on);
        applyTweaks(tr("Шейдеры"));
    });
    graphicsLayout->addWidget(m_packs);
    graphicsLayout->addWidget(m_shaders);
    left->addWidget(graphics);

    m_modsCard = new Card(Card::Flat, content);
    auto* modsLayout = new QVBoxLayout(m_modsCard);
    modsLayout->setContentsMargins(20, 18, 20, 18);
    modsLayout->setSpacing(10);
    modsLayout->addWidget(sectionTitle(tr("Моды"), m_modsCard));

    m_modGrid = new QGridLayout;
    m_modGrid->setHorizontalSpacing(20);
    m_modGrid->setVerticalSpacing(4);
    modsLayout->addLayout(m_modGrid);
    left->addWidget(m_modsCard);
    rebuildModSwitches();
    left->addStretch(1);
    columns->addLayout(left, 1);

    auto* right = new QVBoxLayout;
    right->setSpacing(16);

    auto* memoryCard = new Card(Card::Flat, content);
    auto* memoryLayout = new QVBoxLayout(memoryCard);
    memoryLayout->setContentsMargins(20, 18, 20, 18);
    memoryLayout->setSpacing(10);
    memoryLayout->addWidget(sectionTitle(tr("Память"), memoryCard));
    auto* memoryRow = new QHBoxLayout;
    memoryRow->setSpacing(8);
    auto* minus = button(QString(), memoryCard, Button::Secondary, theme::Icon::Minus, true);
    minus->setFixedSize(42, 42);
    minus->setToolTip(tr("Меньше памяти"));
    m_memory = new QSpinBox(memoryCard);
    m_memory->setRange(2, qMax(4, totalRamGb()));
    m_memory->setSuffix(tr(" ГБ"));
    m_memory->setMinimumHeight(42);
    m_memory->setAlignment(Qt::AlignCenter);
    m_memory->setFont(theme::ui(14, QFont::Medium));
    m_memory->setButtonSymbols(QAbstractSpinBox::NoButtons);
    auto* plus = button(QString(), memoryCard, Button::Secondary, theme::Icon::Plus, true);
    plus->setFixedSize(42, 42);
    plus->setToolTip(tr("Больше памяти"));
    connect(minus, &QPushButton::clicked, this, [this] { m_memory->setValue(m_memory->value() - 1); });
    connect(plus, &QPushButton::clicked, this, [this] { m_memory->setValue(m_memory->value() + 1); });
    connect(m_memory, &QSpinBox::valueChanged, this, &Panel::onMemoryChanged);
    memoryRow->addWidget(minus);
    memoryRow->addWidget(m_memory, 1);
    memoryRow->addWidget(plus);
    memoryLayout->addLayout(memoryRow);
    right->addWidget(memoryCard);

    auto* javaCard = new Card(Card::Flat, content);
    auto* javaLayout = new QVBoxLayout(javaCard);
    javaLayout->setContentsMargins(20, 18, 20, 18);
    javaLayout->setSpacing(10);
    javaLayout->addWidget(sectionTitle(tr("Java"), javaCard));
    m_javaPath = new QLineEdit(javaCard);
    m_javaPath->setPlaceholderText(tr("Выбирается автоматически"));
    m_javaPath->setMinimumHeight(40);
    connect(m_javaPath, &QLineEdit::editingFinished, this, &Panel::onJavaEdited);
    javaLayout->addWidget(m_javaPath);
    auto* javaRow = new QHBoxLayout;
    javaRow->setSpacing(6);
    auto* browse = button(tr("Обзор"), javaCard, Button::Secondary, theme::Icon::Folder, true);
    browse->setFixedHeight(34);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Выберите Java"), m_javaPath->text(),
                                                          QStringLiteral("javaw.exe (javaw.exe);;Все файлы (*)"),
                                                          nullptr, QFileDialog::DontUseNativeDialog);
        if (path.isEmpty())
            return;
        m_javaPath->setText(QDir::toNativeSeparators(path));
        onJavaEdited();
    });
    auto* autoJava = button(tr("Авто"), javaCard, Button::Ghost);
    autoJava->setFixedHeight(34);
    connect(autoJava, &QPushButton::clicked, this, [this] {
        if (!m_instance || !m_settingsStatus)
            return;
        m_javaPath->clear();
        m_instance->settings()->set(QStringLiteral("OverrideJavaLocation"), false);
        m_settingsStatus->setText(tr("Java выбирается автоматически."));
    });
    javaRow->addWidget(browse);
    javaRow->addWidget(autoJava);
    javaRow->addStretch(1);
    javaLayout->addLayout(javaRow);
    right->addWidget(javaCard);

    auto* actionsCard = new Card(Card::Flat, content);
    auto* actionsLayout = new QVBoxLayout(actionsCard);
    actionsLayout->setContentsMargins(20, 18, 20, 18);
    actionsLayout->setSpacing(10);
    auto* actionsHead = new QHBoxLayout;
    actionsHead->addWidget(sectionTitle(tr("Сброс"), actionsCard), 0, Qt::AlignVCenter);
    actionsHead->addStretch(1);
    actionsLayout->addLayout(actionsHead);
    auto* reset = button(tr("Сбросить конфиги"), actionsCard, Button::GhostDanger, theme::Icon::Trash, true);
    reset->setFixedHeight(36);
    connect(reset, &QPushButton::clicked, this, [this] {
        if (m_instance && m_instance->isRunning()) {
            m_settingsStatus->setText(tr("Сначала закрой Minecraft — при выходе игра перезапишет конфиги."));
            return;
        }
        const auto answer = QMessageBox::question(this, tr("Сбросить конфиги"),
                                                  tr("Настройки модов, графики и управления вернутся к нашим. "
                                                     "Текущие файлы сохранятся в папке инстанса. Продолжить?"),
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;

        const QString backup = Tweaks::resetConfigs();
        if (backup.isEmpty()) {
            m_settingsStatus->setText(tr("Не удалось сбросить конфиги."));
            return;
        }
        m_settingsStatus->setText(tr("Конфиги сброшены. Копия: %1").arg(backup));
        startSync();
    });
    actionsLayout->addWidget(reset, 0, Qt::AlignLeft);
    m_settingsStatus = textLabel(tr("Изменения применяются сразу."), 12, QFont::Normal, theme::Dim, actionsCard);
    actionsLayout->addWidget(m_settingsStatus);
    right->addWidget(actionsCard);

    // The build editor: Prism's "Edit Instance" pages plus the publish page.
    // The editor is a normal action for every player; publishing and the
    // packwiz console come with the separately installed developer module.
    auto* devCard = new Card(Card::Flat, content);
    auto* devLayout = new QVBoxLayout(devCard);
    devLayout->setContentsMargins(20, 18, 20, 18);
    devLayout->setSpacing(10);
    devLayout->addWidget(sectionTitle(tr("Сборка"), devCard));
    auto* devHint = textLabel(tr("Одно окно со всем содержимым сборки — как «Изменить» в Prism, только "
                                 "по-русски: версия и загрузчик, моды, конфиги, ресурспаки, шейдеры, "
                                 "миры, серверы и настройки. Публикация обновления — там же, на странице "
                                 "«Публикация»; она есть там, где установлен модуль разработчика."),
                              12, QFont::Normal, theme::Dim, devCard);
    devHint->setWordWrap(true);
    devLayout->addWidget(devHint);
    m_devPush = button(tr("Редактор сборки"), devCard, Button::Primary, theme::Icon::Sliders, true);
    m_devPush->setFixedHeight(36);
    m_devPush->setToolTip(tr("Открыть редактор сборки"));
    connect(m_devPush, &QPushButton::clicked, this, &Panel::openEditor);
    devLayout->addWidget(m_devPush, 0, Qt::AlignLeft);

    auto* devDivider = divider(devCard);
    devLayout->addWidget(devDivider);

    // The packwiz console is its own tool, not a second button inside a
    // developer menu: it runs commands in the pack checkout, not here.
    auto* consoleHint = textLabel(tr("Консоль packwiz — отдельно от редактора: скачать мод, обновить пак "
                                     "и посмотреть вывод команд в папке сборки."),
                                  12, QFont::Normal, theme::Dim, devCard);
    consoleHint->setWordWrap(true);
    devLayout->addWidget(consoleHint);
    auto* devConsole = button(tr("Открыть консоль"), devCard, Button::Secondary, theme::Icon::Folder, true);
    devConsole->setFixedHeight(34);
    connect(devConsole, &QPushButton::clicked, this, &Panel::openDevConsole);
    devLayout->addWidget(devConsole, 0, Qt::AlignLeft);
    // The console comes with the developer module: a player without it sees no
    // button at all instead of one that only reports "module not installed".
    if (devToolsDir().isEmpty()) {
        consoleHint->hide();
        devConsole->hide();
        devDivider->hide();
    }
    m_devStatus = textLabel(QString(), 12, QFont::Normal, theme::Dim, devCard);
    m_devStatus->setWordWrap(true);
    devLayout->addWidget(m_devStatus);
    right->addWidget(devCard);

    right->addStretch(1);
    columns->addLayout(right, 1);

    layout->addLayout(columns);
    layout->addStretch(1);

    return page(content);
}

}  // namespace berry
