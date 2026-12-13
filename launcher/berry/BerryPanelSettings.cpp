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
#include "berry/BerryShortcuts.h"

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
#include <QMessageBox>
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

    // Windows chooses the built-in card for Java on hybrid laptops unless the
    // app is marked high-performance. The switch is on by default and the
    // preference is set in the background before every launch.
#ifdef Q_OS_WIN
    auto* gpu = new Switch(tr("Дискретная видеокарта"), graphics);
    gpu->setToolTip(tr("Windows запустит Java на быстрой видеокарте; если дискретной нет — на встроенной."));
    gpu->setChecked(Tweaks::gpuPreferenceEnabled());
    connect(gpu, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        Tweaks::setGpuPreferenceEnabled(on);
        if (on && m_instance) {
            const QString java = m_instance->settings()->get(QStringLiteral("JavaPath")).toString();
            if (!java.isEmpty())
                Tweaks::applyGpuPreference(java);
        }
        applyTweaks(on ? tr("Видеокарта: высокая производительность") : tr("Видеокарта: выбор Windows"));
    });
    graphicsLayout->addWidget(gpu);
    auto* gpuHint = textLabel(tr("Windows сам выберет быструю видеокарту для Java. "
                                  "Клавиши и настройки графики не меняются."),
                              12, QFont::Normal, theme::Dim, graphics);
    gpuHint->setWordWrap(true);
    graphicsLayout->addWidget(gpuHint);
#endif

    // One switch for a weak PC: the launcher keeps a copy of the player's own
    // files and writes the preset only on request, so nothing changes by
    // itself and the switch back restores exactly what was there before.
    auto* low = new Switch(tr("Низкие настройки"), graphics);
    low->setToolTip(tr("Для слабых ПК: дистанция 8, частицы минимум, облака и тени выкл, шейдеры выкл."));
    low->setChecked(Tweaks::lowSettingsEnabled());
    connect(low, &QCheckBox::toggled, this, [this, low](bool on) {
        if (m_loading)
            return;
        if (!Tweaks::setLowSettingsEnabled(on)) {
            QMessageBox::information(this, tr("Низкие настройки"),
                                     on ? tr("Не удалось записать настройки. Закрой Minecraft и попробуй снова.")
                                        : tr("Копия настроек не найдена. Включи режим заново."));
            m_loading = true;
            low->setChecked(Tweaks::lowSettingsEnabled());
            m_loading = false;
            return;
        }
        applyTweaks(on ? tr("Низкие настройки включены") : tr("Низкие настройки выключены"));
    });
    graphicsLayout->addWidget(low);
    auto* lowHint = textLabel(tr("При включении сохраняется копия настроек графики и шейдеров. "
                                  "Клавиши не меняются. Выключение вернёт копию."),
                              12, QFont::Normal, theme::Dim, graphics);
    lowHint->setWordWrap(true);
    graphicsLayout->addWidget(lowHint);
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

    // Map sharing between players. The mod is not needed to join: without it
    // the player just sees their own explored terrain.
    auto* mapCard = new Card(Card::Flat, content);
    auto* mapLayout = new QVBoxLayout(mapCard);
    mapLayout->setContentsMargins(20, 18, 20, 18);
    mapLayout->setSpacing(10);
    mapLayout->addWidget(sectionTitle(tr("Карта"), mapCard));
    auto* map = new Switch(tr("Показывать карту других игроков"), mapCard);
    map->setChecked(Tweaks::sharedMapEnabled());
    connect(map, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        if (!Tweaks::setSharedMapEnabled(on)) {
            m_settingsStatus->setText(tr("Не удалось записать настройку карты."));
            return;
        }
        applyTweaks(on ? tr("Карта других игроков включена") : tr("Карта других игроков выключена"));
    });
    mapLayout->addWidget(map);
    auto* mapHint = textLabel(tr("Открытые другими игроками места на карте JourneyMap. Выключено: видна только своя карта. "
                                  "Мод не обязателен для входа на сервер."),
                              12, QFont::Normal, theme::Dim, mapCard);
    mapHint->setWordWrap(true);
    mapLayout->addWidget(mapHint);
    left->addWidget(mapCard);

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
        m_javaPath->setToolTip(m_javaPath->text());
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

    // How the window behaves when the player closes it. Off by default: the
    // cross ends the launcher and the game, and a background process is only
    // there for players who asked for it.
    auto* windowCard = new Card(Card::Flat, content);
    auto* windowLayout = new QVBoxLayout(windowCard);
    windowLayout->setContentsMargins(20, 18, 20, 18);
    windowLayout->setSpacing(10);
    windowLayout->addWidget(sectionTitle(tr("Окно"), windowCard));
    m_closeToTray = new Switch(tr("Свернуть в трей при закрытии"), windowCard);
    m_closeToTray->setToolTip(tr("Выключено: крестик закрывает лаунчер и Minecraft."));
    m_closeToTray->setChecked(m_instance && m_instance->settings() &&
                              m_instance->settings()->get(QStringLiteral("BerryCloseToTray")).toBool());
    connect(m_closeToTray, &QCheckBox::toggled, this, [this](bool on) {
        if (m_instance && m_instance->settings())
            m_instance->settings()->set(QStringLiteral("BerryCloseToTray"), on);
        if (m_closeButton)
            m_closeButton->setToolTip(on ? tr("Свернуть в трей") : tr("Закрыть лаунчер"));
    });
    windowLayout->addWidget(m_closeToTray);
    auto* windowHint = textLabel(tr("Выключено: закрытие лаунчера завершает Minecraft. "
                                    "Включено: лаунчер остаётся в трее, игру можно закрывать отдельно."),
                                  12, QFont::Normal, theme::Dim, windowCard);
    windowHint->setWordWrap(true);
    windowLayout->addWidget(windowHint);
    right->addWidget(windowCard);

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

    // The build editor is a separate program in the developer module. The card
    // is one button: the launcher finds the module and starts it, and contains
    // none of the editor, publishing, backup or console logic itself. Without
    // push.ps1 there is no card at all, so players see no trace of it.
    const QString moduleDir = devToolsDir();
    if (!moduleDir.isEmpty()) {
        auto* devCard = new Card(Card::Flat, content);
        auto* devLayout = new QVBoxLayout(devCard);
        devLayout->setContentsMargins(20, 18, 20, 18);
        devLayout->setSpacing(10);
        devLayout->addWidget(sectionTitle(tr("Сборка"), devCard));
        auto* devHint = textLabel(tr("Редактор сборки — отдельная программа модуля разработчика: что "
                                     "попадает в пак, клиентские моды, публикация, снимки и бекапы, "
                                     "консоль packwiz и настройки заливки на сервер. У игроков его нет."),
                                  12, QFont::Normal, theme::Dim, devCard);
        devHint->setWordWrap(true);
        devLayout->addWidget(devHint);
        m_devPush = button(tr("Открыть редактор сборки"), devCard, Button::Primary, theme::Icon::Sliders, true);
        m_devPush->setFixedHeight(36);
        // The key is read from the shared table, so the tooltip cannot promise
        // a combination the panel does not bind.
        m_devPush->setToolTip(tr("Запустить редактор модуля разработчика (%1)")
                                  .arg(berry::shortcuts::devTools().toString(QKeySequence::NativeText)));
        connect(m_devPush, &QPushButton::clicked, this, &Panel::launchDevTools);
        devLayout->addWidget(m_devPush, 0, Qt::AlignLeft);
        // Where the module was found, so a developer never has to guess which
        // folder (install, junction or checkout) the launcher is using.
        m_devStatus = textLabel(tr("Модуль разработчика: %1").arg(QDir::toNativeSeparators(moduleDir)), 12,
                                QFont::Normal, theme::Dim, devCard);
        m_devStatus->setWordWrap(true);
        devLayout->addWidget(m_devStatus);
        right->addWidget(devCard);
    }

    right->addStretch(1);
    columns->addLayout(right, 1);

    layout->addLayout(columns);
    layout->addStretch(1);

    return page(content);
}

}  // namespace berry
