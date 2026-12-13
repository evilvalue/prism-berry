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
#include <QDateTime>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QDockWidget>
#include <QEnterEvent>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHash>
#include <QGuiApplication>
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
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPair>
#include <QPixmap>
#include <QProgressBar>
#include <QProcess>
#include <QProgressDialog>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadialGradient>
#include <QResizeEvent>
#include <QKeyEvent>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStorageInfo>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWizard>
#include <QtConcurrent>

#include <cmath>
#include <functional>

#include "Application.h"
#include "InstanceList.h"
#include "LaunchMode.h"
#include "berry/BerryAuth.h"
#include "berry/BerryDevTools.h"
#include "berry/BerryShortcuts.h"
#include "berry/BerryConfig.h"
#include "berry/BerryInstance.h"
#include "berry/BerryPackSync.h"
#include "berry/BerryPing.h"
#include "berry/BerryServers.h"
#include "berry/BerrySkin.h"
#include "berry/BerrySkin3D.h"
#include "berry/BerryTheme.h"
#include "berry/BerryTweaks.h"
#include "berry/BerryUpdater.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "settings/SettingsObject.h"
#include "translations/TranslationsModel.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#include <QAbstractButton>
#include <QAbstractNativeEventFilter>
#endif

namespace berry {

namespace {


// ------------------------------------------------------------------- filters
class OverlayFilter : public QObject {
   public:
    OverlayFilter(QWidget* overlay, QObject* parent) : QObject(parent), m_overlay(overlay) {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Resize) {
            if (auto* widget = qobject_cast<QWidget*>(watched))
                m_overlay->setGeometry(widget->rect());
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    QWidget* m_overlay;
};

class PopupFilter : public QObject {
   public:
    PopupFilter(Panel* panel, QObject* parent) : QObject(parent), m_panel(panel) {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show) {
            auto* widget = qobject_cast<QWidget*>(watched);
            if (!widget)
                return QObject::eventFilter(watched, event);
            // Only Prism's own windows belong to the panel. Swallowing every
            // message box of the process hid the confirmations of the instance
            // editor and of the mod download dialog as well, so their buttons
            // looked dead: those dialogs live in a different window and must
            // keep their boxes.
            QWidget* host = m_panel ? m_panel->window() : nullptr;
            QWidget* owner = widget->parentWidget();
            const bool ours = !host || !owner || owner == host || host->isAncestorOf(owner);
            if (!ours)
                return QObject::eventFilter(watched, event);
            // Never swallow the Show event itself: hiding a QMessageBox from
            // inside its own Show event left the modal exec() waiting on a
            // window that never appeared, and Qt does not expect a filtered
            // Show. Close it once Qt has finished showing it instead.
            if (auto* box = qobject_cast<QMessageBox*>(widget)) {
                m_panel->notice(box->text().isEmpty() ? box->windowTitle() : box->text());
                QTimer::singleShot(0, box, &QMessageBox::accept);
                return QObject::eventFilter(watched, event);
            }
            if (qobject_cast<QProgressDialog*>(widget) || qobject_cast<QWizard*>(widget)) {
                QTimer::singleShot(0, widget, [widget] {
                    if (auto* dialog = qobject_cast<QDialog*>(widget))
                        dialog->reject();
                });
                return QObject::eventFilter(watched, event);
            }
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    Panel* m_panel;
};

#ifdef Q_OS_WIN
/// Our own frame: the native caption is removed with WM_NCCALCSIZE while the
/// thick frame stays, so Windows keeps its shadow, rounded corners, resize
/// borders and Aero Snap. The strip is reported as a caption, but its buttons
/// still receive clicks, and a maximised window never covers the taskbar.
class FramelessFrameFilter : public QAbstractNativeEventFilter {
   public:
    explicit FramelessFrameFilter(QWidget* window) : m_window(window) {}

    ~FramelessFrameFilter() override
    {
        if (qApp)
            qApp->removeNativeEventFilter(this);
    }

    static void ensureFrame(HWND hwnd)
    {
        const LONG_PTR style = ::GetWindowLongPtr(hwnd, GWL_STYLE);
        const LONG_PTR wanted = style | WS_THICKFRAME | WS_SYSMENU | WS_MAXIMIZEBOX | WS_MINIMIZEBOX;
        if (wanted != style) {
            ::SetWindowLongPtr(hwnd, GWL_STYLE, wanted);
            ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        applyDwm(hwnd);
    }

    /// Rounded corners on Windows 11 (square when maximised) and a hairline
    /// border in the panel colour, so the window edge matches the theme.
    static void applyDwm(HWND hwnd)
    {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        static SetAttribute setAttribute = [] {
            HMODULE lib = ::LoadLibraryW(L"dwmapi.dll");
            return lib ? reinterpret_cast<SetAttribute>(::GetProcAddress(lib, "DwmSetWindowAttribute")) : nullptr;
        }();
        if (!setAttribute)
            return;
        const DWORD corners = ::IsZoomed(hwnd) ? 1 : 2;  // DWMWCP_DONOTROUND / DWMWCP_ROUND
        setAttribute(hwnd, 33, &corners, sizeof(corners));
        const COLORREF border = COLORREF(0x24 | (0x2E << 8) | (0x3C << 16));  // #242E3C, no GDI
        setAttribute(hwnd, 34, &border, sizeof(border));
    }

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override
    {
        if (eventType != QByteArrayLiteral("windows_generic_MSG"))
            return false;
        auto* msg = static_cast<MSG*>(message);
        if (!msg || msg->hwnd != reinterpret_cast<HWND>(m_window->winId()))
            return false;

        switch (msg->message) {
            case WM_NCCALCSIZE:
                if (msg->wParam == TRUE) {
                    *result = 0;
                    return true;
                }
                break;
            case WM_GETMINMAXINFO: {
                auto* bounds = reinterpret_cast<MINMAXINFO*>(msg->lParam);
                if (!bounds)
                    break;
                const HMONITOR monitor = ::MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO info{};
                info.cbSize = sizeof(info);
                if (::GetMonitorInfoW(monitor, &info)) {
                    bounds->ptMaxPosition.x = info.rcWork.left - info.rcMonitor.left;
                    bounds->ptMaxPosition.y = info.rcWork.top - info.rcMonitor.top;
                    bounds->ptMaxSize.x = info.rcWork.right - info.rcWork.left;
                    bounds->ptMaxSize.y = info.rcWork.bottom - info.rcWork.top;
                }
                const qreal ratio = m_window->devicePixelRatioF();
                bounds->ptMinTrackSize.x = qRound(m_window->minimumWidth() * ratio);
                bounds->ptMinTrackSize.y = qRound(m_window->minimumHeight() * ratio);
                *result = 0;
                return true;
            }
            case WM_NCHITTEST: {
                if (::IsZoomed(msg->hwnd) || ::IsIconic(msg->hwnd))
                    return false;
                const POINT point{ GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam) };
                RECT rect{};
                if (!::GetWindowRect(msg->hwnd, &rect))
                    return false;

                const int border = qMax(5, qRound(6 * m_window->devicePixelRatioF()));
                const bool left = point.x < rect.left + border;
                const bool right = point.x >= rect.right - border;
                const bool top = point.y < rect.top + border;
                const bool bottom = point.y >= rect.bottom - border;

                if (left && top)
                    *result = HTTOPLEFT;
                else if (right && top)
                    *result = HTTOPRIGHT;
                else if (left && bottom)
                    *result = HTBOTTOMLEFT;
                else if (right && bottom)
                    *result = HTBOTTOMRIGHT;
                else if (left)
                    *result = HTLEFT;
                else if (right)
                    *result = HTRIGHT;
                else if (top)
                    *result = HTTOP;
                else if (bottom)
                    *result = HTBOTTOM;
                else if (isCaption(point))
                    *result = HTCAPTION;
                else
                    return false;
                return true;
            }
            case WM_SIZE: {
                const bool zoomed = ::IsZoomed(msg->hwnd) != FALSE;
                if (zoomed != m_zoomed) {
                    m_zoomed = zoomed;
                    applyDwm(msg->hwnd);
                }
                break;
            }
            case WM_ACTIVATE:
                applyDwm(msg->hwnd);
                break;
            default:
                break;
        }
        return false;
    }

   private:
    bool isCaption(const POINT& point) const
    {
        auto* strip = m_window->findChild<QWidget*>(QStringLiteral("berryTitleBar"));
        if (!strip || !strip->isVisible())
            return false;
        const QPoint local = strip->mapFromGlobal(QPoint(point.x, point.y));
        if (!strip->rect().contains(local))
            return false;
        QWidget* hit = strip->childAt(local);
        for (QWidget* widget = hit; widget && widget != strip; widget = widget->parentWidget()) {
            if (qobject_cast<QAbstractButton*>(widget))
                return false;
        }
        return true;
    }

    QWidget* m_window;
    bool m_zoomed = false;
};
#endif

/// Keeps Prism's own chrome (menu bar, toolbars, docks, status bar) hidden when
/// MainWindow or a theme tries to reshow it. Widgets are hidden, never deleted:
/// MainWindow still holds pointers to them.
class PrismChromeFilter : public QObject {
   public:
    PrismChromeFilter(QWidget* window, QObject* parent) : QObject(parent), m_window(window) {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show) {
            auto* widget = qobject_cast<QWidget*>(watched);
            if (widget && widget != m_window && widget->isWindow() == false &&
                (qobject_cast<QToolBar*>(widget) || qobject_cast<QDockWidget*>(widget) ||
                 qobject_cast<QStatusBar*>(widget) || qobject_cast<QMenuBar*>(widget))) {
                widget->hide();
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    QWidget* m_window;
};

/// Whether closing the window should leave the launcher running in the tray.
/// Off by default: a player who never asked for a background process expects
/// the cross to end the launcher (and, with it, Minecraft).
bool closeToTrayWanted()
{
    auto* list = APPLICATION ? APPLICATION->instances() : nullptr;
    auto* instance = list ? list->getInstanceById(Config::instanceId()) : nullptr;
    if (!instance || !instance->settings())
        return false;
    return instance->settings()->get(QStringLiteral("BerryCloseToTray")).toBool();
}

/// With the setting on, the close button hides the launcher instead of quitting
/// it, so a running download is not cut off. The tray icon brings it back.
class TrayFilter : public QObject {
   public:
    TrayFilter(QWidget* window, QSystemTrayIcon* tray, std::function<void()> onHide)
        : QObject(window), m_window(window), m_tray(tray), m_onHide(std::move(onHide))
    {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == m_window && event->type() == QEvent::Close) {
            if (!closeToTrayWanted()) {
                // A real quit, not a hide: the launcher and the game it started
                // both end here.
                event->accept();
                qApp->quit();
                return true;
            }
            event->ignore();
            if (m_onHide)
                m_onHide();
            m_window->hide();
            if (!m_hinted) {
                m_hinted = true;
                m_tray->showMessage(QObject::tr("BerryTrip свёрнут в трей"),
                                    QObject::tr("Лаунчер продолжает работать. Клик по значку вернёт окно."),
                                    QSystemTrayIcon::Information, 4000);
            }
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    QWidget* m_window;
    QSystemTrayIcon* m_tray;
    std::function<void()> m_onHide;
    bool m_hinted = false;
};

}  // namespace

Panel::Panel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("berryRoot"));
    setAutoFillBackground(true);
    setAttribute(Qt::WA_StyledBackground, true);
    QPalette opaque = palette();
    opaque.setColor(QPalette::Window, theme::Window);
    setPalette(opaque);
    theme::apply(this);

    m_shot = qEnvironmentVariableIsSet("BERRY_UI_SHOT");
    m_selfTest = qEnvironmentVariableIsSet("BERRY_SELFTEST");

    // Floating notice: Prism errors arrive as message boxes, and hiding those
    // while the user is on another page used to hide the error completely.
    m_toast = new QLabel(this);
    m_toast->setWordWrap(true);
    m_toast->setFont(theme::ui(13));
    m_toast->setStyleSheet(QStringLiteral("color:#EEF2F9; background:#1A212C; border:1px solid #33404F; "
                                          "border-left:3px solid #FF5C8A; border-radius:10px; padding:12px 16px;"));
    m_toast->hide();
    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    m_toastTimer->setInterval(7000);
    connect(m_toastTimer, &QTimer::timeout, m_toast, &QLabel::hide);

    m_auth = new TelegramAuth(this);
    m_updater = new Updater(this);

    // The instance owns the server list; only its names reach the interface.
    m_servers = Servers::entries();
    for (int i = 0; i < m_servers.size(); ++i) {
        auto* ping = new ServerPing(this);
        connect(ping, &ServerPing::finished, this, [this, i](const ServerPing::Status& status) {
            if (!m_server || i < 0 || i >= m_server->count() || i >= m_servers.size())
                return;
            const QString name = m_servers.at(i).name;
            m_server->setItemText(i, status.ok
                                         ? tr("%1 · %2 в игре").arg(name, QString::number(qMax(0, status.online)))
                                         : name);
        });
        m_serverPings.append(ping);
    }

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // -------------------------------------------------------------- title bar
    auto* top = new QFrame(this);
    top->setObjectName(QStringLiteral("berryTitleBar"));
    top->setFixedHeight(48);
    top->setStyleSheet(QStringLiteral("background:#0B0E14; border:none;"));
    auto* topRow = new QHBoxLayout(top);
    topRow->setContentsMargins(18, 0, 10, 0);
    topRow->setSpacing(10);

    auto* mark = new QLabel(top);
    mark->setPixmap(QPixmap(QStringLiteral(":/berry/app-icon.png"))
                        .scaled(22, 22, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    mark->setFixedSize(22, 22);
    topRow->addWidget(mark, 0, Qt::AlignVCenter);

    auto* wordmark = new QLabel(QStringLiteral("BerryTrip"), top);
    wordmark->setFont(theme::ui(14, QFont::DemiBold));
    wordmark->setStyleSheet(QStringLiteral("color:#EEF2F9;"));
    topRow->addWidget(wordmark, 0, Qt::AlignVCenter);

    auto* version = new QLabel(QStringLiteral("v%1").arg(Config::version()), top);
    version->setFont(theme::ui(11, QFont::Medium));
    version->setStyleSheet(QStringLiteral("color:#6C788A; background:#141A24; border-radius:7px; padding:2px 8px;"));
    topRow->addWidget(version, 0, Qt::AlignVCenter);

    // Quiet mark that the pack itself was updated during this launch: an icon
    // instead of one more sentence on the home screen.
    m_packUpdate = new QLabel(top);
    m_packUpdate->setPixmap(theme::icon(theme::Icon::Download, theme::Accent).pixmap(14, 14));
    m_packUpdate->setFixedSize(16, 16);
    m_packUpdate->setAlignment(Qt::AlignCenter);
    m_packUpdate->setToolTip(tr("Сборка обновлена"));
    m_packUpdate->hide();
    topRow->addWidget(m_packUpdate, 0, Qt::AlignVCenter);
    topRow->addStretch(1);

    auto* minimize = button(QString(), top, Button::IconOnly, theme::Icon::Minimize, true);
    minimize->setFixedSize(38, 30);
    minimize->setToolTip(tr("Свернуть"));
    connect(minimize, &QPushButton::clicked, this, [this] { window()->showMinimized(); });

    auto* maximize = button(QString(), top, Button::IconOnly, theme::Icon::Maximize, true);
    maximize->setFixedSize(38, 30);
    maximize->setToolTip(tr("Развернуть на весь экран"));
    connect(maximize, &QPushButton::clicked, this, [this] {
        auto* w = window();
        if (w->isMaximized()) w->showNormal(); else w->showMaximized();
    });

    auto* close = button(QString(), top, Button::GhostDanger, theme::Icon::Close, true);
    close->setFixedSize(38, 30);
    close->setToolTip(closeToTrayWanted() ? tr("Свернуть в трей") : tr("Закрыть лаунчер"));
    m_closeButton = close;
    connect(close, &QPushButton::clicked, this, [this] {
        if (closeToTrayWanted() && QSystemTrayIcon::isSystemTrayAvailable())
            window()->hide();
        else
            qApp->quit();
    });

    topRow->addWidget(minimize);
    topRow->addWidget(maximize);
    topRow->addWidget(close);
    root->addWidget(top);

    // ---------------------------------------------------------------- sidebar
    auto* body = new QWidget(this);
    auto* bodyRow = new QHBoxLayout(body);
    bodyRow->setContentsMargins(0, 0, 0, 0);
    bodyRow->setSpacing(0);

    auto* sidebar = new QFrame(body);
    sidebar->setFixedWidth(232);
    sidebar->setStyleSheet(QStringLiteral("background:#0E1219; border:none; border-top:1px solid #1A2230;"));
    auto* sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(14, 18, 14, 16);
    sideLayout->setSpacing(4);

    auto* navHead = new QLabel(tr("МЕНЮ"), sidebar);
    navHead->setFont(theme::ui(11, QFont::DemiBold));
    navHead->setStyleSheet(QStringLiteral("color:#5C6879; letter-spacing:1px;"));
    sideLayout->addWidget(navHead);
    sideLayout->addSpacing(6);

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("berryPages"));

    struct NavEntry {
        QString label;
        theme::Icon icon;
    };
    const QVector<NavEntry> navEntries{
        { tr("Главная"), theme::Icon::Home },
        { tr("Настройки"), theme::Icon::Sliders },
        { tr("Диагностика"), theme::Icon::Pulse },
        { tr("О лаунчере"), theme::Icon::Info },
    };

    m_nav = new QButtonGroup(this);
    m_nav->setExclusive(true);
    for (int i = 0; i < navEntries.size(); ++i) {
        auto* item = new NavButton(navEntries.at(i).label, navEntries.at(i).icon, sidebar);
        item->setChecked(i == 0);
        m_nav->addButton(item, i);
        sideLayout->addWidget(item);
    }

    sideLayout->addStretch(1);

    auto* accountCard = new QFrame(sidebar);
    accountCard->setStyleSheet(QStringLiteral("background:#131923; border:1px solid #1E2633; border-radius:10px;"));
    auto* accountLayout = new QHBoxLayout(accountCard);
    accountLayout->setContentsMargins(10, 9, 10, 9);
    accountLayout->setSpacing(10);

    auto* avatar = new QLabel(QStringLiteral("B"), accountCard);
    avatar->setAlignment(Qt::AlignCenter);
    avatar->setFixedSize(30, 30);
    avatar->setFont(theme::ui(13, QFont::DemiBold));
    avatar->setStyleSheet(QStringLiteral("color:#FFC2D3; background:rgba(255,92,138,60); border-radius:9px;"));

    auto* accountText = new QVBoxLayout;
    accountText->setSpacing(1);
    m_navAccountName = new QLabel(tr("Гость"), accountCard);
    m_navAccountName->setFont(theme::ui(12, QFont::DemiBold));
    m_navAccountName->setStyleSheet(QStringLiteral("color:#EEF2F9;"));
    m_navAccountState = new QLabel(tr("вход не выполнен"), accountCard);
    m_navAccountState->setFont(theme::ui(11));
    m_navAccountState->setStyleSheet(QStringLiteral("color:#6C788A;"));
    accountText->addWidget(m_navAccountName);
    accountText->addWidget(m_navAccountState);

    accountLayout->addWidget(avatar);
    accountLayout->addLayout(accountText, 1);
    accountCard->setCursor(Qt::PointingHandCursor);

    auto* accountOpen = new QPushButton(accountCard);
    accountOpen->setFixedSize(30, 30);
    accountOpen->setCursor(Qt::PointingHandCursor);
    accountOpen->setFlat(true);
    accountOpen->setIcon(theme::icon(theme::Icon::Chevron, theme::Dim));
    accountOpen->setIconSize(QSize(14, 14));
    accountOpen->setStyleSheet(QStringLiteral("background:transparent; border:none;"));
    connect(accountOpen, &QPushButton::clicked, this, [this] { goToPage(0); });
    accountLayout->addWidget(accountOpen, 0, Qt::AlignVCenter);

    sideLayout->addWidget(accountCard);

    // ---------------------------------------------------------------- content
    auto* content = new QWidget(body);
    content->setStyleSheet(QStringLiteral("background:#0B0E14;"));
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);

    m_pages->addWidget(buildHome());
    m_pages->addWidget(buildSettings());
    m_pages->addWidget(buildDiagnostics());
    m_pages->addWidget(buildAbout());
    m_pages->setCurrentIndex(0);

    connect(m_nav, &QButtonGroup::idClicked, this, &Panel::goToPage);

    contentLayout->addWidget(m_pages, 1);

    bodyRow->addWidget(sidebar, 0);
    bodyRow->addWidget(content, 1);
    root->addWidget(body, 1);

    // The skin library is a layer over the window, not a page of its own.
    buildSkinDrawer();

    m_ambient = new QTimer(this);
    m_ambient->setInterval(40);
    connect(m_ambient, &QTimer::timeout, this, [this] {
        if (!isVisible() || isMinimized())
            return;
        m_ambientPhase += 0.045;
        if (m_ambientPhase > 6.283185307179586)
            m_ambientPhase -= 6.283185307179586;
        update();
    });
    m_ambient->start();

    // Esc is shared with the developer module: both windows read the same
    // combination from berry::shortcuts instead of hard-coding it.
    auto* escape = new QShortcut(shortcuts::back(), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, [this] {
        if (m_drawerOpen)
            toggleSkinDrawer(false);
    });

    // The settings card has a keyboard path as well, on the same handler the
    // button calls. Without the module the card does not exist, so the key is
    // not registered either and nothing swallows Ctrl+E.
    if (!devToolsDir().isEmpty()) {
        auto* devToolsKey = new QShortcut(shortcuts::devTools(), this);
        devToolsKey->setContext(Qt::WidgetWithChildrenShortcut);
        connect(devToolsKey, &QShortcut::activated, this, &Panel::launchDevTools);
    }

    // Review hook: drive the card the way a developer does (see reviewDevTools).
    // It only runs when asked, so a normal launch has no timer and no report.
    if (qEnvironmentVariableIsSet("BERRY_DEVTOOLS_OPEN"))
        QTimer::singleShot(1500, this, [this] { reviewDevTools(qEnvironmentVariable("BERRY_DEVTOOLS_OPEN")); });

    // ------------------------------------------------------------------ state
    // BERRY_UI_SHOT only turns off animations; the pages it renders must show
    // the real state, otherwise a review screenshot hides exactly the defects
    // it is meant to catch.
    QString error;
    m_instance = InstanceSetup::ensure(&error);
    if (!m_instance) {
        m_status->setText(error.isEmpty() ? tr("Не удалось подготовить сборку") : error);
        m_play->setEnabled(false);
        // Even without a provisioned instance the pack itself can be synced.
        if (qEnvironmentVariableIsSet("BERRY_GAME_ROOT"))
            startSync();
        return;
    }

    // Old installations kept the loader version they were created with, and
    // the server refuses a client on another NeoForge build. Pin ours.
    InstanceSetup::ensureComponents();

    // BerryTrip launches Minecraft itself: Prism's console and its error
    // window must never appear behind the game.
    m_instance->settings()->set(QStringLiteral("ShowConsole"), false);
    m_instance->settings()->set(QStringLiteral("ShowConsoleOnError"), false);
    removeLegacyAutomodpack();

    // Quitting the launcher quits the game: no orphan java process is left
    // behind when the window is gone, whether it was the cross, the tray menu
    // or an update that ended the session.
    connect(qApp, &QApplication::aboutToQuit, this, [this] {
        if (m_instance && m_instance->isRunning())
            APPLICATION->kill(m_instance);
    });

    m_loading = true;
    m_memory->setValue(qBound(2, m_instance->settings()->get(QStringLiteral("MaxMemAlloc")).toInt() / 1024, 32));
    if (m_instance->settings()->get(QStringLiteral("OverrideJavaLocation")).toBool()) {
        // The field is narrow and a long path scrolls to its tail; the tooltip
        // keeps the full path readable.
        const QString javaText =
            QDir::toNativeSeparators(m_instance->settings()->get(QStringLiteral("JavaPath")).toString());
        m_javaPath->setText(javaText);
        m_javaPath->setToolTip(javaText);
    }
    m_nick->setText(m_auth->nick().isEmpty() ? QString() : m_auth->nick());

    // Always keep an offline account selected, so Minecraft never asks for a
    // Microsoft login. The saved Telegram nick is used when it is known.
    QString accountNick = m_auth->tokenNick();
    if (accountNick.isEmpty())
        accountNick = m_auth->nick();
    if (accountNick.isEmpty())
        accountNick = QStringLiteral("Player");
    TelegramAuth::useOfflineAccount(accountNick);
    rebuildModSwitches();
    m_packs->setChecked(Tweaks::packsEnabled());
    m_shaders->setChecked(Tweaks::shadersEnabled());
    m_loading = false;

    connect(m_instance, &BaseInstance::runningStatusChanged, this, [this] {
        if (!m_instance->isRunning())
            m_launching = false;
        refreshLaunch();
        if (m_instance->isRunning())
            return;

        // The game holds mod jars and configs open; the update could not
        // write them while it was running.
        if (!m_syncFinished)
            startSync();

        // A launcher update requested during the game is applied now: the
        // launcher is about to be restarted anyway, and the player already
        // chose to install it.
        if (m_installPending && m_updateReady) {
            m_installPending = false;
            installUpdate();
            return;
        }
        // В игре могли сменить броню: после выхода снимок с сервера нужен заново.
        m_wornLoaded = false;
        m_wornError.clear();
        refreshWorn();

        // Coming back from a session is the natural moment to look for a new
        // build, but not on every quick restart: keep it to one check a minute.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (autoUpdateWanted() && now - m_lastUpdateCheck > 60 * 1000)
            checkUpdates();
    });

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(2000);
    connect(m_pollTimer, &QTimer::timeout, m_auth, &TelegramAuth::poll);

    connect(m_auth, &TelegramAuth::message, this, [this](const QString& text, bool failure) {
        authNote(text, failure ? theme::Err : theme::Muted);
        refreshAuth();
    });
    connect(m_auth, &TelegramAuth::authenticated, this, [this](const QString& nick) {
        TelegramAuth::useOfflineAccount(nick);
        m_authNote.clear();
        refreshAuth();
    });


    Tweaks::applyAll();

    auto* dots = new QTimer(this);
    dots->setInterval(320);
    connect(dots, &QTimer::timeout, this, [this] {
        if (m_sync && m_sync->isRunning() && !m_statusBase.isEmpty()) {
            static const QStringList frames{ QStringLiteral(""), QStringLiteral("."), QStringLiteral(".."),
                                             QStringLiteral("...") };
            m_status->setText(m_statusBase + frames.at(m_busyFrame % frames.size()));
            ++m_busyFrame;
        }
    });
    dots->start();

    refreshAuth();
    refreshLaunch();
    refreshSkins();
    refreshDiagnostics();
    startSync();
    startPing();

    m_pingTimer = new QTimer(this);
    m_pingTimer->setInterval(3000);
    connect(m_pingTimer, &QTimer::timeout, this, &Panel::startPing);
    m_pingTimer->start();

    connect(m_updater, &Updater::checking, this, [this] {
        if (m_aboutStatus)
            m_aboutStatus->setText(tr("Проверяю обновления…"));
    });
    connect(m_updater, &Updater::upToDate, this, [this](const QString& version) {
        m_updateReady = false;
        m_updateCanAuto = false;
        m_installPending = false;
        m_updateVersion.clear();
        m_updatePageUrl.clear();
        if (m_updateBanner)
            m_updateBanner->hide();
        if (m_aboutUpdate)
            m_aboutUpdate->hide();
        if (m_aboutStatus) {
            m_aboutStatus->setText(tr("Установлена последняя версия: %1").arg(version));
            m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Ok.name()));
        }
    });
    connect(m_updater, &Updater::available, this,
            [this](const QString& version, const QString&, const QUrl& releasePage, const QUrl& installerUrl,
                   const QString&, qint64) {
                // A check that runs again after the installer was fetched
                // used to reset the banner to "Скачать" even though the file
                // was verified and waiting on disk. Keep that state.
                const bool alreadyReady = m_updateReady && m_updateVersion == version;
                m_updateVersion = version;
                m_updatePageUrl = releasePage.toString();
                m_updateCanAuto = !installerUrl.isEmpty() || alreadyReady;
                if (!alreadyReady)
                    m_updateReady = false;
                if (alreadyReady) {
                    if (m_updateBanner) {
                        m_updateBanner->show();
                        m_updateText->setText(tr("Обновление %1 загружено и проверено.").arg(version));
                        m_updateButton->setText(tr("Установить"));
                        m_updateButton->setEnabled(true);
                        m_updateProgress->hide();
                    }
                    if (m_aboutUpdate) {
                        m_aboutUpdate->setText(tr("Перезапустить и установить"));
                        m_aboutUpdate->setEnabled(true);
                        m_aboutUpdate->show();
                    }
                    return;
                }
                if (m_updateBanner) {
                    m_updateBanner->show();
                    m_updateText->setText(tr("Доступно обновление BerryTrip %1.").arg(version));
                    m_updateButton->setText(m_updateCanAuto ? tr("Скачать") : tr("Открыть релиз"));
                    m_updateButton->setEnabled(true);
                    m_updateProgress->hide();
                }
                if (m_aboutUpdate) {
                    m_aboutUpdate->setText(m_updateCanAuto ? tr("Скачать обновление") : tr("Открыть релиз"));
                    m_aboutUpdate->setEnabled(true);
                    m_aboutUpdate->show();
                }
                if (m_aboutStatus) {
                    m_aboutStatus->setText(m_updateCanAuto && autoUpdateWanted()
                                                   ? tr("Доступна версия %1 — скачиваю в фоне…").arg(version)
                                                   : tr("Доступна версия %1 — нажми «Скачать обновление».").arg(version));
                    m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::AccentHi.name()));
                }
                // Background update: fetch the installer as soon as it is known
                // to exist. Installing still needs one click, so nothing starts
                // behind the player's back.
                if (m_updateCanAuto && autoUpdateWanted() && m_updater && !m_updater->isDownloading() && !m_updateReady)
                    m_updater->download();
            });
    connect(m_updater, &Updater::checkFailed, this, [this](const QString& error) {
        // A failed check must not throw away an installer that is already
        // downloaded and verified.
        if (m_updateReady) {
            if (m_aboutStatus) {
                m_aboutStatus->setText(tr("Обновление %1 уже скачано — можно установить.").arg(m_updateVersion));
                m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Warn.name()));
            }
            return;
        }
        if (m_updateBanner)
            m_updateBanner->hide();
        if (m_aboutUpdate)
            m_aboutUpdate->hide();
        if (m_aboutStatus) {
            m_aboutStatus->setText(tr("Не удалось проверить обновление: %1").arg(error));
            m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Warn.name()));
        }
    });
    connect(m_updater, &Updater::downloading, this, [this](const QString& version) {
        if (m_updateBanner) {
            m_updateBanner->show();
            m_updateText->setText(tr("Скачиваю BerryTrip %1…").arg(version));
            m_updateButton->setText(tr("Скачивание…"));
            m_updateButton->setEnabled(false);
            m_updateProgress->setRange(0, 0);
            m_updateProgress->show();
        }
        if (m_aboutStatus)
            m_aboutStatus->setText(tr("Скачиваю обновление %1…").arg(version));
    });
    connect(m_updater, &Updater::downloadProgress, this, [this](qint64 received, qint64 total) {
        const int percent = total > 0 ? static_cast<int>((received * 100) / total) : 0;
        if (m_updateProgress && total > 0) {
            m_updateProgress->setRange(0, 100);
            m_updateProgress->setValue(percent);
        }
        if (m_updateText && total > 0)
            m_updateText->setText(tr("Скачиваю обновление: %1%").arg(percent));
        if (m_aboutStatus && total > 0)
            m_aboutStatus->setText(tr("Скачиваю обновление: %1%").arg(percent));
    });
    connect(m_updater, &Updater::readyToInstall, this, [this](const QString&) {
        m_updateReady = true;
        m_updateCanAuto = true;
        if (m_updateBanner) {
            m_updateBanner->show();
            m_updateText->setText(tr("Обновление %1 загружено и проверено.").arg(m_updateVersion));
            m_updateButton->setText(tr("Установить"));
            m_updateButton->setEnabled(true);
            m_updateProgress->hide();
        }
        if (m_aboutUpdate) {
            m_aboutUpdate->setText(tr("Перезапустить и установить"));
            m_aboutUpdate->setEnabled(true);
            m_aboutUpdate->show();
        }
        if (m_aboutStatus)
            m_aboutStatus->setText(tr("Обновление %1 скачано и проверено.").arg(m_updateVersion));
    });
    connect(m_updater, &Updater::failed, this, [this](const QString& error) {
        m_updateReady = false;
        if (m_updateBanner) {
            m_updateBanner->show();
            m_updateText->setText(error);
            m_updateButton->setText(m_updateCanAuto ? tr("Повторить") : tr("Открыть релиз"));
            m_updateButton->setEnabled(true);
            m_updateProgress->hide();
        }
        if (m_aboutStatus) {
            m_aboutStatus->setText(error);
            m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Err.name()));
        }
    });

    QTimer::singleShot(6000, this, [this] { checkUpdates(); });

    // Automatic check: a launcher left open for days still notices a release.
    m_updateTimer = new QTimer(this);
    m_updateTimer->setInterval(3 * 60 * 60 * 1000);
    connect(m_updateTimer, &QTimer::timeout, this, [this] {
        if (autoUpdateWanted())
            checkUpdates();
    });
    m_updateTimer->start();
}

QWidget* Panel::page(QWidget* content)
{
    content->setObjectName(QStringLiteral("berryPage"));
    content->setAttribute(Qt::WA_StyledBackground, true);
    content->setMaximumWidth(1180);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto* center = new QWidget;
    center->setObjectName(QStringLiteral("berryPage"));
    auto* centerBox = new QHBoxLayout(center);
    centerBox->setContentsMargins(0, 0, 0, 0);
    centerBox->setSpacing(0);
    // Stretch 0: the page takes all the space up to its maximum width, and the
    // spacers only soak up what is left on very wide screens.
    centerBox->addStretch(0);
    centerBox->addWidget(content, 1);
    centerBox->addStretch(0);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(center);
    return scroll;
}

void Panel::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), theme::Window);

    // A berry glow that slowly breathes: small motion keeps the flat dark
    // surface alive without pulling attention.
    const qreal breathe = 0.5 + 0.5 * std::sin(m_ambientPhase);
    QRadialGradient glow(QPointF(width() * 0.82, height() * 0.12), qMax<qreal>(300.0, width() * 0.45));
    QColor glowColor = theme::Accent;
    glowColor.setAlpha(int(20 + 14 * breathe));
    glow.setColorAt(0.0, glowColor);
    glowColor.setAlpha(0);
    glow.setColorAt(1.0, glowColor);
    painter.fillRect(rect(), glow);
}

void Panel::capturePages(const QString& dir)
{
    if (!m_pages)
        return;
    QDir().mkpath(dir);
    for (int i = 0; i < m_pages->count(); ++i) {
        goToPage(i);
        QCoreApplication::processEvents();
        QApplication::processEvents();
        grab().save(QStringLiteral("%1/page-%2.png").arg(dir).arg(i));
    }
    if (m_drawer) {
        goToPage(0);
        toggleSkinDrawer(true);
        QCoreApplication::processEvents();
        QApplication::processEvents();
        grab().save(QStringLiteral("%1/page-drawer.png").arg(dir));
        toggleSkinDrawer(false);
    }
}

bool Panel::signedIn() const
{
    return m_auth && m_auth->tokenState() == TelegramAuth::TokenState::Ok;
}

void Panel::goToPage(int index)
{
    if (!m_pages)
        return;
    const bool changed = m_pages->currentIndex() != index;
    m_pages->setCurrentIndex(index);
    if (m_nav && m_nav->button(index))
        m_nav->button(index)->setChecked(true);
    if (changed && !m_shot)
        fadeInPage(m_pages->currentWidget());
    if (m_drawerOpen && index != 0)
        toggleSkinDrawer(false);
    if (index == 0) {
        refreshAuth();
        if (m_nick && !signedIn())
            m_nick->setFocus();
    }
    if (index == 2)
        refreshDiagnostics();
}

void Panel::fadeInPage(QWidget* page)
{
    if (!page)
        return;
    auto* effect = new QGraphicsOpacityEffect(page);
    page->setGraphicsEffect(effect);
    auto* animation = new QPropertyAnimation(effect, "opacity", this);
    animation->setDuration(200);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation, &QPropertyAnimation::finished, page, [page] { page->setGraphicsEffect(nullptr); });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}
void Panel::authNote(const QString& text, const QColor& color)
{
    m_authNote = text;
    setStatusLabel(m_authStatus, text, color);
}

void Panel::refreshAuth()
{
    const auto state = m_auth->tokenState();
    const bool pending = m_auth->pending();

    // A finished attempt leaves no note behind: once the token is on disk the
    // state text below is the truth, and a stale "Запрашиваю ссылку…" must not
    // survive next to a working session.
    if (state == TelegramAuth::TokenState::Ok && !pending)
        m_authNote.clear();
    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();

    if (state == TelegramAuth::TokenState::Ok) {
        m_login->setText(tr("Войти заново"));
        m_logout->setVisible(true);
        if (m_navAccountName)
            m_navAccountName->setText(nick);
        if (m_navAccountState)
            m_navAccountState->setText(tr("вход выполнен"));
    } else {
        m_login->setText(tr("Войти"));
        m_logout->setVisible(pending);
        if (m_navAccountName)
            m_navAccountName->setText(tr("Гость"));
        if (m_navAccountState)
            m_navAccountState->setText(pending ? tr("ждём подтверждения") : tr("вход не выполнен"));
    }

    if (pending) {
        m_login->setText(tr("Открыть Telegram"));
        m_openTelegram->setVisible(true);
        if (!m_pollTimer->isActive())
            m_pollTimer->start();
    } else {
        m_openTelegram->setVisible(false);
        if (m_pollTimer && m_pollTimer->isActive())
            m_pollTimer->stop();
    }

    // The line under the nick describes the saved session; it must agree with
    // the button and the account card, so every state gets its own text.
    if (m_authNote.isEmpty()) {
        QString text = tr("Введи ник и подтверди вход в Telegram.");
        QColor tone = theme::Dim;
        if (state == TelegramAuth::TokenState::Ok) {
            text = tr("Вход выполнен — ник закреплён за аккаунтом.");
            tone = theme::Ok;
        } else if (state == TelegramAuth::TokenState::Expired) {
            text = tr("Сессия истекла — войди снова.");
            tone = theme::Warn;
        } else if (state == TelegramAuth::TokenState::OtherNick) {
            text = tr("Токен выдан другому нику.");
            tone = theme::Err;
        } else if (state == TelegramAuth::TokenState::Broken) {
            text = tr("Файл токена повреждён — войди снова.");
            tone = theme::Err;
        }
        if (pending) {
            text = tr("Ждём Start в Telegram…");
            tone = theme::Muted;
        }
        setStatusLabel(m_authStatus, text, tone);
    }

    refreshWorn();
    refreshLaunch();
}

QString Panel::currentNick() const
{
    if (!m_auth || m_auth->tokenState() != TelegramAuth::TokenState::Ok)
        return {};
    return m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();
}

void Panel::refreshWorn()
{
    const QString nick = currentNick();
    if (nick.isEmpty()) {
        m_worn = WornData();
        m_wornNick.clear();
        m_wornError.clear();
        m_wornBusy = false;
        m_wornLoaded = false;
        rebuildWorn();
        return;
    }

    if (nick != m_wornNick) {
        // Другой аккаунт: чужие вещи не показываем даже на миг.
        m_worn = WornData();
        m_wornNick = nick;
        m_wornError.clear();
        m_wornLoaded = false;
    }

    if (!m_wornLoaded && !m_wornBusy) {
        m_wornBusy = true;
        m_auth->fetchProfile(nick, [this, nick](int code, const QByteArray& body, const QString& error) {
            if (currentNick() != nick) {
                m_wornBusy = false;
                return;
            }

            const QJsonObject profile = code == 200 ? QJsonDocument::fromJson(body).object() : QJsonObject();
            if (profile.value(QStringLiteral("ok")).toBool()) {
                // Названия, иконки и текстуры брони лежат в джарках сборки: их
                // разбор идёт в фоне, чтобы окно не замирало.
                auto* watcher = new QFutureWatcher<WornData>(this);
                connect(watcher, &QFutureWatcher<WornData>::finished, this, [this, watcher, nick] {
                    watcher->deleteLater();
                    m_wornBusy = false;
                    if (currentNick() != nick)
                        return;
                    m_worn = watcher->result();
                    m_wornLoaded = true;
                    rebuildWorn();
                });
                watcher->setFuture(QtConcurrent::run([profile] { return buildWorn(profile); }));
                return;
            }

            m_wornBusy = false;
            if (code == 200)
                m_wornError = profile.value(QStringLiteral("error")).toString();
            else
                m_wornError = error.isEmpty() ? tr("Сервер не отдал вещи") : tr("Нет связи с сервером");
            rebuildWorn();
        });
    }
    rebuildWorn();
}

void Panel::applyWornArmor()
{
    const QImage* pieces = m_worn.armor;
    if (m_skinPreview) {
        m_skinPreview->setArmor(pieces[0], pieces[1], pieces[2], pieces[3]);
        m_skinPreview->setArmorModels(m_worn.armorModels);
        m_skinPreview->setArmorExtras(m_worn.extras);
    }
    if (m_skinPagePreview) {
        m_skinPagePreview->setArmor(pieces[0], pieces[1], pieces[2], pieces[3]);
        m_skinPagePreview->setArmorModels(m_worn.armorModels);
        m_skinPagePreview->setArmorExtras(m_worn.extras);
    }
}

void Panel::rebuildWorn()
{
    if (!m_wornArmorRow || !m_wornCurioRow || !m_wornCaption)
        return;

    // Одинаковые данные не повод заново строить плитки: обновления входа и
    // скина приходят часто, а пересборка виджетов даёт заметные рывки.
    QString signature = QStringLiteral("%1|%2|%3").arg(currentNick(), m_wornError).arg(int(m_wornLoaded));
    for (const WornPieceView& piece : m_worn.pieces)
        signature += QStringLiteral("|%1:%2:%3:%4").arg(piece.armor ? 1 : 0).arg(piece.slot, piece.id, piece.name);
    if (signature == m_wornSignature)
        return;
    m_wornSignature = signature;

    const auto clearRow = [](QHBoxLayout* row) {
        while (QLayoutItem* item = row->takeAt(0)) {
            if (QWidget* widget = item->widget())
                widget->deleteLater();
            delete item;
        }
    };
    clearRow(m_wornArmorRow);
    clearRow(m_wornCurioRow);

    const QStringList armorSlots{ QStringLiteral("head"), QStringLiteral("chest"), QStringLiteral("legs"),
                                  QStringLiteral("feet") };
    QHash<QString, WornPieceView> armor;
    QVector<WornPieceView> curios;
    for (const WornPieceView& piece : m_worn.pieces) {
        if (piece.armor && armorSlots.contains(piece.slot))
            armor.insert(piece.slot, piece);
        else
            curios.append(piece);
    }

    const auto makeTile = [this](const WornPieceView* piece, const QString& slot, bool isArmor) {
        auto* tile = new QLabel(m_wornBox);
        tile->setFixedSize(40, 40);
        tile->setAlignment(Qt::AlignCenter);
        tile->setStyleSheet(QStringLiteral("background:%1; border:1px solid %2; border-radius:8px;")
                                .arg(theme::Input.name(), theme::Line.name()));
        if (piece) {
            const QPixmap icon =
                piece->icon.isNull() ? QPixmap()
                                     : QPixmap::fromImage(piece->icon).scaled(32, 32, Qt::KeepAspectRatio,
                                                                              Qt::FastTransformation);
            if (!icon.isNull())
                tile->setPixmap(icon);
            else
                tile->setText(QStringLiteral("•"));
            tile->setToolTip(QStringLiteral("%1: %2").arg(wornSlotName(slot, isArmor), piece->name));
        } else {
            tile->setText(QStringLiteral("—"));
            tile->setToolTip(wornSlotName(slot, isArmor) + QStringLiteral(": пусто"));
            tile->setStyleSheet(QStringLiteral("background:%1; border:1px solid %2; border-radius:8px; color:%3;")
                                    .arg(theme::Input.name(), theme::Line.name(), theme::Dim.name()));
        }
        return tile;
    };

    for (const QString& slot : armorSlots) {
        const auto it = armor.constFind(slot);
        m_wornArmorRow->addWidget(makeTile(it == armor.constEnd() ? nullptr : &it.value(), slot, true));
    }
    m_wornArmorRow->addStretch(1);

    constexpr int MaxCurios = 6;
    for (int i = 0; i < curios.size() && i < MaxCurios; ++i)
        m_wornCurioRow->addWidget(makeTile(&curios.at(i), curios.at(i).slot, false));
    if (curios.size() > MaxCurios) {
        auto* more = new QLabel(m_wornBox);
        more->setAlignment(Qt::AlignCenter);
        more->setFixedSize(40, 40);
        more->setText(QStringLiteral("+%1").arg(curios.size() - MaxCurios));
        more->setStyleSheet(QStringLiteral("color:%1; background:%2; border:1px solid %3; border-radius:8px;")
                                .arg(theme::Muted.name(), theme::Input.name(), theme::Line.name()));
        more->setToolTip(tr("Ещё %1 curios").arg(curios.size() - MaxCurios));
        m_wornCurioRow->addWidget(more);
    }
    m_wornCurioRow->addStretch(1);

    QString caption = tr("Надето на сервере");
    QColor tone = theme::Muted;
    if (currentNick().isEmpty() && !m_wornLoaded) {
        caption = tr("Войди, чтобы увидеть броню с сервера");
    } else if (!m_wornError.isEmpty()) {
        caption = m_wornError;
        tone = theme::Warn;
    } else if (!m_wornLoaded) {
        caption = tr("Смотрю, что надето…");
    } else if (m_worn.pieces.isEmpty()) {
        caption = tr("Пока ничего не надето");
    }
    m_wornCaption->setText(caption);
    m_wornCaption->setStyleSheet(QStringLiteral("color:%1;").arg(tone.name()));
    applyWornArmor();
}

void Panel::onAuthClicked()
{
    if (m_auth->pending()) {
        if (m_auth->openPendingLink())
            authNote(tr("Открываю Telegram — нажми Start в боте."), theme::Muted);
        else
            authNote(tr("Не удалось открыть Telegram — скопируй ссылку кнопкой ниже."), theme::Warn);
        return;
    }

    const QString nick = m_nick->text().trimmed();
    if (nick.isEmpty()) {
        authNote(tr("Введи ник — 3–16 символов, латиница, цифры и _."), theme::Warn);
        return;
    }

    authNote(tr("Запрашиваю ссылку у сервера…"), theme::Muted);
    m_auth->start(nick);
}

void Panel::refreshLaunch()
{
    if (!m_instance) {
        if (m_play)
            m_play->setEnabled(false);
        if (m_join)
            m_join->setEnabled(false);
        return;
    }

    const bool running = m_instance->isRunning();
    const bool ready = m_syncFinished && signedIn();
    m_play->setText(running ? tr("Запущено") : (m_launching ? tr("Запускаю…") : tr("Играть")));
    m_play->setEnabled(!running && ready && !m_launching);
    if (m_join)
        m_join->setEnabled(!running && ready && !m_servers.isEmpty());

    if (!m_chip)
        return;
    if (running)
        setPill(m_chip, tr("Игра запущена"), ToneAccent);
    else if (ready)
        setPill(m_chip, tr("Готово к игре"), ToneOk);
    else if (m_syncCancelled)
        setPill(m_chip, tr("Обновление отменено"), ToneWarn);
    else if (!signedIn())
        setPill(m_chip, tr("Нужен вход"), ToneWarn);
    else
        setPill(m_chip, tr("Обновляю сборку"), ToneMuted);
}
void Panel::removeLegacyAutomodpack()
{
    const QString root = Config::gameRoot();
    if (root.isEmpty())
        return;

    const QDir game(root);
    const QDir mods(game.filePath(QStringLiteral("mods")));
    // automodpack: replaced by packwiz. pop_up_emotes 1.5.6: crashes on game
    // init with "Cannot get config value before config is loaded" and is not
    // part of the pack, so every leftover copy has to go.
    const QStringList jars = mods.entryList({ QStringLiteral("automodpack*.jar"), QStringLiteral("pop_up_emotes*.jar") },
                                            QDir::Files);
    const QString legacy = game.filePath(QStringLiteral("automodpack"));
    if (jars.isEmpty() && !QFileInfo::exists(legacy))
        return;

    const QString backup = game.filePath(QStringLiteral("berry-off/legacy-automodpack"));
    QDir().mkpath(backup);
    for (const QString& jar : jars) {
        const QString target = QDir(backup).filePath(jar);
        if (QFileInfo::exists(target))
            QFile::remove(target);
        QFile::rename(mods.filePath(jar), target);
    }
    if (QFileInfo::exists(legacy)) {
        const QString target = QDir(backup).filePath(QStringLiteral("automodpack"));
        if (QFileInfo::exists(target))
            QDir(target).removeRecursively();
        QDir().rename(legacy, target);
    }
    notice(tr("Убраны устаревшие моды, ломавшие запуск."));
}

QString Panel::devToolsDir() const
{
    // The module is installed separately from the launcher, so it is looked for
    // next to the launcher and its data. Nothing else in the launcher reads the
    // module's files: the editor is the module's own program.
    return berry::findDevToolsDir(APPLICATION->dataRoot(), QCoreApplication::applicationDirPath(),
                                  berry::devToolsOverrideDir());
}

namespace {

/// Review hook: the launcher -> module hand-off is checked from a script, so
/// every outcome is appended to BERRY_DEVTOOLS_REPORT when that is set.
void reportDevTools(const QString& line)
{
    const QString path = qEnvironmentVariable("BERRY_DEVTOOLS_REPORT");
    if (path.isEmpty())
        return;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        QTextStream(&file) << line << '\n';
}

}  // namespace

bool Panel::launchDevTools()
{
    // The whole build editor - file selection, publishing, backups, the packwiz
    // console and the SFTP panel - is the developer module's own program. The
    // launcher only starts it, so there is no publishing logic here to drift
    // away from the module.
    //
    // A failure goes to the card's own line and to the panel's message line and
    // toast: Ctrl+E works from any page, and a line under a card the developer
    // is not looking at is the same as silence.
    const auto refuse = [this](const QString& message) {
        if (m_devStatus)
            m_devStatus->setText(message);
        notice(message);
        reportDevTools(QStringLiteral("failed: ") + message);
        return false;
    };

    // A module found through ".." would otherwise be reported as
    // dist\..\..\berry-devtools; the card shows the folder that really exists.
    const QString found = devToolsDir();
    if (found.isEmpty())
        return refuse(tr("Модуль разработчика не установлен: нет push.ps1 рядом с лаунчером."));
    const QString canonical = QFileInfo(found).canonicalFilePath();
    const QString dir = canonical.isEmpty() ? found : canonical;

    // The editor is the module's own program and the launcher only starts it.
    // Its window is Prism's instance editor opened on the active snapshot, so
    // mods, resource packs and shaders from the catalog land in the snapshot;
    // the publishing page is compiled into that program, never into the
    // launcher. The module raises or replaces an already open window itself.
    const QString editor = QDir(dir).filePath(QStringLiteral("berry-devtools-qt.exe"));
    if (!QFileInfo(editor).isFile())
        return refuse(tr("В папке модуля нет berry-devtools-qt.exe: %1")
                          .arg(QDir::toNativeSeparators(dir)));

    QProcess process;
    process.setProgram(editor);
    process.setWorkingDirectory(dir);
    // The editor reports a refusal through the log instead of a message box
    // when the launcher started it: the card is where the developer looks.
    qputenv("BERRY_DEVTOOLS_FROM_LAUNCHER", "1");
    qint64 pid = 0;
    const bool detached = process.startDetached(&pid);
    qunsetenv("BERRY_DEVTOOLS_FROM_LAUNCHER");
    if (!detached)
        return refuse(tr("Не удалось запустить редактор сборки: %1")
                          .arg(QDir::toNativeSeparators(editor)));

    // "Открыт" has to mean a window, not a started process: the editor refuses
    // to open when there is no snapshot, and then only its own message box is
    // left. It writes its pid before Prism builds the window, so the card waits
    // for that pid and reports the reason when the program is already gone.
    if (m_devStatus)
        m_devStatus->setText(tr("Открываю редактор сборки…"));
    reportDevTools(QStringLiteral("started pid=%1 module=%2 editor=%3")
                       .arg(pid)
                       .arg(QDir::toNativeSeparators(dir), QDir::toNativeSeparators(editor)));

    const QString logPath = QDir(berry::devToolsDataRoot()).filePath(QStringLiteral("berry-devtools.log"));
    auto* clock = new QElapsedTimer;
    clock->start();
    auto* poll = new QTimer(this);
    poll->setInterval(100);
    connect(poll, &QTimer::timeout, this, [this, poll, clock, pid, logPath] {
        const auto finish = [this, poll, clock](const QString& text, bool opened) {
            poll->stop();
            poll->deleteLater();
            delete clock;
            if (m_devStatus)
                m_devStatus->setText(text);
            if (!opened)
                notice(text);
            reportDevTools((opened ? QStringLiteral("ready: ") : QStringLiteral("failed: ")) + text);
        };
        if (berry::runningEditorPid() > 0) {
            finish(m_instance && m_instance->isRunning()
                       ? tr("Редактор сборки открыт. Minecraft запущен: правки сборки лучше делать "
                            "после выхода из игры.")
                       : tr("Редактор сборки открыт: моды, ресурспаки и шейдеры ставятся прямо в снапшот."),
                   true);
            return;
        }
        if (!berry::isEditorRunning(pid)) {
            const QString reason = berry::lastEditorFailure();
            finish(reason.isEmpty()
                       ? tr("Редактор не открылся: смотри %1").arg(QDir::toNativeSeparators(logPath))
                       : tr("Редактор не открылся: %1").arg(reason),
                   false);
            return;
        }
        if (clock->elapsed() >= 12000)
            finish(tr("Редактор не открылся за 12 секунд: смотри %1").arg(QDir::toNativeSeparators(logPath)),
                   false);
    });
    poll->start();
    return true;
}

void Panel::reviewDevTools(const QString& how)
{
    // The card lives on the settings page (1 in the nav, right after the home
    // page), so a click opens that page first — that is what a developer does.
    // Ctrl+E is pressed from whatever page is open, which proves it works from
    // anywhere and not only next to the card.
    const bool click = how != QLatin1String("key");
    if (click)
        goToPage(1);

    if (m_devPush)
        reportDevTools(QStringLiteral("tooltip=%1").arg(m_devPush->toolTip()));

    if (!click) {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_E, Qt::ControlModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_E, Qt::ControlModifier);
        QCoreApplication::sendEvent(this, &press);
        QCoreApplication::sendEvent(this, &release);
    } else if (m_devPush) {
        // A press and a release in the middle of the button: that is all
        // QPushButton needs to emit clicked().
        const QPoint centre = m_devPush->rect().center();
        const QPointF onScreen = QPointF(m_devPush->mapToGlobal(centre));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(centre), onScreen, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(centre), onScreen, Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(m_devPush, &press);
        QCoreApplication::sendEvent(m_devPush, &release);
    }

    // Read back the lines a person would see, keep a picture of the panel, and
    // leave: a run that stayed open would be a hang, not a result.
    QTimer::singleShot(1200, this, [this] {
        if (m_devStatus)
            reportDevTools(QStringLiteral("status=%1").arg(m_devStatus->text()));
        if (m_toast && m_toast->isVisible())
            reportDevTools(QStringLiteral("toast=%1").arg(m_toast->text()));
        const QString report = qEnvironmentVariable("BERRY_DEVTOOLS_REPORT");
        if (!report.isEmpty())
            grab().save(report.left(report.lastIndexOf(QLatin1Char('.'))) + QStringLiteral(".png"));
        qApp->quit();
    });
}

void Panel::startSync()
{
    if (m_sync && m_sync->isRunning())
        return;

    if (m_instance && m_instance->isRunning()) {
        m_status->setText(tr("Сборка обновится после закрытия Minecraft."));
        return;
    }

    m_syncFinished = false;
    m_syncCancelled = false;
    // notice() paints the label orange; a fresh attempt is a normal status.
    // The background is part of the style on purpose: clearing the sheet
    // instead let the label paint the window colour as an opaque strip.
    m_status->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(theme::Muted.name()));
    refreshLaunch();

    if (!m_sync) {
        m_sync = new PackSync(this);
        connect(m_sync, &PackSync::updated, this, [this](int files) {
            if (!m_packUpdate)
                return;
            m_packUpdate->setToolTip(tr("Сборка обновлена: %1 файлов").arg(files));
            m_packUpdate->show();
        });
        connect(m_sync, &PackSync::progress, this, [this](int done, int total, const QString& file) {
            m_progress->show();
            m_progress->setMaximum(total);
            m_progress->setValue(done);
            // Count first: the file name is long and gets wrapped, the number
            // of the step is what the player watches.
            m_statusBase = tr("Обновление %2/%3: %1").arg(QFileInfo(file).fileName()).arg(done).arg(total);
            m_status->setText(m_statusBase);
        });
        connect(m_sync, &PackSync::finished, this, [this](bool ok, const QString& error) {
            m_progress->hide();
            m_retry->setText(tr("Повторить"));
            m_retry->setToolTip(QString());
            static_cast<Button*>(m_retry)->setGlyph(theme::Icon::Refresh);
            m_retry->setVisible(!ok);
            if (!ok) {
                // A cancelled pass is the player's decision, not a failure: the
                // state has to say what actually happened to the build, and
                // whether playing the installed one is still safe.
                if (m_sync && m_sync->cancelled()) {
                    m_syncCancelled = true;
                    // The player stopped the pass on purpose: the next press
                    // of "Играть" starts a fresh check instead of launching.
                    m_playAfterSync = false;
                    const bool wrote = m_sync->changesWritten() > 0;
                    m_syncFinished = !wrote && m_sync->hasInstalledState();
                    m_status->setStyleSheet(
                        QStringLiteral("color:%1; background:transparent;").arg(theme::Warn.name()));
                    m_status->setText(m_syncFinished
                                          ? tr("Обновление отменено — сборка не изменилась, играть можно.")
                                          : tr("Обновление отменено на середине — нажми «Повторить», чтобы докачать."));
                    if (m_syncFinished) {
                        Tweaks::applyAll();
                        rebuildModSwitches();
                        installMissingOptionalMods();
                    }
                    refreshLaunch();
                    refreshDiagnostics();
                    if (m_selfTest && !m_selfTestDone) {
                        m_selfTestDone = true;
                        QTimer::singleShot(300, this, &Panel::runSelfTest);
                    }
                    return;
                }
                // The site is unreachable but the pack is already installed:
                // a temporary outage must not lock the player out of the game.
                if (m_sync && m_sync->indexUnreachable() && m_sync->hasInstalledState()) {
                    m_syncFinished = true;
                    m_status->setStyleSheet(
                        QStringLiteral("color:%1; background:transparent;").arg(theme::Warn.name()));
                    // The player needs both facts: the build still runs, and
                    // what to do about it. The reason stays in the tooltip.
                    m_status->setText(
                        tr("Сайт сборки недоступен — играю установленную версию. "
                           "Проверь интернет и нажми «Повторить»."));
                    m_status->setToolTip(error);
                    Tweaks::applyAll();
                    rebuildModSwitches();
                    installMissingOptionalMods();
                    refreshLaunch();
                    refreshDiagnostics();
                    // The site is down but the installed build is complete: a
                    // press of "Играть" still ends in the game.
                    if (m_playAfterSync)
                        launchGame();
                    return;
                }
                // Never let the player start the game on a half-updated pack.
                m_playAfterSync = false;
                m_syncFinished = false;
                // The sync's own messages already start with "Не удалось…":
                // prefixing them again read as "Не удалось обновить: Не удалось…".
                m_status->setText(error.startsWith(QStringLiteral("Не удалось"))
                                      ? error
                                      : tr("Не удалось обновить: %1").arg(error));
                refreshLaunch();
                refreshDiagnostics();
                return;
            }

            // Moving optional mods and rewriting configs touches files, but it
            // also reads QSettings and the instance list, which belong to the
            // GUI thread. Queue it there so it runs after the window painted
            // the completed sync instead of from a worker thread.
            m_status->setText(tr("Применяю настройки…"));
            QTimer::singleShot(0, this, [this] {
                Tweaks::applyAll();
                // Old builds left jars of mods the pack no longer ships, and a
                // client with a mod the server does not have cannot join. The
                // check before launch clears them out, so the folder always
                // matches the pack the player is about to start.
                const QStringList foreignMods =
                    Tweaks::removeForeignMods(m_sync ? m_sync->shippedModJars() : QStringList());
                // The sync may have brought a new berry-clients.json: pick up
                // added and removed optional mods without a restart.
                rebuildModSwitches();
                if (m_packs)
                    m_packs->setChecked(Tweaks::packsEnabled());
                if (m_shaders)
                    m_shaders->setChecked(Tweaks::shadersEnabled());
                m_syncFinished = true;
                m_status->setStyleSheet(
                    QStringLiteral("color:%1; background:transparent;").arg(theme::Muted.name()));
                m_status->setText(foreignMods.isEmpty()
                                      ? tr("Сборка готова")
                                      : tr("Сборка готова — убрано лишних модов: %1").arg(foreignMods.size()));
                installMissingOptionalMods();
                refreshLaunch();
                refreshDiagnostics();
                refreshSkins();
                // The press of "Играть" that started this pass: the pack is
                // now up to date, so the game starts without a second click.
                if (m_playAfterSync)
                    launchGame();
                if (m_selfTest && !m_selfTestDone) {
                    m_selfTestDone = true;
                    QTimer::singleShot(300, this, &Panel::runSelfTest);
                }
            });
        });
    }

    m_progress->setMaximum(0);
    m_progress->setValue(0);
    m_progress->show();
    // One button, two jobs: while a pass runs it stops it.
    m_retry->setText(tr("Отменить"));
    m_retry->setToolTip(tr("Остановить обновление"));
    static_cast<Button*>(m_retry)->setGlyph(theme::Icon::Close);
    m_retry->show();
    m_statusBase = tr("Проверка файлов сборки…");
    m_status->setText(m_statusBase);
    m_status->setToolTip(QString());
    m_sync->start();
}

void Panel::onSyncClicked()
{
    if (m_sync && m_sync->isRunning()) {
        m_sync->abort();
        return;
    }
    startSync();
}

void Panel::runSelfTest()
{
    const QString dir = qEnvironmentVariable("BERRY_SELFTEST");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    QStringList report;

    // 1) Two clicks on a ready "Играть" must reach the launcher once.
    if (m_syncFinished) {
        m_play->click();
        onPlay();  // the button is disabled by now; the flag itself must refuse
        report << QStringLiteral("play_clicks=2 launch_attempts=%1 during_launch_enabled=%2 during_launch_text=%3")
                      .arg(m_launchAttempts)
                      .arg(m_play->isEnabled() ? 1 : 0)
                      .arg(m_play->text());
        m_launching = false;
        refreshLaunch();
        report << QStringLiteral("play_after_reset_enabled=%1 play_after_reset_text=%2")
                      .arg(m_play->isEnabled() ? 1 : 0)
                      .arg(m_play->text());
    } else {
        report << QStringLiteral("play_clicks=skipped build_not_ready");
    }

    // 2) A second start while a pass runs must be ignored by PackSync itself.
    startSync();
    const int first = m_sync ? m_sync->startCount() : -1;
    startSync();
    const int second = m_sync ? m_sync->startCount() : -1;
    report << QStringLiteral("sync_start_calls=2 start_count_before=%1 after_second=%2 second_was_ignored=%3")
                  .arg(first)
                  .arg(second)
                  .arg(first == second ? 1 : 0);
    report << QStringLiteral("while_running_retry_text=%1 retry_visible=%2 progress_visible=%3")
                  .arg(m_retry->text())
                  .arg(m_retry->isVisible() ? 1 : 0)
                  .arg(m_progress->isVisible() ? 1 : 0);
    grab().save(QDir(dir).filePath(QStringLiteral("selftest-running.png")));

    // 3) Cancel must end the pass and put the controls into a honest state.
    if (m_sync && m_sync->isRunning())
        m_sync->abort();
    report << QStringLiteral("cancel_status=%1").arg(m_status->text());
    report << QStringLiteral("cancel_progress_visible=%1 retry_visible=%2 retry_text=%3")
                  .arg(m_progress->isVisible() ? 1 : 0)
                  .arg(m_retry->isVisible() ? 1 : 0)
                  .arg(m_retry->text());
    report << QStringLiteral("cancel_play_enabled=%1 chip=%2 sync_finished=%3")
                  .arg(m_play->isEnabled() ? 1 : 0)
                  .arg(m_chip->text())
                  .arg(m_syncFinished ? 1 : 0);
    grab().save(QDir(dir).filePath(QStringLiteral("selftest-cancelled.png")));

    QFile out(QDir(dir).filePath(QStringLiteral("selftest.txt")));
    if (out.open(QIODevice::WriteOnly | QIODevice::Text))
        out.write(report.join(QLatin1Char('\n')).toUtf8() + '\n');
    qApp->quit();
}

void Panel::startPing()
{
    for (int i = 0; i < m_serverPings.size() && i < m_servers.size(); ++i) {
        ServerPing* ping = m_serverPings.at(i);
        if (ping->isRunning())
            continue;
        ping->query(m_servers.at(i).host, m_servers.at(i).port);
    }
}
void Panel::onMemoryChanged(int gigabytes)
{
    if (m_loading || !m_instance)
        return;

    auto* settings = m_instance->settings();
    settings->set(QStringLiteral("OverrideMemory"), true);
    settings->set(QStringLiteral("MaxMemAlloc"), gigabytes * 1024);
    settings->set(QStringLiteral("MinMemAlloc"), qMin(2048, gigabytes * 512));
}

void Panel::onJavaEdited()
{
    if (m_loading || !m_instance)
        return;

    auto* settings = m_instance->settings();
    const QString path = m_javaPath->text().trimmed();
    if (path.isEmpty()) {
        settings->set(QStringLiteral("OverrideJavaLocation"), false);
        return;
    }
    settings->set(QStringLiteral("JavaPath"), path);
    settings->set(QStringLiteral("OverrideJavaLocation"), true);
}

void Panel::installMissingOptionalMods()
{
    if (!m_instance || m_instance->isRunning() || m_optionalInstallRunning)
        return;

    Tweaks::Mod missing;
    bool found = false;
    for (const Tweaks::Mod& mod : Tweaks::mods()) {
        if (!Tweaks::modNeedsInstall(mod))
            continue;
        missing = mod;
        found = true;
        break;
    }
    if (!found)
        return;

    m_optionalInstallRunning = true;
    if (m_settingsStatus)
        m_settingsStatus->setText(tr("Скачиваю %1…").arg(missing.label));

    Tweaks::installOptionalMod(missing, [this, missing](bool ok, const QString& error) {
        m_optionalInstallRunning = false;
        if (!ok) {
            // The author's default could not be fetched: remember it as off so
            // the launcher does not retry the same download on every launch.
            // A companion has no own switch, so a failed download must not
            // restart the same attempt in a loop within this session.
            Tweaks::setModEnabled(missing, false);
            if (m_settingsStatus)
                m_settingsStatus->setText(tr("%1: %2").arg(missing.label, error));
            if (!missing.companion.isEmpty())
                return;
        } else {
            Tweaks::applyAll();
            rebuildModSwitches();
            if (m_settingsStatus)
                m_settingsStatus->setText(tr("%1 включён").arg(missing.label));
            m_status->setText(tr("%1 установлен").arg(missing.label));
        }
        QTimer::singleShot(0, this, &Panel::installMissingOptionalMods);
    });
}

void Panel::rebuildModSwitches()
{
    if (!m_modGrid || !m_modsCard)
        return;

    // The list lives in the pack: it changes when the author adds or removes an
    // optional mod. Rebuild only when the list itself changed, otherwise just
    // refresh the ticks (and never index past the switches we actually made).
    QVector<Tweaks::Mod> mods;
    for (const Tweaks::Mod& mod : Tweaks::mods()) {
        if (!mod.hidden())
            mods.append(mod);
    }
    QString signature;
    for (const Tweaks::Mod& mod : mods)
        signature += mod.key + QLatin1Char('|') + mod.label + QLatin1Char('|') + mod.hint +
                     (mod.downloadable() ? QLatin1Char('1') : QLatin1Char('0')) + QLatin1Char('\n');

    if (signature == m_modsSignature && m_modChecks.size() == mods.size()) {
        m_loading = true;
        for (int i = 0; i < mods.size(); ++i)
            m_modChecks.at(i)->setChecked(Tweaks::modEnabled(mods.at(i)));
        m_loading = false;
        return;
    }

    m_modsSignature = signature;
    while (QLayoutItem* item = m_modGrid->takeAt(0)) {
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    m_modChecks.clear();

    int index = 0;
    for (const Tweaks::Mod& mod : mods) {
        auto* check = new Switch(mod.label, m_modsCard);
        check->setToolTip(mod.hint);
        check->setChecked(Tweaks::modEnabled(mod));
        m_modChecks.append(check);
        connect(check, &QCheckBox::toggled, this, [this, mod](bool on) {
            if (m_loading)
                return;
            Tweaks::setModEnabled(mod, on);
            if (on && mod.downloadable()) {
                m_settingsStatus->setText(tr("Скачиваю %1…").arg(mod.label));
                Tweaks::installOptionalMod(mod, [this, mod](bool ok, const QString& error) {
                    if (!ok) {
                        Tweaks::setModEnabled(mod, false);
                        const QVector<Tweaks::Mod> list = Tweaks::mods();
                        m_loading = true;
                        for (int i = 0; i < qMin(list.size(), m_modChecks.size()); ++i) {
                            if (list.at(i).key == mod.key)
                                m_modChecks.at(i)->setChecked(false);
                        }
                        m_loading = false;
                        m_settingsStatus->setText(tr("%1: %2").arg(mod.label, error));
                    } else {
                        m_settingsStatus->setText(tr("%1 включён").arg(mod.label));
                    }
                    applyTweaks(mod.label);
                    // Hidden companions follow this switch, so fetch them now
                    // instead of waiting for the next launcher start.
                    installMissingOptionalMods();
                });
                return;
            }
            applyTweaks(mod.label);
        });
        m_modGrid->addWidget(check, index / 2, index % 2);
        ++index;
    }
}

void Panel::applyTweaks(const QString& note)
{
    Tweaks::applyAll();
    if (m_settingsStatus)
        m_settingsStatus->setText(tr("%1 · применено").arg(note));
    refreshDiagnostics();
}

void Panel::refreshDiagnostics()
{
    if (m_diagValues.isEmpty())
        return;

    const QString root = APPLICATION->dataRoot();
    const QString java = m_instance ? m_instance->settings()->get(QStringLiteral("JavaPath")).toString() : QString();
    const int memory = m_instance ? m_instance->settings()->get(QStringLiteral("MaxMemAlloc")).toInt() / 1024 : 0;
    const QStorageInfo storage(root);

    const QStringList values{
        QStringLiteral("BerryTrip %1 · Qt %2").arg(Config::version(), QLatin1String(qVersion())),
        m_instance ? QStringLiteral("%1 · модов: %2").arg(Config::instanceRoot(), QString::number(Tweaks::modCount()))
                   : tr("не создан"),
        (java.isEmpty() ? tr("автоматически") : QDir::toNativeSeparators(java)) +
            QStringLiteral(" · ") + tr("видеокарта: %1").arg(Tweaks::gpuPreferenceSummary()),
        Tweaks::summary(),
        tr("%1 ГБ выделено · всего %2 ГБ").arg(memory).arg(totalRamGb()),
        tr("%1 ГБ свободно · %2").arg(humanGb(storage.bytesAvailable()), QDir::toNativeSeparators(root)),
    };

    for (int i = 0; i < m_diagValues.size() && i < values.size(); ++i)
        m_diagValues.at(i)->setText(values.at(i));
}
bool Panel::autoUpdateWanted() const
{
    // On by default: players who never open the settings still get updates.
    if (!m_instance || !m_instance->settings())
        return true;
    const QVariant value = m_instance->settings()->get(QStringLiteral("BerryAutoUpdate"));
    return value.isNull() ? true : value.toBool();
}

void Panel::checkUpdates()
{
    if (!m_updater)
        return;
    if (m_updater->isDownloading()) {
        if (m_aboutStatus)
            m_aboutStatus->setText(tr("Скачиваю обновление…"));
        return;
    }
    if (m_updater->isChecking())
        return;
    m_lastUpdateCheck = QDateTime::currentMSecsSinceEpoch();
    if (m_aboutStatus) {
        m_aboutStatus->setText(tr("Проверяю обновления…"));
        m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Dim.name()));
    }
    m_updater->check();
}

void Panel::installUpdate()
{
    if (!m_updater)
        return;

    // A second click while the download runs must not start another download.
    if (m_updater->isDownloading()) {
        if (m_aboutStatus)
            m_aboutStatus->setText(tr("Скачивание уже идёт…"));
        return;
    }

    if (m_updateReady) {
        if (m_instance && m_instance->isRunning()) {
            // Do not lose the click: installing quits the launcher, and a
            // launcher exit can take the game down with it, so apply it when
            // the game closes instead.
            m_installPending = true;
            const QString message = tr("Обновление установится, как только закроешь Minecraft.");
            if (m_updateText)
                m_updateText->setText(message);
            if (m_aboutStatus)
                m_aboutStatus->setText(message);
            return;
        }
        // Stop writing pack files before the installer replaces the launcher.
        if (m_sync && m_sync->isRunning())
            m_sync->abort();
        QString error;
        m_installPending = false;
        if (!m_updater->install(&error)) {
            if (m_updateText)
                m_updateText->setText(error);
            if (m_aboutStatus)
                m_aboutStatus->setText(error);
            return;
        }
        QApplication::quit();
        return;
    }

    if (!m_updateCanAuto) {
        if (!m_updatePageUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_updatePageUrl));
        return;
    }
    m_updater->download();
}

void Panel::onPlay()
{
    // A second click while the first one is still starting would launch a
    // second Minecraft: the instance is not "running" yet at that moment.
    if (!m_instance || m_instance->isRunning() || m_launching)
        return;

    if (!signedIn()) {
        goToPage(0);
        if (m_nick)
            m_nick->setFocus();
        setStatusLabel(m_authStatus, tr("Сначала войди: ник и кнопка «Войти»."), theme::Warn);
        return;
    }

    // The self-test counts the launch decision without a sync pass or java.
    if (m_selfTest) {
        launchGame();
        return;
    }

    // Every press checks the pack first. A build published while the launcher
    // was open would otherwise start the game on the old files, and the server
    // refuses a client whose mods do not match. The game starts as soon as the
    // pass is clean.
    m_playAfterSync = true;
    refreshLaunch();
    if (m_sync && m_sync->isRunning()) {
        m_status->setText(tr("Проверяю обновления перед запуском…"));
        return;
    }
    startSync();
}

void Panel::launchGame()
{
    m_playAfterSync = false;
    if (!m_instance || m_instance->isRunning() || m_launching)
        return;

    Tweaks::applyAll();
    m_launching = true;
    m_play->setEnabled(false);
    m_play->setText(tr("Запускаю…"));
    // Self-test hook: counts the real decision without starting java, so a
    // repeated-click check does not open a game on the reviewer's machine.
    if (m_selfTest) {
        ++m_launchAttempts;
        return;
    }
    // Plain launch: the player lands in the main menu, not on the server.
    if (!APPLICATION->launch(m_instance, LaunchMode::Normal)) {
        m_launching = false;
        notice(tr("Запуск не удался — проверь аккаунт и Java."));
        refreshLaunch();
        return;
    }
    // Prism reports a failed start asynchronously or not at all; without this
    // the button would stay on "Запускаю…" forever.
    QTimer::singleShot(60 * 1000, this, [this] {
        if (!m_instance || m_instance->isRunning())
            return;
        m_launching = false;
        refreshLaunch();
    });
}

void Panel::onJoin()
{
    if (!m_instance || m_instance->isRunning())
        return;

    if (!signedIn()) {
        goToPage(0);
        if (m_nick)
            m_nick->setFocus();
        setStatusLabel(m_authStatus, tr("Сначала войди: ник и кнопка «Войти»."), theme::Warn);
        return;
    }

    if (!m_syncFinished) {
        notice(tr("Сборка ещё обновляется — подожди немного."));
        return;
    }

    const int index = m_server ? m_server->currentData().toInt() : -1;
    if (index < 0 || index >= m_servers.size()) {
        notice(tr("Выбери сервер в списке."));
        return;
    }

    Tweaks::applyAll();
    // No auto-join: the client asked for the server before mods registered
    // their network channels and NeoForge dropped it with "Клиент несовместим".
    // The server sits in the game's own list (servers.dat), so the player
    // joins from «Сетевая игра» after the game has finished loading.
    if (!APPLICATION->launch(m_instance, LaunchMode::Normal)) {
        notice(tr("Запуск не удался — проверь аккаунт и Java."));
        return;
    }
    notice(tr("Игра запускается. Сервер — в списке «Сетевая игра»."));
}
void Panel::notice(const QString& text)
{
    if (text.isEmpty())
        return;
    showToast(text);
    if (!m_status)
        return;
    m_statusBase = text;
    m_status->setText(text);
    m_status->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(theme::Warn.name()));
}

void Panel::showToast(const QString& text)
{
    if (!m_toast || text.isEmpty())
        return;
    m_toast->setText(text);
    m_toast->show();
    repositionToast();
    if (m_toastTimer)
        m_toastTimer->start();
    if (!m_shot) {
        auto* effect = new QGraphicsOpacityEffect(m_toast);
        m_toast->setGraphicsEffect(effect);
        auto* animation = new QPropertyAnimation(effect, "opacity", this);
        animation->setDuration(180);
        animation->setStartValue(0.0);
        animation->setEndValue(1.0);
        animation->setEasingCurve(QEasingCurve::OutCubic);
        connect(animation, &QPropertyAnimation::finished, m_toast, [this] { m_toast->setGraphicsEffect(nullptr); });
        animation->start(QAbstractAnimation::DeleteWhenStopped);
    }
}

void Panel::repositionToast()
{
    if (!m_toast || m_toast->isHidden())
        return;
    const int width = qMax(260, qMin(this->width() - 120, 720));
    m_toast->setFixedWidth(width);
    m_toast->adjustSize();
    m_toast->setFixedWidth(width);
    m_toast->move((this->width() - width) / 2, qMax(0, this->height() - m_toast->height() - 28));
    m_toast->raise();
}

void Panel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    layoutSkinDrawer();
    repositionToast();
}

// --------------------------------------------------------------- window shell
void installSoloUi(QMainWindow* window)
{
    // One window, one tray, one frame. Static guards stop duplicate trays
    // (5 ghost icons) when MainWindow is ever re-created.
    static QSystemTrayIcon* g_tray = nullptr;
    static bool g_filtersInstalled = false;
    static bool g_applied = false;

    if (g_applied)
        return;
    g_applied = true;

    theme::applyApplication();
    window->setWindowIcon(theme::appIcon());
    window->setWindowTitle(QStringLiteral("BerryTrip %1").arg(Config::version()));
    // Our own frame instead of the native Windows one.
    window->setWindowFlags((window->windowFlags() & ~Qt::WindowMinimizeButtonHint & ~Qt::WindowMaximizeButtonHint) |
                           Qt::FramelessWindowHint | Qt::Window);
#ifdef Q_OS_WIN
    // Keep the old BerryTrip executable icon in the taskbar/Alt-Tab.
    window->setAttribute(Qt::WA_TranslucentBackground, false);
#endif

    // Only hide the Prism chrome. Deleting these widgets is not an option:
    // MainWindow keeps raw pointers to its toolbars and crashes on next use.
    if (auto* bar = window->menuBar())
        bar->hide();
    if (auto* bar = window->statusBar())
        bar->hide();
    for (auto* bar : window->findChildren<QToolBar*>())
        bar->hide();
    for (auto* dock : window->findChildren<QDockWidget*>())
        dock->hide();
    if (auto* central = window->centralWidget())
        central->hide();

    auto* panel = new Panel(window);
    panel->setGeometry(window->rect());
    panel->show();
    panel->raise();

    if (!g_filtersInstalled) {
        g_filtersInstalled = true;
        window->installEventFilter(new OverlayFilter(panel, window));
        qApp->installEventFilter(new PopupFilter(panel, qApp));
        window->installEventFilter(new PrismChromeFilter(window, window));
    }
    // Fit the window to the real screen. The old fixed 1240x760 was taller
    // than the work area on 1366x768, so the footer and the play area were cut
    // off, and a fixed size also made maximise do nothing.
    const QRect available = window->screen() ? window->screen()->availableGeometry() : QRect(0, 0, 1280, 800);
    QSize target(1240, 780);
    QPoint position;
    // "x,y,w,h" is written by saveWindowGeometry() below; a plain string keeps
    // the value readable in the config instead of relying on QRect INI syntax.
    const QRect saved = parseWindowGeometry(
        APPLICATION->settings()->get(QStringLiteral("BerryWindowGeometry")).toString());
    if (saved.isValid()) {
        target = saved.size();
        if (available.intersects(saved))
            position = saved.topLeft();  // otherwise stay centred, never off-screen
    }
    target.setWidth(qBound(qMin(1120, available.width()), target.width(), available.width()));
    target.setHeight(qBound(qMin(660, available.height()), target.height(), available.height()));
    window->setMinimumSize(qMin(1120, available.width()), qMin(660, available.height()));
    window->resize(target);
    if (position.isNull())
        position = available.center() - QPoint(target.width() / 2, target.height() / 2);
    // Never restore a window the user cannot reach again.
    position.setX(qBound(available.left(), position.x(), available.right() - target.width() + 1));
    position.setY(qBound(available.top(), position.y(), available.bottom() - target.height() + 1));
    window->move(position);
    if (APPLICATION->settings()->get(QStringLiteral("BerryWindowMaximized")).toBool())
        window->showMaximized();

#ifdef Q_OS_WIN
    FramelessFrameFilter::ensureFrame(reinterpret_cast<HWND>(window->winId()));
    qApp->installNativeEventFilter(new FramelessFrameFilter(window));
#endif

    // Closing hides to the tray, so MainWindow never saves its own geometry:
    // remember ours both when hiding and when quitting.
    const auto saveWindowGeometry = [window] {
        auto* settings = APPLICATION->settings();
        settings->set(QStringLiteral("BerryWindowMaximized"), window->isMaximized());
        if (!window->isMaximized() && !window->isMinimized() && window->isVisible()) {
            const QRect geometry = window->geometry();
            settings->set(QStringLiteral("BerryWindowGeometry"),
                          QStringLiteral("%1,%2,%3,%4")
                              .arg(geometry.x())
                              .arg(geometry.y())
                              .arg(geometry.width())
                              .arg(geometry.height()));
        }
    };
    QObject::connect(qApp, &QApplication::aboutToQuit, window, saveWindowGeometry);

    if (!g_tray && QSystemTrayIcon::isSystemTrayAvailable()) {
        qApp->setQuitOnLastWindowClosed(false);
        g_tray = new QSystemTrayIcon(window);
        g_tray->setIcon(theme::appIcon());
        g_tray->setToolTip(QStringLiteral("BerryTrip %1").arg(Config::version()));
        auto* menu = new QMenu(window);
        auto* open = menu->addAction(QObject::tr("Открыть"));
        auto* hide = menu->addAction(QObject::tr("Свернуть в трей"));
        menu->addSeparator();
        auto* quit = menu->addAction(QObject::tr("Выход"));
        g_tray->setContextMenu(menu);
        const auto restore = [window] {
            window->showNormal();
            window->raise();
            window->activateWindow();
        };
        QObject::connect(open, &QAction::triggered, window, restore);
        QObject::connect(hide, &QAction::triggered, window, [window] { window->hide(); });
        QObject::connect(quit, &QAction::triggered, qApp, &QApplication::quit);
        QObject::connect(g_tray, &QSystemTrayIcon::activated, window,
                         [restore](QSystemTrayIcon::ActivationReason reason) {
                             if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
                                 restore();
                         });
        g_tray->show();
        window->installEventFilter(new TrayFilter(window, g_tray, saveWindowGeometry));
        QObject::connect(qApp, &QApplication::aboutToQuit, window, [] {
            if (g_tray) g_tray->hide();
        });
    } else if (g_tray) {
        g_tray->show();
    }

    // Review hook: render every page to PNG and exit. Only used by development
    // builds that set BERRY_UI_SHOT; it never runs in a normal launch.
    if (qEnvironmentVariableIsSet("BERRY_UI_SHOT")) {
        const QString dir = qEnvironmentVariable("BERRY_UI_SHOT");
        // BERRY_UI_SHOT_DELAY captures a later state (finished sync instead of
        // "updating") without changing the normal delay.
        const int delay = qEnvironmentVariableIntValue("BERRY_UI_SHOT_DELAY");
        QTimer::singleShot(delay > 0 ? delay : 1200, panel, [panel, dir] {
            panel->capturePages(dir);
            qApp->quit();
        });
    }
}

}  // namespace berry
