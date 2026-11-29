// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QDialog>
#include <QStringList>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;

namespace berry {

/// Developer-only command console.
///
/// Prism ships a console for the running instance; this one is ours and works
/// in the build folder instead: a log plus a command line where packwiz can
/// download mods, refresh the index or update every mod, with the real output
/// streaming in. It is opened from the developer card only, which is gated on
/// the owner's Telegram account.
class DevConsole : public QDialog {
    Q_OBJECT

   public:
    DevConsole(const QString& developeDir, const QString& packRoot, QWidget* parent = nullptr);
    ~DevConsole() override;

   protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

   private:
    void buildUi();
    void run(const QString& command);
    void stop();
    void append(const QString& text);
    void refreshState();
    QString resolveCommand(const QString& command) const;

    QString m_developeDir;
    QString m_workDir;
    QString m_packwiz;
    QStringList m_history;
    int m_historyIndex = 0;

    QProcess* m_process = nullptr;
    QPlainTextEdit* m_log = nullptr;
    QLineEdit* m_input = nullptr;
    QPushButton* m_runButton = nullptr;
    QPushButton* m_stopButton = nullptr;
    QLabel* m_state = nullptr;
};

}  // namespace berry
