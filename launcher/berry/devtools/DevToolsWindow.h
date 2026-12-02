// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QMainWindow>

class QAction;
class QCloseEvent;

namespace berry {

class BerryPublishPage;

/// Window of the developer module's editor.
///
/// The page itself is the launcher's publishing page - restored from the fork's
/// history - hosted here as the program's only screen. The chrome around it uses
/// the launcher's widget kit (panelui), so the module looks like the launcher
/// instead of a second, foreign program.
///
/// Everything on the page is also reachable from the menu bar with the same
/// combinations the launcher uses (F5, Esc, Ctrl+K, Ctrl+Enter), and the help
/// menu prints that list from berry::shortcuts so it cannot describe a key the
/// program does not actually bind.
class DevToolsWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit DevToolsWindow(BerryPublishPage* page, QWidget* parent = nullptr);

    /// Review hook: renders the keyboard help to `path` instead of opening it,
    /// so the module's --shot run proves the help matches the bindings.
    void captureShortcuts(const QString& path);

    /// Self-test: folder opening, the help dialog and «О программе» are
    /// recorded by id instead of carried out, and the window ignores close
    /// requests until the run is done.
    void setSelfTest(bool on);
    QStringList selfTestLog() const { return m_selfTestLog; }
    /// The rows the help dialog really renders: "клавиши|действие".
    QStringList shortcutHelpRows();
    QString aboutText() const;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    QDialog* shortcutDialog();
    void showShortcutHelp();
    void showAbout();
    void openFolder(const QString& path);
    /// A script is running: the actions that would start another one are
    /// disabled, «Остановить» becomes available.
    void setBusy(bool busy);

    void recordId(const QString& id);

    BerryPublishPage* m_page = nullptr;
    bool m_selfTestMode = false;
    QStringList m_selfTestLog;
    QAction* m_publishAction = nullptr;
    QAction* m_serverAction = nullptr;
    QAction* m_clientAction = nullptr;
    QAction* m_stopAction = nullptr;
};

}  // namespace berry
