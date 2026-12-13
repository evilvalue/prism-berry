// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QRect>
#include <QVector>
#include <QWidget>

class QGridLayout;
class QHBoxLayout;

#include "berry/BerryServers.h"
#include "berry/BerryWorn.h"

class QButtonGroup;
class QComboBox;
class QCheckBox;
class QFrame;
class QGraphicsOpacityEffect;
class QLabel;
class QLineEdit;
class QListWidget;
class QMainWindow;
class QPaintEvent;
class QProgressBar;
class QPropertyAnimation;
class QResizeEvent;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimer;
class MinecraftInstance;

namespace berry {

class PackSync;
class ServerPing;
class Updater;
class Skin3D;
class TelegramAuth;

/// BerryTrip's four screens. The skin library is a drawer over Home.
class Panel : public QWidget {
    Q_OBJECT

   public:
    explicit Panel(QWidget* parent = nullptr);

    /// Shows a short message in the panel instead of opening a Prism dialog.
    void notice(const QString& text);

    /// Development helper: renders every page to <dir>/page-N.png. Only used
    /// when BERRY_UI_SHOT is set, so the UI can be reviewed without a display.
    void capturePages(const QString& dir);

    /// Starts the build editor of the developer module (berry-devtools-qt.exe).
    /// This is the launcher's entire involvement with the editor.
    bool launchDevTools();

   protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

   private:
    QWidget* buildHome();
    QWidget* buildSkinDrawer();
    void layoutSkinDrawer();
    void toggleSkinDrawer(bool open);
    void fadeInPage(QWidget* page);
    QWidget* buildSettings();
    QWidget* buildDiagnostics();
    QWidget* buildAbout();
    QWidget* page(QWidget* content);

    void refreshAuth();
    /// Ник, за которым закреплён вход (пустой, пока входа нет).
    QString currentNick() const;
    /// Тянет с сервера надетые вещи и обновляет карточку под моделью.
    void refreshWorn();
    void rebuildWorn();
    /// Накладывает надетую броню на 3D-модель, если у вещи обычная текстура.
    void applyWornArmor();
    /// One-off note under the nick (server message, copied link, validation).
    /// It wins over the state text until the attempt finishes.
    void authNote(const QString& text, const QColor& color);
    void refreshLaunch();
    void removeLegacyAutomodpack();
    QString devToolsDir() const;
    void refreshDiagnostics();
    void startSync();
    /// The one button next to Play: cancel a running pass, retry a failed one.
    void onSyncClicked();
    /// Development check (BERRY_SELFTEST): drives the real slots and writes
    /// down what actually happened, instead of a report written by hand.
    void runSelfTest();
    /// Development check (BERRY_DEVTOOLS_OPEN): opens the build card and clicks
    /// it, or sends Ctrl+E, then writes what the panel shows to
    /// BERRY_DEVTOOLS_REPORT and quits.
    void reviewDevTools(const QString& how);
    void goToPage(int index);
    void startPing();
    void onPlay();
    /// The real start, after the pack check that onPlay() kicked off.
    void launchGame();
    void onJoin();
    void onAuthClicked();
    void onMemoryChanged(int gigabytes);
    void onJavaEdited();
    void applyTweaks(const QString& note);
    void checkUpdates();
    void installUpdate();
    bool signedIn() const;
    void showToast(const QString& text);
    void repositionToast();

    void refreshSkins();
    void pickSkin();
    void pickCape();
    void applySelectedSkin();
    void refreshSkinPreview(const QString& path);
    QString modelValue() const;

    MinecraftInstance* m_instance = nullptr;
    PackSync* m_sync = nullptr;
    TelegramAuth* m_auth = nullptr;
    ServerPing* m_ping = nullptr;
    QVector<ServerPing*> m_serverPings;
    QVector<ServerEntry> m_servers;
    QTimer* m_pollTimer = nullptr;
    QTimer* m_pingTimer = nullptr;
    QStackedWidget* m_pages = nullptr;
    QButtonGroup* m_nav = nullptr;
    bool m_syncFinished = false;
    bool m_loading = false;
    bool m_shot = false;
    bool m_launching = false;
    /// "Играть" was pressed and waits for the pack pass to finish.
    bool m_playAfterSync = false;
    bool m_syncCancelled = false;
    bool m_selfTest = false;
    bool m_selfTestDone = false;
    int m_launchAttempts = 0;
    QString m_statusBase;
    QString m_authNote;
    int m_busyFrame = 0;
    qreal m_ambientPhase = 0.0;
    QTimer* m_ambient = nullptr;

    QLabel* m_chip = nullptr;
    QLabel* m_motd = nullptr;
    QLabel* m_players = nullptr;
    QLabel* m_pingLabel = nullptr;
    QLabel* m_homeAccount = nullptr;
    QLabel* m_homeAccountNote = nullptr;
    QProgressBar* m_progress = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_packUpdate = nullptr;
    QPushButton* m_play = nullptr;
    QPushButton* m_retry = nullptr;
    QComboBox* m_server = nullptr;
    QPushButton* m_join = nullptr;

    QWidget* m_drawer = nullptr;
    QWidget* m_drawerScrim = nullptr;
    QPropertyAnimation* m_drawerSlide = nullptr;
    QPropertyAnimation* m_drawerFade = nullptr;
    QGraphicsOpacityEffect* m_scrimEffect = nullptr;
    bool m_drawerOpen = false;
    QRect m_drawerRect;

    QLineEdit* m_nick = nullptr;
    QLabel* m_authStatus = nullptr;
    QPushButton* m_login = nullptr;
    QPushButton* m_openTelegram = nullptr;
    QPushButton* m_logout = nullptr;

    QSpinBox* m_memory = nullptr;
    QLineEdit* m_javaPath = nullptr;
    QLabel* m_toast = nullptr;
    QTimer* m_toastTimer = nullptr;
    QLabel* m_settingsStatus = nullptr;
    QPushButton* m_devPush = nullptr;
    QLabel* m_devStatus = nullptr;
    QPushButton* m_closeButton = nullptr;
    QCheckBox* m_closeToTray = nullptr;
    QCheckBox* m_packs = nullptr;
    QCheckBox* m_shaders = nullptr;
    QVector<QCheckBox*> m_modChecks;
    /// The mods card and its grid, so the switch list can be rebuilt when the
    /// pack ships a different berry-clients.json without restarting the app.
    QGridLayout* m_modGrid = nullptr;
    QWidget* m_modsCard = nullptr;
    QString m_modsSignature;
    void rebuildModSwitches();
    /// Fetch optional mods that are switched on (by the author's default or by
    /// the player) but have no jar on disk yet.
    void installMissingOptionalMods();
    bool m_optionalInstallRunning = false;

    Skin3D* m_skinPreview = nullptr;
    QWidget* m_wornBox = nullptr;
    QLabel* m_wornCaption = nullptr;
    QHBoxLayout* m_wornArmorRow = nullptr;
    QHBoxLayout* m_wornCurioRow = nullptr;
    WornData m_worn;
    QString m_wornNick;
    /// Подпись уже показанных вещей: если она та же, виджеты не пересобираются.
    QString m_wornSignature;
    QString m_wornError;
    bool m_wornBusy = false;
    bool m_wornLoaded = false;
    Skin3D* m_skinPagePreview = nullptr;
    QLabel* m_skinName = nullptr;
    QLabel* m_skinStatus = nullptr;
    QLabel* m_capeName = nullptr;
    QListWidget* m_skinList = nullptr;
    QListWidget* m_capeList = nullptr;
    QPushButton* m_modelAuto = nullptr;
    QPushButton* m_modelClassic = nullptr;
    QPushButton* m_modelSlim = nullptr;
    QString m_pickedSkin;

    QLabel* m_navAccountName = nullptr;
    QLabel* m_navAccountState = nullptr;

    QVector<QLabel*> m_diagValues;
    QLabel* m_diagStatus = nullptr;
    QLabel* m_aboutStatus = nullptr;

    Updater* m_updater = nullptr;
    QFrame* m_updateBanner = nullptr;
    QLabel* m_updateText = nullptr;
    QPushButton* m_updateButton = nullptr;
    QProgressBar* m_updateProgress = nullptr;
    QPushButton* m_aboutUpdate = nullptr;
    QCheckBox* m_autoUpdate = nullptr;
    bool autoUpdateWanted() const;
    QString m_updateVersion;
    QString m_updatePageUrl;
    bool m_updateReady = false;
    bool m_updateCanAuto = false;
    /// The player asked to install while the game was running. Installing
    /// would quit the launcher and could end the game with it, so the update
    /// is applied the moment the game exits instead of being refused.
    bool m_installPending = false;
    QTimer* m_updateTimer = nullptr;
    qint64 m_lastUpdateCheck = 0;
};

/// Hides Prism's instance manager and puts the BerryTrip UI in its place.
void installSoloUi(QMainWindow* window);

}  // namespace berry
