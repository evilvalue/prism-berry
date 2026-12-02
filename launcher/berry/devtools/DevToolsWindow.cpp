// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/devtools/DevToolsWindow.h"

#include "berry/BerryPanelUi.h"
#include "berry/BerryPublishPage.h"
#include "berry/BerryShortcuts.h"
#include "berry/BerryTheme.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#ifndef BERRY_DEVTOOLS_VERSION
#define BERRY_DEVTOOLS_VERSION "dev"
#endif

namespace berry {

namespace {

const QString& versionString()
{
    static const QString version = QStringLiteral(BERRY_DEVTOOLS_VERSION);
    return version;
}

/// Window state sits next to the rest of BerryTrip's per-user data, so the
/// editor opens where the author left it instead of at a default size.
QSettings& windowSettings()
{
    static QSettings settings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("BerryTrip"),
                              QStringLiteral("berry-devtools"));
    return settings;
}

}  // namespace

DevToolsWindow::DevToolsWindow(BerryPublishPage* page, QWidget* parent) : QMainWindow(parent), m_page(page)
{
    setWindowTitle(tr("BerryTrip %1 — редактор сборки").arg(versionString()));
    setWindowIcon(theme::appIcon());
    resize(1240, 840);
    setMinimumSize(1000, 660);

    auto* central = new QWidget(this);
    central->setStyleSheet(QStringLiteral("background: %1;").arg(theme::Window.name()));

    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(22, 16, 22, 16);
    layout->setSpacing(10);

    // The header names the build the module belongs to and the pack it edits:
    // the two versions a report has to include when something goes wrong.
    QString subtitle = tr("Версия %1").arg(versionString());
    if (m_page) {
        const QString pack = m_page->packVersion();
        if (!pack.isEmpty())
            subtitle += tr(" · сборка %1").arg(pack);
    }
    subtitle += tr(" · что уходит игрокам, клиентские моды, бекапы, консоль packwiz и заливка на сервер.");

    layout->addWidget(panelui::pageHeader(central, tr("Редактор сборки"), subtitle));
    layout->addWidget(page, 1);

    setCentralWidget(central);

    buildMenus();

    // Esc means the same as in the launcher: leave what is in front. In the
    // editor that is the search field first, then the window.
    auto* back = new QShortcut(shortcuts::key(QStringLiteral("escape")), this);
    connect(back, &QShortcut::activated, this, [this] {
        recordId(QStringLiteral("escape"));
        if (m_page && m_page->escape())
            return;
        close();
    });

    if (m_page)
        connect(m_page, &BerryPublishPage::busyChanged, this, &DevToolsWindow::setBusy);

    const QByteArray geometry = windowSettings().value(QStringLiteral("geometry")).toByteArray();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);
}

void DevToolsWindow::buildMenus()
{
    if (!m_page)
        return;

    // Every action keeps an id for the self-test and takes its key from
    // BerryShortcuts.h, so a menu item and a help row cannot disagree.
    auto* fileMenu = menuBar()->addMenu(tr("Файл"));

    auto* refresh = fileMenu->addAction(tr("Обновить список"));
    refresh->setObjectName(QStringLiteral("act.refresh"));
    refresh->setShortcut(shortcuts::key(QStringLiteral("refresh")));
    connect(refresh, &QAction::triggered, m_page, &BerryPublishPage::refreshAll);

    auto* find = fileMenu->addAction(tr("Поиск по файлам"));
    find->setObjectName(QStringLiteral("act.find"));
    find->setShortcut(shortcuts::key(QStringLiteral("find")));
    connect(find, &QAction::triggered, m_page, &BerryPublishPage::focusSearch);

    fileMenu->addSeparator();
    auto* openPack = fileMenu->addAction(tr("Открыть папку пака"));
    openPack->setObjectName(QStringLiteral("act.openPack"));
    connect(openPack, &QAction::triggered, this, [this] { openFolder(m_page->packRoot()); });
    auto* openInstance = fileMenu->addAction(tr("Открыть папку инстанса"));
    openInstance->setObjectName(QStringLiteral("act.openInstance"));
    connect(openInstance, &QAction::triggered, this, [this] { openFolder(m_page->instanceRoot()); });
    auto* openModule = fileMenu->addAction(tr("Открыть папку модуля"));
    openModule->setObjectName(QStringLiteral("act.openModule"));
    connect(openModule, &QAction::triggered, this, [this] { openFolder(m_page->moduleDir()); });

    fileMenu->addSeparator();
    auto* quit = fileMenu->addAction(tr("Выход"));
    quit->setObjectName(QStringLiteral("act.quit"));
    quit->setShortcut(shortcuts::key(QStringLiteral("quit")));
    connect(quit, &QAction::triggered, this, [this] {
        recordId(QStringLiteral("quit"));
        close();
    });

    auto* buildMenu = menuBar()->addMenu(tr("Сборка"));

    m_publishAction = buildMenu->addAction(tr("Опубликовать всё"));
    m_publishAction->setObjectName(QStringLiteral("act.publish"));
    m_publishAction->setShortcut(shortcuts::key(QStringLiteral("publish")));
    m_publishAction->setToolTip(tr("Пак, архивы новой установки и сервер одной командой"));
    connect(m_publishAction, &QAction::triggered, m_page, &BerryPublishPage::publishAll);

    m_clientAction = buildMenu->addAction(tr("Опубликовать клиент"));
    m_clientAction->setObjectName(QStringLiteral("act.publishClient"));
    m_clientAction->setToolTip(tr("Только пак и архивы: сервер остаётся как есть"));
    connect(m_clientAction, &QAction::triggered, m_page, &BerryPublishPage::publishClient);

    m_serverAction = buildMenu->addAction(tr("Опубликовать сервер"));
    m_serverAction->setObjectName(QStringLiteral("act.publishServer"));
    m_serverAction->setToolTip(tr("Только jar-ы пака по SFTP: пак и игроки не меняются"));
    connect(m_serverAction, &QAction::triggered, m_page, &BerryPublishPage::publishServer);

    buildMenu->addSeparator();
    m_stopAction = buildMenu->addAction(tr("Остановить"));
    m_stopAction->setObjectName(QStringLiteral("act.stop"));
    m_stopAction->setShortcut(shortcuts::key(QStringLiteral("stop")));
    m_stopAction->setToolTip(tr("Прервать публикацию или заливку, не закрывая редактор"));
    // Stays enabled while idle: the combination is in the help, so it must
    // always reach the handler; the handler itself does nothing when idle.
    connect(m_stopAction, &QAction::triggered, m_page, &BerryPublishPage::stopRunning);

    buildMenu->addSeparator();
    auto* backups = buildMenu->addAction(tr("Бекапы"));
    backups->setObjectName(QStringLiteral("act.backups"));
    backups->setShortcut(shortcuts::key(QStringLiteral("backups")));
    connect(backups, &QAction::triggered, m_page, &BerryPublishPage::showBackups);

    auto* snapshots = buildMenu->addAction(tr("Снапшоты сборки"));
    snapshots->setObjectName(QStringLiteral("act.snapshots"));
    snapshots->setToolTip(tr("Снимки того, что получили игроки и сервер: сделать, скопировать, отправить снова"));
    connect(snapshots, &QAction::triggered, m_page, &BerryPublishPage::showSnapshots);

    auto* addToBuild = buildMenu->addAction(tr("Добавить в сборку…"));
    addToBuild->setObjectName(QStringLiteral("act.add"));
    addToBuild->setToolTip(tr("Скачать мод, ресурспак или шейдеры в выбранную сборку — живой пак или снапшот"));
    connect(addToBuild, &QAction::triggered, m_page, &BerryPublishPage::addToBuild);

    auto* console = buildMenu->addAction(tr("Консоль packwiz"));
    console->setObjectName(QStringLiteral("act.console"));
    console->setShortcut(shortcuts::key(QStringLiteral("console")));
    connect(console, &QAction::triggered, m_page, &BerryPublishPage::showConsole);

    auto* viewMenu = menuBar()->addMenu(tr("Вид"));
    const QStringList titles = m_page->tabTitles();
    for (int index = 0; index < titles.size(); ++index) {
        auto* action = viewMenu->addAction(tr("%1. %2").arg(index + 1).arg(titles.at(index)));
        action->setObjectName(QStringLiteral("act.tab%1").arg(index + 1));
        action->setShortcut(shortcuts::key(QStringLiteral("tab%1").arg(index + 1)));
        connect(action, &QAction::triggered, this, [this, index] { m_page->showTab(index); });
    }

    auto* helpMenu = menuBar()->addMenu(tr("Справка"));
    auto* keys = helpMenu->addAction(tr("Горячие клавиши"));
    keys->setObjectName(QStringLiteral("act.help"));
    keys->setShortcut(shortcuts::key(QStringLiteral("help")));
    connect(keys, &QAction::triggered, this, &DevToolsWindow::showShortcutHelp);

    auto* readme = helpMenu->addAction(tr("Открыть README модуля"));
    readme->setObjectName(QStringLiteral("act.readme"));
    connect(readme, &QAction::triggered, this, [this] {
        const QString dir = m_page->moduleDir();
        const QString file = QDir(dir).filePath(QStringLiteral("README.md"));
        openFolder(QFileInfo::exists(file) ? file : dir);
    });

    auto* about = helpMenu->addAction(tr("О программе"));
    about->setObjectName(QStringLiteral("act.about"));
    connect(about, &QAction::triggered, this, &DevToolsWindow::showAbout);

    // Ctrl+Tab is QTabWidget's own: the two window-level shortcuts above do
    // not replace it, they only make every tab reachable by number.
}

void DevToolsWindow::setBusy(bool busy)
{
    for (QAction* action : { m_publishAction, m_serverAction, m_clientAction }) {
        if (action)
            action->setEnabled(!busy);
    }
    if (m_stopAction)
        m_stopAction->setEnabled(busy);
}

void DevToolsWindow::recordId(const QString& id)
{
    if (m_selfTestMode)
        m_selfTestLog.append(id);
}

void DevToolsWindow::setSelfTest(bool on)
{
    m_selfTestMode = on;
    m_selfTestLog.clear();
}

void DevToolsWindow::openFolder(const QString& path)
{
    if (path.isEmpty())
        return;
    if (m_selfTestMode) {
        recordId(QStringLiteral("open:") + QDir::fromNativeSeparators(path));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

QDialog* DevToolsWindow::shortcutDialog()
{
    auto* dialog = new QDialog(this);
    dialog->setWindowTitle(tr("Горячие клавиши"));
    dialog->setMinimumWidth(600);

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);

    auto* intro = new QLabel(tr("Сочетания те же, что в лаунчере: Esc закрывает, F5 обновляет, Ctrl+K останавливает. "
                                "Работают в любом месте окна; Space — только в списке файлов. "
                                "Ctrl+Tab переключает вкладки штатно."),
                             dialog);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(intro);

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(26);
    grid->setVerticalSpacing(6);
    int row = 0;
    for (const auto& [keys, what] : shortcuts::table()) {
        auto* key = new QLabel(keys, dialog);
        QFont font = key->font();
        font.setBold(true);
        key->setFont(font);
        key->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Accent.name()));
        auto* label = new QLabel(what, dialog);
        label->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Text.name()));
        grid->addWidget(key, row, 0);
        grid->addWidget(label, row, 1);
        ++row;
    }
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
    layout->addStretch(1);

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto* close = new QPushButton(tr("Закрыть"), dialog);
    close->setObjectName(QStringLiteral("primary"));
    connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    theme::apply(dialog);
    return dialog;
}

QStringList DevToolsWindow::shortcutHelpRows()
{
    QDialog* dialog = shortcutDialog();
    // The intro is the first label; after it the grid holds key/label pairs in
    // the same order as shortcuts::table(), which is what the self-test compares.
    const QList<QLabel*> labels = dialog->findChildren<QLabel*>();
    QStringList rows;
    for (int index = 1; index + 1 < labels.size(); index += 2)
        rows << labels.at(index)->text() + QStringLiteral("|") + labels.at(index + 1)->text();
    delete dialog;
    return rows;
}

void DevToolsWindow::showShortcutHelp()
{
    recordId(QStringLiteral("help"));
    if (m_selfTestMode)
        return;
    QDialog* dialog = shortcutDialog();
    dialog->exec();
    dialog->deleteLater();
}

void DevToolsWindow::captureShortcuts(const QString& path)
{
    QDialog* dialog = shortcutDialog();
    dialog->show();
    QApplication::processEvents();
    dialog->grab().save(path);
    delete dialog;
}

QString DevToolsWindow::aboutText() const
{
    const auto native = [](const QString& path) {
        return path.isEmpty() ? QStringLiteral("—") : QDir::toNativeSeparators(path);
    };
    const QString packVersion = m_page ? m_page->packVersion() : QString();
    return tr("<b>BerryTrip %1 — редактор сборки</b><br>"
              "Модуль разработчика: публикация пака, клиентские моды, бекапы, консоль packwiz, SFTP.<br><br>"
              "Сборка пака: %2<br>Модуль: %3<br>Пак: %4<br>Инстанс: %5<br>Qt %6")
        .arg(versionString(), packVersion.isEmpty() ? QStringLiteral("—") : packVersion,
             native(m_page ? m_page->moduleDir() : QString()),
             native(m_page ? m_page->packRoot() : QString()),
             native(m_page ? m_page->instanceRoot() : QString()), QStringLiteral(QT_VERSION_STR));
}

void DevToolsWindow::showAbout()
{
    recordId(QStringLiteral("about"));
    if (m_selfTestMode)
        return;
    QMessageBox::about(this, tr("О программе"), aboutText());
}

void DevToolsWindow::closeEvent(QCloseEvent* event)
{
    if (m_selfTestMode) {
        // The run triggers every menu item, quit included; closing here would
        // end the program before the last checks are written.
        recordId(QStringLiteral("close"));
        event->ignore();
        return;
    }
    windowSettings().setValue(QStringLiteral("geometry"), saveGeometry());
    QMainWindow::closeEvent(event);
}

}  // namespace berry
