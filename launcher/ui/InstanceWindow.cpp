// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "InstanceWindow.h"
#include "Application.h"

#include <QCloseEvent>
#include <QDir>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "ui/widgets/PageContainer.h"

#include "DesktopServices.h"
#include "InstancePageProvider.h"
#include "berry/BerryTheme.h"
#include "icons/IconList.h"
#include "minecraft/PackProfile.h"

namespace {

/// The instance window is the one Prism window BerryTrip restyles, so it gets the
/// launcher's own colours instead of Fusion's grey buttons. Pages keep their
/// own layouts; this only paints the frame, the page list and the controls.
QString editorStyleSheet()
{
    return QStringLiteral(R"(
QWidget#berryEditorRoot, QWidget#pageContainer { background: #0B0E14; }
QFrame#berryEditorHeader { background: #0B0E14; border: none; border-bottom: 1px solid #1E2633; }
QLabel#berryEditorKicker { color: #6C788A; background: transparent; letter-spacing: 1px; }
QLabel#berryEditorTitle { color: #EEF2F9; background: transparent; }
QLabel#berryEditorSub { color: #9BA7B9; background: transparent; }
QLabel#berryEditorHint {
  color: #9BA7B9; background: #0E1219;
  padding: 9px 22px; border-bottom: 1px solid #1E2633;
}
QLabel#pageHeader { color: #EEF2F9; background: transparent; padding: 14px 18px 6px 20px; }
QListView#pageList {
  background: #0E1219; border: none; border-right: 1px solid #1E2633;
  outline: 0; padding: 12px 8px;
}
QListView#pageList::item {
  color: #9BA7B9; border-radius: 8px; padding: 9px 8px; margin: 2px 4px;
}
QListView#pageList::item:hover { background: #131923; color: #EEF2F9; }
QListView#pageList::item:selected {
  background: #2A1420; color: #FFD9E4; border-left: 2px solid #FF5C8A;
}
QPushButton {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px;
  color: #EEF2F9; padding: 6px 14px; min-height: 22px;
}
QPushButton:hover { background: #18202C; border-color: #3A4A5E; }
QPushButton:pressed { background: #0F151E; }
QPushButton:disabled { color: #4C5566; border-color: #1B2330; }
QPushButton#primary { background: #FF5C8A; border: 1px solid #FF5C8A; color: #1C0810; font-weight: 600; }
QPushButton#primary:hover { background: #FF84A9; border-color: #FF84A9; }
QPushButton#primary:disabled { background: #3A2430; border-color: #3A2430; color: #8A6B77; }
QPushButton#danger { color: #FF6F7F; border-color: #4A2630; }
QPushButton#danger:hover { background: #2A141B; border-color: #6A3440; }
QToolButton {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px;
  color: #EEF2F9; padding: 6px 14px; min-height: 22px;
}
QToolButton:hover { background: #18202C; border-color: #3A4A5E; }
QToolButton:disabled { color: #4C5566; border-color: #1B2330; }
QToolButton#primary { background: #FF5C8A; border: 1px solid #FF5C8A; color: #1C0810; font-weight: 600; }
QToolButton#primary:hover { background: #FF84A9; border-color: #FF84A9; }
QToolButton#primary:disabled { background: #3A2430; border-color: #3A2430; color: #8A6B77; }
QToolButton::menu-indicator { image: none; width: 0; }
QCheckBox, QRadioButton { color: #EEF2F9; background: transparent; }
QTreeWidget, QTreeView, QListWidget, QTableWidget, QTableView, QPlainTextEdit, QTextEdit,
QLineEdit, QComboBox, QSpinBox {
  background: #0D121A; border: 1px solid #1E2633; border-radius: 8px; color: #EEF2F9;
  selection-background-color: #FF5C8A; selection-color: #1C0810;
}
QTreeWidget::item:selected, QTreeView::item:selected, QListWidget::item:selected {
  background: #2A1420; color: #FFD9E4;
}
QHeaderView::section {
  background: #0E1219; color: #9BA7B9; border: none; border-bottom: 1px solid #1E2633; padding: 6px;
}
QTabWidget::pane { border: 1px solid #1E2633; border-radius: 10px; background: #0B0E14; }
QTabBar::tab { background: transparent; color: #9BA7B9; border: none; padding: 8px 14px; }
QTabBar::tab:selected { color: #EEF2F9; border-bottom: 2px solid #FF5C8A; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #2A3442; border-radius: 4px; min-height: 36px; }
QScrollBar::handle:vertical:hover { background: #3A4757; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: #2A3442; border-radius: 4px; min-width: 36px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QGroupBox {
  border: 1px solid #1E2633; border-radius: 10px; margin-top: 12px;
  padding-top: 8px; color: #EEF2F9;
}
QGroupBox::title { subcontrol-origin: margin; left: 12px; }
QToolTip {
  background: #131923; color: #EEF2F9; border: 1px solid #2C3747;
  border-radius: 6px; padding: 6px 8px;
}

/* Lists and tables: rows light up with the berry accent, never with the
   default blue of the platform style. */
QAbstractItemView { outline: 0; }
QTableView, QTreeView, QListView { background: #0D121A; alternate-background-color: #101720; border: 1px solid #1E2633; }
QTableView::item, QTreeView::item, QListView::item { padding: 4px 6px; }
QTableView::item:hover, QTreeView::item:hover, QListView::item:hover { background: #18202C; }
QTableView::item:selected, QTreeView::item:selected {
  background: #2A1420; color: #FFD9E4;
}
QHeaderView { background: #0E1219; border: none; }
QHeaderView::section:hover { color: #EEF2F9; }
QTableCornerButton::section { background: #0E1219; border: none; }
QProgressBar {
  background: #0D121A; border: 1px solid #1E2633; border-radius: 6px;
  color: #EEF2F9; text-align: center; min-height: 16px;
}
QProgressBar::chunk { background: #FF5C8A; border-radius: 5px; }
QSplitter::handle { background: #1E2633; }
QSplitter::handle:hover { background: #FF5C8A; }
QDialogButtonBox QPushButton { min-width: 92px; }
QMenu { background: #131923; border: 1px solid #2C3747; border-radius: 8px; padding: 6px; }
QMenu::item { padding: 7px 22px 7px 16px; border-radius: 6px; }
QMenu::item:selected { background: #FF5C8A; color: #1C0810; }
QMenu::separator { height: 1px; background: #1E2633; margin: 6px 10px; }
QTextBrowser, QTextEdit, QPlainTextEdit {
  background: #0D121A; border: 1px solid #1E2633; border-radius: 8px; color: #EEF2F9;
  selection-background-color: #FF5C8A; selection-color: #1C0810;
}
)");
}

}  // namespace

InstanceWindow::InstanceWindow(MinecraftInstance* instance, QWidget* parent) : QMainWindow(parent), m_instance(instance)
{
    setAttribute(Qt::WA_DeleteOnClose);

    // Same identity as the launcher: BerryTrip icon, name in the title bar.
    setWindowIcon(berry::theme::appIcon());
    setWindowTitle(tr("Редактор сборки — %1").arg(m_instance->name()));
    setMinimumSize(1000, 640);

    // Add page container. It opens on Version like Prism's "Edit Instance".
    // Publishing is not part of the launcher: the whole build editor, with
    // its own publishing, backups and console, is the developer module.
    {
        auto provider = std::make_shared<InstancePageProvider>(m_instance);
        m_container = new PageContainer(provider.get(), "version", this);
        m_container->setParentContainer(this);
    }

    auto* root = new QWidget(this);
    root->setObjectName(QStringLiteral("berryEditorRoot"));
    auto* rootLayout = new QVBoxLayout(root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // BerryTrip header: logo, instance name and the one action a pack author
    // needs from any page.
    {
        auto* header = new QFrame(root);
        header->setObjectName(QStringLiteral("berryEditorHeader"));
        auto* headerRow = new QHBoxLayout(header);
        headerRow->setContentsMargins(22, 14, 22, 14);
        headerRow->setSpacing(14);

        auto* logo = new QLabel(header);
        logo->setPixmap(berry::theme::appIcon().pixmap(40, 40));
        logo->setFixedSize(40, 40);
        headerRow->addWidget(logo);

        auto* titles = new QVBoxLayout;
        titles->setSpacing(1);

        auto* kicker = new QLabel(tr("BERRYTRIP · РЕДАКТОР СБОРКИ"), header);
        kicker->setObjectName(QStringLiteral("berryEditorKicker"));
        kicker->setFont(berry::theme::ui(10, QFont::DemiBold));
        titles->addWidget(kicker);

        auto* title = new QLabel(m_instance->name(), header);
        title->setObjectName(QStringLiteral("berryEditorTitle"));
        title->setFont(berry::theme::ui(20, QFont::DemiBold));
        title->setMinimumWidth(0);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        titles->addWidget(title);

        QString version;
        if (auto* profile = m_instance->getPackProfile())
            version = profile->getComponentVersion(QStringLiteral("net.minecraft"));
        QStringList facts;
        facts << (version.isEmpty() ? tr("Папка сборки") : tr("Minecraft %1").arg(version));
        // The mod list is built lazily by its page, so count the folder: the
        // header showed "модов: 0" on a pack with 188 mods.
        const QDir game(m_instance->gameRoot());
        const int mods = game.entryList({ QStringLiteral("*.jar"), QStringLiteral("*.zip"),
                                          QStringLiteral("*.litemod") },
                                        QDir::Files, QDir::Name)
                             .size();
        if (mods > 0)
            facts << tr("модов: %1").arg(mods);
        auto* subtitle = new QLabel(facts.join(QStringLiteral(" · ")), header);
        subtitle->setObjectName(QStringLiteral("berryEditorSub"));
        subtitle->setFont(berry::theme::ui(11));
        subtitle->setToolTip(QDir::toNativeSeparators(m_instance->gameRoot()));
        subtitle->setMinimumWidth(0);
        subtitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        titles->addWidget(subtitle);

        headerRow->addLayout(titles, 1);

        rootLayout->addWidget(header);
    }

    // One line of guidance for the window itself.
    {
        auto* hint = new QLabel(tr("Слева — разделы сборки: версия, моды, конфиги, ресурспаки, миры "
                                   "и настройки. Изменения сохраняются кнопкой «Закрыть»."),
                                root);
        hint->setObjectName(QStringLiteral("berryEditorHint"));
        hint->setWordWrap(true);
        rootLayout->addWidget(hint);
    }

    rootLayout->addWidget(m_container, 1);
    setCentralWidget(root);
    setContentsMargins(0, 0, 0, 0);

    // Bottom bar: the pages own their content, these are the shell actions.
    {
        auto* horizontalLayout = new QHBoxLayout();
        horizontalLayout->setObjectName(QStringLiteral("horizontalLayout"));
        horizontalLayout->setContentsMargins(18, 10, 18, 16);
        horizontalLayout->setSpacing(8);

        auto* btnHelp = new QPushButton(tr("Справка"), this);
        btnHelp->setIcon(berry::theme::icon(berry::theme::Icon::Info, berry::theme::Muted));
        btnHelp->setToolTip(tr("Открыть статью справки для текущей страницы"));
        horizontalLayout->addWidget(btnHelp);
        connect(btnHelp, &QPushButton::clicked, m_container, &PageContainer::help);

        auto* btnFolder = new QPushButton(tr("Папка сборки"), this);
        btnFolder->setIcon(berry::theme::icon(berry::theme::Icon::Folder, berry::theme::Muted));
        btnFolder->setToolTip(tr("Открыть папку minecraft этого инстанса"));
        connect(btnFolder, &QPushButton::clicked, this,
                [this] { DesktopServices::openUrl(QUrl::fromLocalFile(m_instance->gameRoot())); });
        horizontalLayout->addWidget(btnFolder);

        auto spacer = new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum);
        horizontalLayout->addSpacerItem(spacer);

        m_launchButton = new QToolButton(this);
        m_launchButton->setObjectName(QStringLiteral("primary"));
        m_launchButton->setText(tr("Запустить"));
        m_launchButton->setIcon(berry::theme::icon(berry::theme::Icon::Play, berry::theme::OnAccent));
        m_launchButton->setToolTip(tr("Запустить сборку"));
        m_launchButton->setPopupMode(QToolButton::MenuButtonPopup);
        m_launchButton->setMinimumWidth(132);
        m_launchButton->setMinimumHeight(34);
        horizontalLayout->addWidget(m_launchButton);
        connect(m_launchButton, &QPushButton::clicked, this, [this] { APPLICATION->launch(m_instance); });

        m_restartButton = new QPushButton(tr("Перезапустить"), this);
        m_restartButton->setIcon(berry::theme::icon(berry::theme::Icon::Refresh, berry::theme::Text));
        m_restartButton->setToolTip(tr("Перезапустить запущенную сборку"));
        m_restartButton->setMinimumHeight(34);
        horizontalLayout->addWidget(m_restartButton);
        connect(m_restartButton, &QPushButton::clicked, this, &InstanceWindow::restartInstance);

        m_restartButton->hide();

        m_killButton = new QPushButton(tr("Завершить"), this);
        m_killButton->setObjectName(QStringLiteral("danger"));
        m_killButton->setIcon(berry::theme::icon(berry::theme::Icon::Close, berry::theme::Err));
        m_killButton->setToolTip(tr("Завершить запущенную игру"));
        m_killButton->setShortcut(QKeySequence(tr("Ctrl+K")));
        m_killButton->setMinimumHeight(34);
        horizontalLayout->addWidget(m_killButton);
        connect(m_killButton, &QPushButton::clicked, this, [this] { APPLICATION->kill(m_instance); });

        updateButtons();

        m_closeButton = new QPushButton(tr("Закрыть"), this);
        m_closeButton->setMinimumHeight(34);
        horizontalLayout->addWidget(m_closeButton);
        connect(m_closeButton, &QPushButton::clicked, this, &QMainWindow::close);

        m_container->addButtons(horizontalLayout);

        connect(m_instance, &BaseInstance::profilerChanged, this, &InstanceWindow::updateButtons);
        connect(APPLICATION, &Application::globalSettingsApplied, this, &InstanceWindow::updateButtons);
    }

    // restore window state
    {
        auto base64State = APPLICATION->settings()->get("ConsoleWindowState").toString().toUtf8();
        restoreState(QByteArray::fromBase64(base64State));
        auto base64Geometry = APPLICATION->settings()->get("ConsoleWindowGeometry").toString().toUtf8();
        restoreGeometry(QByteArray::fromBase64(base64Geometry));
    }

    // A window saved by an older Prism build can be too small for the table
    // pages; the editor is readable at 1120x760. Never grow past the screen,
    // or the bottom bar ends up under the taskbar on a 1366x768 laptop.
    if (width() < 1120 || height() < 700) {
        const QRect available = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 800);
        resize(qMin(1180, available.width() - 40), qMin(780, available.height() - 40));
    }

    berry::theme::apply(this);
    setStyleSheet(styleSheet() + editorStyleSheet());

    // set up instance and launch process recognition
    {
        auto launchTask = m_instance->getLaunchTask();
        instanceLaunchTaskChanged(launchTask);
        connect(m_instance, &BaseInstance::launchTaskChanged, this, &InstanceWindow::instanceLaunchTaskChanged);
        connect(m_instance, &BaseInstance::runningStatusChanged, this, &InstanceWindow::runningStateChanged);
    }

    // set up instance destruction detection
    {
        connect(m_instance, &BaseInstance::statusChanged, this, &InstanceWindow::on_instanceStatusChanged);
    }

    // add ourself as the modpack page's instance window
    {
        static_cast<ManagedPackPage*>(m_container->getPage("managed_pack"))->setInstanceWindow(this);
    }

    show();
}

void InstanceWindow::on_instanceStatusChanged(BaseInstance::Status, BaseInstance::Status newStatus)
{
    if (newStatus == BaseInstance::Status::Gone) {
        m_doNotSave = true;
        close();
    }
}

void InstanceWindow::updateButtons()
{
    const bool running = m_instance->isRunning();

    m_launchButton->setVisible(!running);
    m_restartButton->setVisible(running);

    m_launchButton->setEnabled(m_instance->canLaunch());
    m_restartButton->setEnabled(running && !m_restartQueued);
    m_killButton->setEnabled(running);

    QMenu* launchMenu = m_launchButton->menu();
    if (launchMenu)
        launchMenu->clear();
    else
        launchMenu = new QMenu(this);
    m_instance->populateLaunchMenu(launchMenu);
    m_launchButton->setMenu(launchMenu);
}

void InstanceWindow::instanceLaunchTaskChanged(LaunchTask* proc)
{
    m_proc = proc;
}

void InstanceWindow::runningStateChanged(bool running)
{
    updateButtons();
    m_container->refreshContainer();
    if (running) {
        selectPage("log");
    } else if (m_restartQueued) {
        m_restartQueued = false;
        // Wait until the current launch controller has handled the stopped instance before launching again.
        QTimer::singleShot(0, this, [this] {
            APPLICATION->launch(m_instance);
            updateButtons();
        });
    }
}

void InstanceWindow::restartInstance()
{
    if (!m_instance->isRunning()) {
        return;
    }

    m_restartQueued = APPLICATION->kill(m_instance);
    updateButtons();
}

void InstanceWindow::closeEvent(QCloseEvent* event)
{
    bool proceed = true;
    if (!m_doNotSave) {
        proceed &= m_container->prepareToClose();
    }

    if (!proceed) {
        return;
    }

    APPLICATION->settings()->set("ConsoleWindowState", QString::fromUtf8(saveState().toBase64()));
    APPLICATION->settings()->set("ConsoleWindowGeometry", QString::fromUtf8(saveGeometry().toBase64()));
    emit isClosing();
    event->accept();
}

bool InstanceWindow::saveAll()
{
    return m_container->saveAll();
}

QString InstanceWindow::instanceId()
{
    return m_instance->id();
}

bool InstanceWindow::selectPage(QString pageId)
{
    return m_container->selectPage(pageId);
}

void InstanceWindow::refreshContainer()
{
    m_container->refreshContainer();
}

BasePage* InstanceWindow::selectedPage() const
{
    return m_container->selectedPage();
}

bool InstanceWindow::requestClose()
{
    if (m_container->prepareToClose()) {
        close();
        return true;
    }
    return false;
}
