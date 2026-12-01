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

QWidget* Panel::buildDiagnostics()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("Диагностика"), QString()));

    auto* status = new Card(Card::Flat, content);
    auto* statusLayout = new QVBoxLayout(status);
    statusLayout->setContentsMargins(22, 8, 22, 8);
    statusLayout->setSpacing(0);

    const QStringList keys{ tr("Лаунчер"), tr("Экземпляр"), tr("Java"), tr("Моды"), tr("Память"),
                            tr("Диск") };
    for (int i = 0; i < keys.size(); ++i) {
        auto* row = new QWidget(status);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 13, 0, 13);
        rowLayout->setSpacing(18);

        auto* key = textLabel(keys.at(i), 12, QFont::Medium, theme::Dim, row);
        key->setFixedWidth(110);
        key->setWordWrap(false);
        rowLayout->addWidget(key, 0, Qt::AlignTop);

        auto* value = new QLabel(QStringLiteral("—"), row);
        value->setFont(theme::ui(13));
        value->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Muted.name()));
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_diagValues.append(value);
        rowLayout->addWidget(value, 1);

        statusLayout->addWidget(row);
        if (i + 1 < keys.size())
            statusLayout->addWidget(divider(status));
    }
    layout->addWidget(status);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    auto* refresh = button(tr("Обновить"), content, Button::Secondary, theme::Icon::Refresh, true);
    connect(refresh, &QPushButton::clicked, this, &Panel::refreshDiagnostics);
    auto* folder = button(tr("Открыть папку"), content, Button::Secondary, theme::Icon::Folder, true);
    connect(folder, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(Config::gameRoot()));
    });
    auto* copy = button(tr("Скопировать отчёт"), content, Button::Primary, theme::Icon::Copy, true);
    connect(copy, &QPushButton::clicked, this, [this] {
        const QStringList keys{ tr("Лаунчер"), tr("Экземпляр"), tr("Java"), tr("Моды"), tr("Память"),
                                tr("Диск") };
        QStringList report;
        report << QStringLiteral("BerryTrip %1").arg(Config::version());
        for (int i = 0; i < keys.size() && i < m_diagValues.size(); ++i)
            report << QStringLiteral("%1: %2").arg(keys.at(i), m_diagValues.at(i)->text());
        QApplication::clipboard()->setText(report.join(QLatin1Char('\n')));
        if (m_diagStatus)
            setStatusLabel(m_diagStatus, tr("Отчёт скопирован — его можно отправить в чат."), theme::Ok);
    });
    buttons->addWidget(refresh);
    buttons->addWidget(folder);
    buttons->addStretch(1);
    buttons->addWidget(copy);
    layout->addLayout(buttons);

    m_diagStatus = new QLabel(content);
    m_diagStatus->setWordWrap(true);
    setStatusLabel(m_diagStatus, tr("Отчёт собирается из текущих значений."), theme::Dim);
    layout->addWidget(m_diagStatus);
    layout->addStretch(1);

    return page(content);
}

}  // namespace berry
