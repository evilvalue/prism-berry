// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryPanel.h"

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
#include <QDockWidget>
#include <QEnterEvent>
#include <QEvent>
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
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>
#include <QStorageInfo>
#include <QSystemTrayIcon>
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
#include "LaunchMode.h"
#include "berry/BerryAuth.h"
#include "berry/BerryDevTools.h"
#include "berry/BerryConfig.h"
#include "berry/BerryInstance.h"
#include "berry/BerryPackSync.h"
#include "berry/BerryPing.h"
#include "berry/BerryServers.h"
#include "berry/BerrySkin.h"
#include "berry/DevConsole.h"
#include "berry/BerryPublishPage.h"
#include "berry/BerrySkin3D.h"
#include "berry/BerryTheme.h"
#include "berry/BerryTweaks.h"
#include "berry/BerryUpdater.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "ui/InstanceWindow.h"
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

constexpr auto SiteUrl = "https://evilvalue.github.io/berry/";
constexpr auto ChannelUrl = "https://t.me/killberries";
constexpr auto ChatUrl = "https://t.me/BerryTripChat";
constexpr auto SourcesUrl = "https://github.com/evilvalue/prism-berry";
constexpr auto UpstreamUrl = "https://github.com/PrismLauncher/PrismLauncher";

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

/// The close button hides the launcher instead of quitting it, so a running
/// download or a just-launched game is not cut off. The tray icon brings it back.
class TrayFilter : public QObject {
   public:
    TrayFilter(QWidget* window, QSystemTrayIcon* tray, std::function<void()> onHide)
        : QObject(window), m_window(window), m_tray(tray), m_onHide(std::move(onHide))
    {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == m_window && event->type() == QEvent::Close) {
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

// ---------------------------------------------------------------- UI widgets

QColor tint(const QColor& color, int alpha)
{
    QColor result(color);
    result.setAlpha(alpha);
    return result;
}

/// A flat rounded surface: the only container the launcher uses.
class Card : public QFrame {
   public:
    enum Style { Flat, Accent, Sunken };

    explicit Card(Style style = Flat, QWidget* parent = nullptr) : QFrame(parent), m_style(style)
    {
        setAttribute(Qt::WA_StyledBackground, false);
    }

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF area = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QColor fill = theme::Card;
        QColor border = theme::Line;
        if (m_style == Accent) {
            fill = theme::mix(theme::Card, theme::Accent, 9);
            border = theme::mix(theme::Line, theme::Accent, 42);
        } else if (m_style == Sunken) {
            fill = theme::Input;
            border = theme::Line;
        }

        painter.setPen(QPen(border, 1));
        painter.setBrush(fill);
        painter.drawRoundedRect(area, theme::Radius, theme::Radius);
    }

   private:
    Style m_style;
};

/// Buttons are drawn by hand so every state shares one geometry: rounded 8/10
/// surfaces, a single accent colour and icons at a consistent 18 px.
class Button : public QPushButton {
   public:
    enum Variant { Primary, Secondary, Ghost, GhostDanger, Segment, IconOnly };

    Button(const QString& text, Variant variant, QWidget* parent) : QPushButton(text, parent), m_variant(variant)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover, true);
        setFlat(true);
        applyFont();
    }

    /// Marks such as the Telegram plane need their own painter.
    void setIconPainter(std::function<void(QPainter&, const QRectF&, const QColor&)> painter)
    {
        m_painter = std::move(painter);
        update();
    }

    QSize sizeHint() const override
    {
        const QFontMetrics metrics(font());
        if (m_variant == IconOnly)
            return QSize(38, 34);
        const int iconWidth = (m_painter || m_hasIcon) ? 26 : 0;
        const int padding = m_variant == Primary ? 26 : 18;
        const int textWidth = text().isEmpty() ? 0 : metrics.horizontalAdvance(text());
        return QSize(qMin(textWidth + iconWidth + padding * 2, 320), heightFor(m_variant));
    }

    QSize minimumSizeHint() const override { return sizeHint(); }

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const bool enabled = isEnabled();
        const qreal hover = enabled ? m_hover : 0.0;
        const bool pressed = isDown() && enabled;
        const bool checked = isCheckable() && isChecked();

        QColor fill;
        QColor border = Qt::transparent;
        QColor label = theme::Text;
        int radius = theme::RadiusSmall;

        switch (m_variant) {
            case Primary:
                fill = pressed ? theme::AccentDeep : theme::mix(theme::Accent, theme::AccentHi, int(hover * 100));
                label = theme::OnAccent;
                radius = theme::Radius;
                break;
            case Secondary:
                fill = pressed ? theme::Input : theme::mix(theme::Card, theme::CardHi, int(hover * 100));
                border = theme::mix(theme::Line, theme::LineStrong, int(hover * 100));
                break;
            case Ghost:
                fill = pressed ? theme::CardHi : tint(theme::CardHi, int(190 * hover));
                label = theme::mix(theme::Muted, theme::Text, int(hover * 100));
                break;
            case GhostDanger:
                fill = tint(theme::Err, int(38 * hover));
                label = theme::mix(theme::Muted, theme::Err, int(hover * 100));
                break;
            case Segment:
                fill = checked ? theme::mix(theme::Card, theme::Accent, 22)
                               : theme::mix(theme::Input, theme::CardHi, int(hover * 100));
                border = checked ? theme::mix(theme::Line, theme::Accent, 55)
                                 : theme::mix(theme::Line, theme::LineStrong, int(hover * 100));
                label = checked ? theme::AccentHi : theme::mix(theme::Muted, theme::Text, int(hover * 100));
                break;
            case IconOnly:
                fill = tint(theme::CardHi, int(200 * hover));
                label = theme::mix(theme::Muted, theme::Text, int(hover * 100));
                break;
        }

        if (!enabled) {
            fill = m_variant == Primary ? theme::mix(theme::Card, theme::Accent, 26) : theme::Input;
            border = theme::Line;
            label = theme::Dim;
        }

        const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (fill.alpha() > 0) {
            painter.setPen(border.alpha() > 0 ? QPen(border, 1) : QPen(Qt::NoPen));
            painter.setBrush(fill);
            painter.drawRoundedRect(body, radius, radius);
        }

        const int side = m_variant == Primary ? 20 : 18;
        const int gap = text().isEmpty() ? 0 : 8;
        const QFontMetrics metrics(font());
        const int textWidth = text().isEmpty() ? 0 : metrics.horizontalAdvance(text());
        const int iconWidth = (m_painter || m_hasIcon) ? side : 0;
        const int contentWidth = iconWidth + (iconWidth > 0 ? gap : 0) + textWidth;
        const int sidePadding = m_variant == Primary ? 24 : 16;
        int x = m_center ? int((body.width() - contentWidth) / 2.0) : int(body.left()) + sidePadding;
        const int textLimit = m_center ? int(body.right()) - 10 : int(body.right()) - sidePadding;

        if (m_painter) {
            const QRectF iconRect(x, body.center().y() - side / 2.0, side, side);
            m_painter(painter, iconRect, label);
            x += side + gap;
        } else if (m_hasIcon) {
            const QRectF iconRect(x, body.center().y() - side / 2.0, side, side);
            theme::paintIcon(painter, m_icon, iconRect, label, side <= 18 ? 1.6 : 1.7);
            x += side + gap;
        }

        if (!text().isEmpty() && m_variant != IconOnly) {
            painter.setFont(font());
            painter.setPen(label);
            const QString shown = metrics.elidedText(text(), Qt::ElideRight, qMax(0, textLimit - x));
            painter.drawText(QRectF(x, body.top(), textLimit - x, body.height()), Qt::AlignVCenter | Qt::AlignLeft,
                             shown);
        }

        if (hasFocus() && enabled) {
            QColor ring = theme::Accent;
            ring.setAlpha(120);
            painter.setPen(QPen(ring, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(body.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
        }
    }

    void enterEvent(QEnterEvent* event) override
    {
        QPushButton::enterEvent(event);
        animateHover(1.0);
    }

    void leaveEvent(QEvent* event) override
    {
        QPushButton::leaveEvent(event);
        animateHover(0.0);
    }

   public:
    void setGlyph(theme::Icon icon)
    {
        m_hasIcon = true;
        m_icon = icon;
        update();
    }

    /// Centred feels right for a single primary action; lists of links and
    /// buttons inside cards read better left aligned.
    void setCenter(bool center)
    {
        m_center = center;
        update();
    }

    void applyFont()
    {
        if (m_variant == Primary)
            setFont(theme::ui(14, QFont::DemiBold));
        else if (m_variant == Segment)
            setFont(theme::ui(12, QFont::Medium));
        else
            setFont(theme::ui(13, QFont::Medium));
    }

    static int heightFor(Variant variant)
    {
        switch (variant) {
            case Primary:
                return 46;
            case Segment:
                return 34;
            case IconOnly:
                return 34;
            default:
                return 38;
        }
    }

   private:
    void animateHover(qreal target)
    {
        if (!m_hoverAnim) {
            m_hoverAnim = new QVariantAnimation(this);
            m_hoverAnim->setDuration(140);
            m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
            connect(m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
                m_hover = value.toReal();
                update();
            });
        }
        m_hoverAnim->stop();
        m_hoverAnim->setStartValue(m_hover);
        m_hoverAnim->setEndValue(target);
        m_hoverAnim->start();
    }

    Variant m_variant;
    theme::Icon m_icon = theme::Icon::Info;
    bool m_hasIcon = false;
    bool m_center = true;
    qreal m_hover = 0.0;
    QVariantAnimation* m_hoverAnim = nullptr;
    std::function<void(QPainter&, const QRectF&, const QColor&)> m_painter;
};

/// Slim rounded progress bar; an indefinite range turns it into a marching
/// segment instead of Qt's dotted fill.
class ProgressBar : public QProgressBar {
   public:
    explicit ProgressBar(QWidget* parent = nullptr) : QProgressBar(parent)
    {
        setTextVisible(false);
        setFixedHeight(8);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_tick = new QTimer(this);
        m_tick->setInterval(33);
        connect(m_tick, &QTimer::timeout, this, [this] {
            if (maximum() > 0)
                return;
            m_phase = (m_phase + 3) % 130;
            update();
        });
        m_tick->start();
    }

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);

        const QRectF track = QRectF(rect());
        painter.setBrush(theme::Input);
        painter.drawRoundedRect(track, 4, 4);

        if (maximum() <= 0) {
            const qreal width = track.width() * 0.3;
            const qreal travel = track.width() + width;
            const qreal left = track.left() + travel * (m_phase / 130.0) - width;
            QRectF segment(left, track.top(), width, track.height());
            segment = segment.intersected(track);
            if (segment.width() > 1) {
                painter.setBrush(theme::Accent);
                painter.drawRoundedRect(segment, 4, 4);
            }
            return;
        }

        const qreal fraction = qBound(0.0, qreal(value()) / qreal(qMax(1, maximum())), 1.0);
        if (fraction <= 0.0)
            return;
        QRectF fill(track.left(), track.top(), qMax<qreal>(8, track.width() * fraction), track.height());
        painter.setBrush(theme::Accent);
        painter.drawRoundedRect(fill, 4, 4);
    }

   private:
    QTimer* m_tick = nullptr;
    int m_phase = 0;
};

/// A switch reads faster than a checkbox on a dark UI and matches the rounded
/// surfaces; the whole row is the hit target.
class Switch : public QCheckBox {
   public:
    explicit Switch(const QString& text, QWidget* parent = nullptr) : QCheckBox(text, parent)
    {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setFont(theme::ui(13));
        setMinimumHeight(30);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(this, &QCheckBox::toggled, this, [this](bool on) { animateKnob(on ? 1.0 : 0.0); });
    }

    QSize sizeHint() const override
    {
        const int width = 46 + QFontMetrics(font()).horizontalAdvance(text()) + 12;
        return QSize(qMin(width, 360), 30);
    }

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const bool hovered = underMouse() && isEnabled();
        const QRectF track(0.5, (height() - 20) / 2.0, 36, 20);

        QColor trackColor = theme::mix(theme::Input, theme::Accent, int(m_knob * 100));
        if (hovered)
            trackColor = theme::mix(trackColor, QColor(Qt::white), 8);
        QColor border = theme::mix(theme::Line, theme::Accent, int(m_knob * 100));
        if (!isEnabled()) {
            trackColor = theme::Input;
            border = theme::Line;
        }

        painter.setPen(QPen(border, 1));
        painter.setBrush(trackColor);
        painter.drawRoundedRect(track, 10, 10);

        const qreal knobX = track.left() + 10 + (track.width() - 20) * m_knob;
        painter.setPen(Qt::NoPen);
        painter.setBrush(isEnabled() ? theme::mix(theme::Muted, QColor(Qt::white), int(m_knob * 100)) : theme::Dim);
        painter.drawEllipse(QPointF(knobX, track.center().y()), 6.5, 6.5);

        painter.setFont(font());
        painter.setPen(isEnabled() ? (hovered ? theme::Text : theme::Muted) : theme::Dim);
        painter.drawText(QRectF(48, 0, width() - 48, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

   private:
    void animateKnob(qreal target)
    {
        if (!m_knobAnim) {
            m_knobAnim = new QVariantAnimation(this);
            m_knobAnim->setDuration(150);
            m_knobAnim->setEasingCurve(QEasingCurve::OutCubic);
            connect(m_knobAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
                m_knob = value.toReal();
                update();
            });
        }
        m_knobAnim->stop();
        m_knobAnim->setStartValue(m_knob);
        m_knobAnim->setEndValue(target);
        m_knobAnim->start();
    }

    qreal m_knob = 0.0;
    QVariantAnimation* m_knobAnim = nullptr;
};

/// Darkens the page behind the skin drawer and closes it on a click.
class Scrim : public QWidget {
   public:
    explicit Scrim(QWidget* parent = nullptr) : QWidget(parent) {}

    std::function<void()> onClick;

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(3, 6, 10, 156));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (onClick)
            onClick();
        QWidget::mousePressEvent(event);
    }
};

/// Sidebar entry: icon + label, with the active one filled in the accent tint.
class NavButton : public QPushButton {
   public:
    NavButton(const QString& text, theme::Icon icon, QWidget* parent) : QPushButton(text, parent), m_icon(icon)
    {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover, true);
        setFont(theme::ui(13, QFont::Medium));
        setFixedHeight(40);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

   protected:
    void enterEvent(QEnterEvent* event) override
    {
        QPushButton::enterEvent(event);
        animateHover(1.0);
    }

    void leaveEvent(QEvent* event) override
    {
        QPushButton::leaveEvent(event);
        animateHover(0.0);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const bool active = isChecked();
        const qreal hover = m_hover;

        if (active || hover > 0.01) {
            const QRectF area = QRectF(rect()).adjusted(0, 1, 0, -1);
            painter.setPen(Qt::NoPen);
            if (active)
                painter.setBrush(theme::mix(theme::mix(theme::Sidebar, theme::Accent, 20), theme::Accent,
                                            int(hover * 8)));
            else
                painter.setBrush(theme::mix(theme::Sidebar, QColor(Qt::white), int(3 + 5 * hover)));
            painter.drawRoundedRect(area, theme::RadiusSmall, theme::RadiusSmall);
        }
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme::Accent);
            painter.drawRoundedRect(QRectF(0, 11, 3, 18), 1.5, 1.5);
        }

        const QColor iconColor = active ? theme::AccentHi : theme::mix(theme::Dim, theme::Muted, int(hover * 100));
        theme::paintIcon(painter, m_icon, QRectF(16, (height() - 18) / 2.0, 18, 18), iconColor, 1.6);

        painter.setFont(font());
        painter.setPen(active ? theme::Text : theme::mix(theme::Muted, theme::Text, int(hover * 100)));
        painter.drawText(QRectF(44, 0, width() - 54, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

   private:
    void animateHover(qreal target)
    {
        if (!m_hoverAnim) {
            m_hoverAnim = new QVariantAnimation(this);
            m_hoverAnim->setDuration(140);
            m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
            connect(m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
                m_hover = value.toReal();
                update();
            });
        }
        m_hoverAnim->stop();
        m_hoverAnim->setStartValue(m_hover);
        m_hoverAnim->setEndValue(target);
        m_hoverAnim->start();
    }

    theme::Icon m_icon;
    qreal m_hover = 0.0;
    QVariantAnimation* m_hoverAnim = nullptr;
};

// ------------------------------------------------------------------ helpers
QLabel* textLabel(const QString& text, int pixelSize, int weight, const QColor& color, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setFont(theme::ui(pixelSize, weight));
    label->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(color.name()));
    label->setWordWrap(true);
    return label;
}

QLabel* title(const QString& text, QWidget* parent)
{
    auto* label = textLabel(text, 24, QFont::DemiBold, theme::Text, parent);
    label->setWordWrap(false);
    return label;
}

QLabel* sectionTitle(const QString& text, QWidget* parent)
{
    return textLabel(text, 15, QFont::DemiBold, theme::Text, parent);
}

QLabel* body(const QString& text, QWidget* parent)
{
    return textLabel(text, 13, QFont::Normal, theme::Muted, parent);
}

QLabel* caption(const QString& text, QWidget* parent)
{
    return textLabel(text, 12, QFont::Normal, theme::Dim, parent);
}

QFrame* divider(QWidget* parent)
{
    auto* line = new QFrame(parent);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("background:#1E2633; border:none;"));
    return line;
}

struct Tone {
    QColor fg;
    QColor tintColor;
    int alpha;
};

const Tone ToneOk{ theme::Ok, theme::Ok, 34 };
const Tone ToneWarn{ theme::Warn, theme::Warn, 34 };
const Tone ToneAccent{ theme::AccentHi, theme::Accent, 40 };
const Tone ToneMuted{ theme::Muted, QColor(Qt::white), 12 };
const Tone ToneErr{ theme::Err, theme::Err, 34 };

void setPill(QLabel* label, const QString& text, const Tone& tone)
{
    label->setText(text);
    label->setWordWrap(false);
    label->setFont(theme::ui(11, QFont::DemiBold));
    QColor background = tone.tintColor;
    background.setAlpha(tone.alpha);
    label->setStyleSheet(QStringLiteral("color:%1; background:rgba(%2,%3,%4,%5); border-radius:11px; "
                                        "padding:3px 10px;")
                             .arg(tone.fg.name())
                             .arg(background.red())
                             .arg(background.green())
                             .arg(background.blue())
                             .arg(background.alpha()));
}

void setStatusLabel(QLabel* label, const QString& text, const QColor& color)
{
    if (!label)
        return;
    label->setText(text);
    QColor background = color;
    background.setAlpha(color == theme::Dim ? 18 : 26);
    label->setFont(theme::ui(12));
    label->setStyleSheet(QStringLiteral("color:%1; background:rgba(%2,%3,%4,%5); border-radius:8px; "
                                        "padding:9px 12px;")
                             .arg(color.name())
                             .arg(background.red())
                             .arg(background.green())
                             .arg(background.blue())
                             .arg(background.alpha()));
}

Button* button(const QString& text, QWidget* parent, Button::Variant variant = Button::Secondary,
               theme::Icon icon = theme::Icon::Info, bool withIcon = false)
{
    auto* b = new Button(text, variant, parent);
    if (withIcon)
        b->setGlyph(icon);
    b->setMinimumHeight(Button::heightFor(variant));
    b->setCenter(variant == Button::Primary || variant == Button::Segment || variant == Button::IconOnly);
    return b;
}

/// Plain containers used only to group widgets must not paint their palette
/// colour: a QWidget under the launcher's stylesheet otherwise fills with the
/// window background and leaves dark holes inside a card.
QWidget* plain(QWidget* widget)
{
    widget->setAttribute(Qt::WA_StyledBackground, false);
    widget->setAutoFillBackground(false);
    widget->setStyleSheet(QStringLiteral("background: transparent;"));
    return widget;
}

/// Icon + text line used by the tips and instruction cards.
QWidget* bulletRow(QWidget* parent, theme::Icon icon, const QString& heading, const QString& detail)
{
    auto* row = plain(new QWidget(parent));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto* iconLabel = new QLabel(row);
    iconLabel->setFixedSize(20, 20);
    iconLabel->setPixmap(theme::icon(icon, theme::AccentHi).pixmap(QSize(20, 20)));
    layout->addWidget(iconLabel, 0, Qt::AlignTop);

    auto* column = new QVBoxLayout;
    column->setSpacing(2);
    column->addWidget(textLabel(heading, 13, QFont::Medium, theme::Text, row));
    if (!detail.isEmpty())
        column->addWidget(textLabel(detail, 12, QFont::Normal, theme::Dim, row));
    layout->addLayout(column, 1);
    return row;
}

QWidget* pageHeader(QWidget* parent, const QString& heading, const QString& subtitle)
{
    auto* wrap = plain(new QWidget(parent));
    auto* box = new QVBoxLayout(wrap);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(4);
    box->addWidget(title(heading, wrap));
    if (!subtitle.isEmpty())
        box->addWidget(body(subtitle, wrap));
    return wrap;
}

/// The three numbered cards that explain a flow without a wall of text.
QWidget* stepsRow(QWidget* parent, const QVector<QPair<QString, QString>>& steps)
{
    auto* wrap = plain(new QWidget(parent));
    auto* row = new QHBoxLayout(wrap);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(22);

    int index = 1;
    for (const auto& step : steps) {
        auto* column = new QVBoxLayout;
        column->setSpacing(6);

        auto* head = new QHBoxLayout;
        head->setSpacing(10);
        auto* number = new QLabel(QString::number(index++), wrap);
        number->setAlignment(Qt::AlignCenter);
        number->setFixedSize(26, 26);
        number->setFont(theme::ui(12, QFont::DemiBold));
        QColor tinted = theme::Accent;
        tinted.setAlpha(34);
        number->setStyleSheet(QStringLiteral("color:%1; background:rgba(%2,%3,%4,%5); border-radius:13px;")
                                  .arg(theme::AccentHi.name())
                                  .arg(tinted.red())
                                  .arg(tinted.green())
                                  .arg(tinted.blue())
                                  .arg(tinted.alpha()));
        head->addWidget(number, 0, Qt::AlignTop);
        head->addWidget(textLabel(step.first, 13, QFont::DemiBold, theme::Text, wrap), 1);
        column->addLayout(head);
        column->addWidget(textLabel(step.second, 12, QFont::Normal, theme::Dim, wrap));
        row->addLayout(column, 1);
    }
    row->addStretch(1);
    return wrap;
}

QLabel* iconBadge(QWidget* parent, theme::Icon icon, const QColor& color)
{
    auto* label = new QLabel(parent);
    label->setFixedSize(34, 34);
    label->setAlignment(Qt::AlignCenter);
    label->setPixmap(theme::icon(icon, color).pixmap(QSize(18, 18)));
    QColor background = color;
    background.setAlpha(30);
    label->setStyleSheet(QStringLiteral("background:rgba(%1,%2,%3,%4); border-radius:9px;")
                             .arg(background.red())
                             .arg(background.green())
                             .arg(background.blue())
                             .arg(background.alpha()));
    return label;
}

int totalRamGb()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
        return static_cast<int>(status.ullTotalPhys / (1024ull * 1024ull * 1024ull));
#endif
    return 8;
}

QRect parseWindowGeometry(const QString& value)
{
    const QStringList parts = value.split(QLatin1Char(','));
    if (parts.size() != 4)
        return {};
    bool ok = false;
    const int x = parts.at(0).toInt(&ok);
    if (!ok)
        return {};
    const int y = parts.at(1).toInt(&ok);
    if (!ok)
        return {};
    const int width = parts.at(2).toInt(&ok);
    if (!ok || width <= 0)
        return {};
    const int height = parts.at(3).toInt(&ok);
    if (!ok || height <= 0)
        return {};
    return QRect(x, y, width, height);
}

QString humanGb(qint64 bytes)
{
    return QString::number(bytes / (1024ll * 1024ll * 1024ll));
}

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
    close->setToolTip(tr("Свернуть в трей"));
    connect(close, &QPushButton::clicked, this, [this] {
        if (QSystemTrayIcon::isSystemTrayAvailable())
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

    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, [this] {
        if (m_drawerOpen)
            toggleSkinDrawer(false);
    });

    // ------------------------------------------------------------------ state
    if (m_shot) {
        setPill(m_chip, tr("Готово к игре"), ToneOk);
        if (m_server && m_server->count() > 0 && !m_servers.isEmpty())
            m_server->setItemText(0, tr("%1 · 3 в игре").arg(m_servers.first().name));
        m_status->setText(tr("Сборка готова"));
        m_play->setEnabled(true);
        m_join->setEnabled(true);
        refreshSkins();
        m_progress->hide();
        m_retry->hide();
        setStatusLabel(m_authStatus, tr("Вход выполнен. Ник в вайтлисте."), theme::Ok);
        setStatusLabel(m_skinStatus, tr("Скины готовы: изменения видны в игре сразу."), theme::Ok);
        if (m_navAccountName)
            m_navAccountName->setText(QStringLiteral("Steve"));
        if (m_navAccountState)
            m_navAccountState->setText(tr("вход выполнен"));
        refreshDiagnostics();
        return;
    }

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

    // BerryTrip launches Minecraft itself: Prism's console and its error
    // window must never appear behind the game.
    m_instance->settings()->set(QStringLiteral("ShowConsole"), false);
    m_instance->settings()->set(QStringLiteral("ShowConsoleOnError"), false);
    removeLegacyAutomodpack();

    m_loading = true;
    m_memory->setValue(qBound(2, m_instance->settings()->get(QStringLiteral("MaxMemAlloc")).toInt() / 1024, 32));
    if (m_instance->settings()->get(QStringLiteral("OverrideJavaLocation")).toBool())
        m_javaPath->setText(QDir::toNativeSeparators(m_instance->settings()->get(QStringLiteral("JavaPath")).toString()));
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
        setStatusLabel(m_authStatus, text, failure ? theme::Err : theme::Muted);
        refreshAuth();
    });
    connect(m_auth, &TelegramAuth::authenticated, this, [this](const QString& nick) {
        TelegramAuth::useOfflineAccount(nick);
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

void Panel::capturePublish(const QString& dir)
{
    if (!m_instance)
        return;
    QDir().mkpath(dir);
    // The editor is Prism's own Edit Instance window: every page stays, and the
    // publish page is added on top of them.
    auto* window = new InstanceWindow(m_instance);
    QCoreApplication::processEvents();
    QApplication::processEvents();
    window->grab().save(QDir(dir).filePath(QStringLiteral("edit-instance-default.png")));
    window->selectPage(QStringLiteral("berry_publish"));
    QCoreApplication::processEvents();
    QApplication::processEvents();
    window->grab().save(QDir(dir).filePath(QStringLiteral("edit-instance.png")));
    if (auto* page = window->findChild<BerryPublishPage*>()) {
        page->showPreviewTab();
        QCoreApplication::processEvents();
        QApplication::processEvents();
        window->grab().save(QDir(dir).filePath(QStringLiteral("edit-instance-preview.png")));
    }
    window->close();
}

void Panel::captureDevConsole(const QString& dir)
{
    const QString devTools = devToolsDir();
    // The console ships with the developer module; without it there is nothing
    // to render.
    if (devTools.isEmpty())
        return;
    QDir().mkpath(dir);
    DevConsole console(devTools, envValue(devTools, QStringLiteral("PACKWIZ_DIR")));
    console.show();
    QCoreApplication::processEvents();
    QApplication::processEvents();
    console.grab().save(QDir(dir).filePath(QStringLiteral("console.png")));
    console.close();
}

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
    m_nick->setPlaceholderText(tr("3–16 символов: латиница, цифры, _"));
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
        setStatusLabel(m_authStatus, tr("Ссылка скопирована — открой её в Telegram."), theme::Ok);
    });
    m_logout = button(tr("Выйти"), hero, Button::GhostDanger, theme::Icon::Logout, true);
    connect(m_logout, &QPushButton::clicked, this, [this] {
        m_auth->logout();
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

    left->addSpacing(18);
    auto* playRow = new QHBoxLayout;
    playRow->setSpacing(16);
    m_play = button(tr("Играть"), hero, Button::Primary, theme::Icon::Play, true);
    m_play->setMinimumSize(190, 50);
    m_play->setMaximumHeight(50);
    connect(m_play, &QPushButton::clicked, this, &Panel::onPlay);
    playRow->addWidget(m_play, 0, Qt::AlignVCenter);

    auto* playInfo = new QVBoxLayout;
    playInfo->setSpacing(6);
    m_status = textLabel(tr("Подготовка…"), 12, QFont::Normal, theme::Muted, hero);
    playInfo->addWidget(m_status);
    m_retry = button(tr("Повторить"), hero, Button::Ghost, theme::Icon::Refresh, true);
    m_retry->setFixedHeight(30);
    m_retry->hide();
    connect(m_retry, &QPushButton::clicked, this, &Panel::startSync);
    playInfo->addWidget(m_retry, 0, Qt::AlignLeft);
    playRow->addLayout(playInfo, 1);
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

QWidget* Panel::buildSkinDrawer()
{
    m_drawerScrim = new Scrim(this);
    m_drawerScrim->hide();
    static_cast<Scrim*>(m_drawerScrim)->onClick = [this] { toggleSkinDrawer(false); };
    m_scrimEffect = new QGraphicsOpacityEffect(m_drawerScrim);
    m_scrimEffect->setOpacity(0.0);
    m_drawerScrim->setGraphicsEffect(m_scrimEffect);

    m_drawer = new Card(Card::Flat, this);
    m_drawer->hide();
    auto* outer = new QVBoxLayout(m_drawer);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(m_drawer);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;border:none;}"));
    scroll->viewport()->setAutoFillBackground(false);

    auto* content = new QWidget(scroll);
    content->setAttribute(Qt::WA_StyledBackground, false);
    content->setStyleSheet(QStringLiteral("background:transparent;"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    head->addWidget(textLabel(tr("Скины"), 20, QFont::DemiBold, theme::Text, content), 1);
    auto* closeDrawer = button(QString(), content, Button::IconOnly, theme::Icon::Close, true);
    closeDrawer->setFixedSize(34, 30);
    closeDrawer->setToolTip(tr("Закрыть"));
    connect(closeDrawer, &QPushButton::clicked, this, [this] { toggleSkinDrawer(false); });
    head->addWidget(closeDrawer, 0, Qt::AlignVCenter);
    layout->addLayout(head);

    auto* modelGroup = new QButtonGroup(content);
    modelGroup->setExclusive(true);
    auto* modelRow = new QHBoxLayout;
    modelRow->setSpacing(8);
    const auto addModel = [&](const QString& text, const QString& value) {
        auto* b = button(text, content, Button::Segment);
        b->setCheckable(true);
        modelGroup->addButton(b);
        connect(b, &QPushButton::clicked, this, [this, value] {
            Skins::setModel(value);
            refreshSkins();
        });
        modelRow->addWidget(b, 1);
        return b;
    };
    m_modelAuto = addModel(tr("Авто"), QStringLiteral("auto"));
    m_modelClassic = addModel(tr("Классическая"), QStringLiteral("classic"));
    m_modelSlim = addModel(tr("Тонкая"), QStringLiteral("slim"));
    layout->addLayout(modelRow);

    m_skinPagePreview = new Skin3D(content);
    m_skinPagePreview->setFixedHeight(340);
    m_skinPagePreview->setToolTip(tr("Крути модель мышью, двойной клик — сброс"));
    m_skinPagePreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    layout->addWidget(m_skinPagePreview);

    auto* skinActions = new QHBoxLayout;
    skinActions->setSpacing(8);
    auto* pickSkinButton = button(tr("Файл"), content, Button::Ghost, theme::Icon::Folder, true);
    pickSkinButton->setFixedHeight(36);
    connect(pickSkinButton, &QPushButton::clicked, this, &Panel::pickSkin);
    auto* applySkinButton = button(tr("Применить"), content, Button::Primary);
    applySkinButton->setFixedHeight(36);
    connect(applySkinButton, &QPushButton::clicked, this, &Panel::applySelectedSkin);
    skinActions->addWidget(pickSkinButton);
    skinActions->addWidget(applySkinButton, 1);
    layout->addLayout(skinActions);

    m_skinList = new QListWidget(content);
    m_skinList->setFont(theme::ui(13));
    m_skinList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_skinList->setFixedHeight(148);
    m_skinList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_skinList);

    layout->addWidget(divider(content));

    auto* capeHead = new QHBoxLayout;
    capeHead->setSpacing(6);
    capeHead->addWidget(textLabel(tr("Плащи"), 13, QFont::DemiBold, theme::Text, content), 1);
    auto* clearCape = button(QString(), content, Button::IconOnly, theme::Icon::Trash, true);
    clearCape->setFixedSize(34, 30);
    clearCape->setToolTip(tr("Убрать плащ"));
    connect(clearCape, &QPushButton::clicked, this, [this] {
        Skins::clearCape();
        setStatusLabel(m_skinStatus, tr("Плащ выключен."), theme::Ok);
        refreshSkins();
    });
    auto* pickCapeButton = button(tr("Файл"), content, Button::Ghost, theme::Icon::Folder, true);
    pickCapeButton->setFixedHeight(32);
    connect(pickCapeButton, &QPushButton::clicked, this, &Panel::pickCape);
    auto* applyCape = button(tr("Включить"), content, Button::Secondary);
    applyCape->setFixedHeight(32);
    connect(applyCape, &QPushButton::clicked, this, [this] {
        auto* item = m_capeList ? m_capeList->currentItem() : nullptr;
        if (!item) {
            setStatusLabel(m_skinStatus, tr("Выбери плащ в списке."), theme::Warn);
            return;
        }
        QString error;
        if (!Skins::activateCape(item->data(Qt::UserRole).toString(), &error)) {
            setStatusLabel(m_skinStatus, error, theme::Err);
            return;
        }
        setStatusLabel(m_skinStatus, tr("Плащ включён."), theme::Ok);
        refreshSkins();
    });
    capeHead->addWidget(pickCapeButton);
    capeHead->addWidget(applyCape);
    capeHead->addWidget(clearCape);
    layout->addLayout(capeHead);

    m_capeList = new QListWidget(content);
    m_capeList->setFont(theme::ui(13));
    m_capeList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_capeList->setFixedHeight(110);
    m_capeList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(m_capeList);

    m_skinStatus = new QLabel(content);
    m_skinStatus->setWordWrap(true);
    setStatusLabel(m_skinStatus, tr("Проверяю скины…"), theme::Dim);
    layout->addWidget(m_skinStatus);
    layout->addStretch(1);

    connect(m_skinList, &QListWidget::itemSelectionChanged, this, [this] {
        if (auto* item = m_skinList->currentItem())
            refreshSkinPreview(item->data(Qt::UserRole).toString());
    });

    scroll->setWidget(content);
    outer->addWidget(scroll);

    m_drawerSlide = new QPropertyAnimation(m_drawer, "geometry", this);
    m_drawerSlide->setDuration(260);
    m_drawerSlide->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_drawerSlide, &QPropertyAnimation::finished, this, [this] {
        if (!m_drawerOpen && m_drawer) {
            m_drawer->hide();
            if (m_drawerScrim)
                m_drawerScrim->hide();
        }
    });

    m_drawerFade = new QPropertyAnimation(m_scrimEffect, "opacity", this);
    m_drawerFade->setDuration(220);
    m_drawerFade->setEasingCurve(QEasingCurve::OutCubic);

    return m_drawer;
}

void Panel::layoutSkinDrawer()
{
    if (!m_drawer || !m_drawerScrim)
        return;
    constexpr int top = 48;
    constexpr int margin = 12;
    const int drawerWidth = qMin(430, qMax(330, width() - margin * 2));
    m_drawerScrim->setGeometry(0, top, width(), qMax(0, height() - top));
    m_drawerRect = QRect(width() - drawerWidth - margin, top + margin, drawerWidth,
                         qMax(0, height() - top - margin * 2));
    if (m_drawerSlide && m_drawerSlide->state() == QAbstractAnimation::Running)
        return;
    m_drawer->setGeometry(m_drawerOpen ? m_drawerRect : m_drawerRect.translated(drawerWidth + margin, 0));
}

void Panel::toggleSkinDrawer(bool open)
{
    if (!m_drawer || !m_drawerSlide)
        return;
    if (open == m_drawerOpen && m_drawerSlide->state() != QAbstractAnimation::Running) {
        if (open)
            refreshSkins();
        return;
    }

    layoutSkinDrawer();
    const QRect openRect = m_drawerRect;
    const QRect closedRect = openRect.translated(openRect.width() + 24, 0);
    m_drawerOpen = open;

    if (open) {
        refreshSkins();
        m_drawerScrim->show();
        m_drawerScrim->raise();
        m_drawer->show();
        m_drawer->raise();
    }

    if (m_shot) {
        m_drawer->setGeometry(open ? openRect : closedRect);
        if (m_scrimEffect)
            m_scrimEffect->setOpacity(open ? 1.0 : 0.0);
        if (!open) {
            m_drawer->hide();
            m_drawerScrim->hide();
        }
        return;
    }

    m_drawerSlide->stop();
    m_drawerSlide->setStartValue(m_drawer->geometry());
    m_drawerSlide->setEndValue(open ? openRect : closedRect);
    m_drawerSlide->start();

    m_drawerFade->stop();
    m_drawerFade->setStartValue(m_scrimEffect->opacity());
    m_drawerFade->setEndValue(open ? 1.0 : 0.0);
    m_drawerFade->start();
}

QString Panel::modelValue() const
{
    return Skins::model();
}

void Panel::refreshSkins()
{
    if (!m_skinList || !m_capeList)
        return;

    const QString available = Skins::availability();
    if (!available.isEmpty())
        setStatusLabel(m_skinStatus, available, theme::Warn);

    const QString model = modelValue();
    m_modelAuto->setChecked(model == QLatin1String("auto"));
    m_modelClassic->setChecked(model == QLatin1String("classic"));
    m_modelSlim->setChecked(model == QLatin1String("slim"));

    m_skinList->clear();
    QListWidgetItem* activeSkinItem = nullptr;
    for (const auto& entry : Skins::entries(false)) {
        auto* item = new QListWidgetItem((entry.active ? QStringLiteral("●  ") : QStringLiteral("     ")) + entry.name,
                                         m_skinList);
        item->setData(Qt::UserRole, entry.path);
        item->setToolTip(entry.size + QChar(10) + entry.path);
        if (entry.active)
            activeSkinItem = item;
    }
    if (activeSkinItem)
        m_skinList->setCurrentItem(activeSkinItem);

    m_capeList->clear();
    QListWidgetItem* activeCapeItem = nullptr;
    for (const auto& entry : Skins::entries(true)) {
        auto* item = new QListWidgetItem((entry.active ? QStringLiteral("●  ") : QStringLiteral("     ")) + entry.name,
                                         m_capeList);
        item->setData(Qt::UserRole, entry.path);
        item->setToolTip(entry.size + QChar(10) + entry.path);
        if (entry.active)
            activeCapeItem = item;
    }
    if (activeCapeItem)
        m_capeList->setCurrentItem(activeCapeItem);

    const QString current = Skins::currentSkin();
    refreshSkinPreview(current);

    if (available.isEmpty())
        setStatusLabel(m_skinStatus, tr("Скины готовы: изменения видны в игре без перезапуска лаунчера."), theme::Ok);
}

void Panel::refreshSkinPreview(const QString& path)
{
    if (!m_skinPreview)
        return;

    QImageReader reader(path);
    const QImage image = reader.read();
    const bool slim = modelValue() == QLatin1String("slim") ||
                      (modelValue() == QLatin1String("auto") && Skins::detectSlim(image));
    m_skinPreview->setSlim(slim);
    m_skinPreview->setSkin(image);

    const QString capePath = Skins::currentCape();
    m_skinPreview->setCape(capePath.isEmpty() ? QImage() : QImage(capePath));
    if (m_skinPagePreview) {
        m_skinPagePreview->setSlim(slim);
        m_skinPagePreview->setSkin(image);
        m_skinPagePreview->setCape(capePath.isEmpty() ? QImage() : QImage(capePath));
    }
}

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
QWidget* Panel::buildAbout()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("О лаунчере"), QString()));

    auto* head = new Card(Card::Flat, content);
    auto* headRow = new QHBoxLayout(head);
    headRow->setContentsMargins(24, 22, 24, 22);
    headRow->setSpacing(18);

    auto* logo = new QLabel(head);
    logo->setPixmap(QPixmap(QStringLiteral(":/berry/app-icon.png"))
                        .scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    logo->setFixedSize(64, 64);
    headRow->addWidget(logo, 0, Qt::AlignVCenter);

    auto* text = new QVBoxLayout;
    text->setSpacing(4);
    text->addWidget(textLabel(QStringLiteral("BerryTrip"), 20, QFont::DemiBold, theme::Text, head));
    text->addWidget(textLabel(tr("Версия %1").arg(Config::version()), 12, QFont::Normal, theme::Dim, head));
    headRow->addLayout(text, 1);
    layout->addWidget(head);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* links = new Card(Card::Flat, content);
    auto* linksLayout = new QVBoxLayout(links);
    linksLayout->setContentsMargins(20, 18, 20, 18);
    linksLayout->setSpacing(4);
    linksLayout->addWidget(sectionTitle(tr("Ссылки"), links));
    linksLayout->addSpacing(8);

    const auto addLink = [&](theme::Icon icon, const QString& text, const QString& url) {
        auto* b = button(text, links, Button::Ghost, icon, true);
        b->setFixedHeight(38);
        connect(b, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        linksLayout->addWidget(b);
    };
    addLink(theme::Icon::Telegram, tr("Канал"), QString::fromLatin1(ChannelUrl));
    addLink(theme::Icon::Telegram, tr("Чат"), QString::fromLatin1(ChatUrl));
    addLink(theme::Icon::Globe, tr("Сайт"), QString::fromLatin1(SiteUrl));
    addLink(theme::Icon::External, tr("Исходники (GPL-3.0)"), QString::fromLatin1(SourcesUrl));
    addLink(theme::Icon::External, tr("Prism Launcher — оригинал"), QString::fromLatin1(UpstreamUrl));
    links->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    columns->addWidget(links, 1, Qt::AlignTop);

    auto* right = new QVBoxLayout;
    right->setSpacing(16);

    auto* updateCard = new Card(Card::Flat, content);
    auto* updateLayout = new QVBoxLayout(updateCard);
    updateLayout->setContentsMargins(20, 18, 20, 18);
    updateLayout->setSpacing(10);
    updateLayout->addWidget(sectionTitle(tr("Обновление"), updateCard));
    auto* check = button(tr("Проверить обновление"), updateCard, Button::Primary, theme::Icon::Refresh, true);
    check->setFixedHeight(38);
    connect(check, &QPushButton::clicked, this, &Panel::checkUpdates);
    updateLayout->addWidget(check, 0, Qt::AlignLeft);
    m_aboutUpdate = button(tr("Скачать обновление"), updateCard, Button::Secondary, theme::Icon::Download, true);
    m_aboutUpdate->setFixedHeight(36);
    m_aboutUpdate->hide();
    connect(m_aboutUpdate, &QPushButton::clicked, this, &Panel::installUpdate);
    updateLayout->addWidget(m_aboutUpdate, 0, Qt::AlignLeft);
    m_autoUpdate = new QCheckBox(tr("Обновляться автоматически"), updateCard);
    m_autoUpdate->setChecked(autoUpdateWanted());
    m_autoUpdate->setToolTip(tr("Лаунчер сам проверяет и скачивает обновление в фоне. "
                               "Установка — по кнопке, игра при этом не прерывается."));
    connect(m_autoUpdate, &QCheckBox::toggled, this, [this](bool on) {
        if (m_instance && m_instance->settings())
            m_instance->settings()->set(QStringLiteral("BerryAutoUpdate"), on);
        if (on && m_updateCanAuto && !m_updateReady && m_updater && !m_updater->isDownloading()) {
            if (m_aboutStatus)
                m_aboutStatus->setText(tr("Скачиваю обновление в фоне…"));
            m_updater->download();
        }
    });
    updateLayout->addWidget(m_autoUpdate, 0, Qt::AlignLeft);
    m_aboutStatus = textLabel(QString(), 12, QFont::Normal, theme::Dim, updateCard);
    updateLayout->addWidget(m_aboutStatus);
    right->addWidget(updateCard);

    auto* legal = new Card(Card::Flat, content);
    auto* legalLayout = new QVBoxLayout(legal);
    legalLayout->setContentsMargins(20, 18, 20, 18);
    legalLayout->setSpacing(8);
    legalLayout->addWidget(sectionTitle(tr("Лицензия"), legal));
    legalLayout->addWidget(textLabel(
        tr("GNU GPL v3. Исходный код: github.com/evilvalue/prism-berry, ветка berry, тег v%1 — он "
           "соответствует полученному файлу. © 2022-2026 Prism Launcher Contributors, © 2021-2022 PolyMC "
           "Contributors, © 2012-2021 MultiMC Contributors, © 2026 BerryTrip.\n\n"
           "Minecraft — торговая марка Mojang Studios. Проект не связан с Mojang и Microsoft.")
            .arg(Config::version()),
        12, QFont::Normal, theme::Dim, legal));
    right->addWidget(legal);
    right->addStretch(1);

    columns->addLayout(right, 1);
    layout->addLayout(columns);
    layout->addStretch(1);

    return page(content);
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
void Panel::refreshAuth()
{
    const auto state = m_auth->tokenState();
    const bool pending = m_auth->pending();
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

    // These lines describe the token already on disk. While a fresh login is
    // waiting for Start they would replace "Ждём Start в Telegram…" with a red
    // warning about the previous session, so stay quiet until the attempt ends.
    if (!pending) {
        if (state == TelegramAuth::TokenState::Expired)
            setStatusLabel(m_authStatus, tr("Сессия истекла — войди снова."), theme::Warn);
        else if (state == TelegramAuth::TokenState::OtherNick)
            setStatusLabel(m_authStatus, tr("Токен выдан другому нику."), theme::Err);
        else if (state == TelegramAuth::TokenState::Broken)
            setStatusLabel(m_authStatus, tr("Файл токена повреждён — войди снова."), theme::Err);
    }

    refreshLaunch();
}

void Panel::onAuthClicked()
{
    if (m_auth->pending()) {
        if (m_auth->openPendingLink())
            setStatusLabel(m_authStatus, tr("Открываю Telegram — нажми Start в боте."), theme::Muted);
        else
            setStatusLabel(m_authStatus, tr("Не удалось открыть Telegram — скопируй ссылку кнопкой ниже."),
                           theme::Warn);
        return;
    }

    const QString nick = m_nick->text().trimmed();
    if (nick.isEmpty()) {
        setStatusLabel(m_authStatus, tr("Введи ник — 3–16 символов, латиница, цифры и _."), theme::Warn);
        return;
    }

    setStatusLabel(m_authStatus, tr("Запрашиваю ссылку у сервера…"), theme::Muted);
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
    m_play->setText(running ? tr("Запущено") : tr("Играть"));
    m_play->setEnabled(!running && ready);
    if (m_join)
        m_join->setEnabled(!running && ready && !m_servers.isEmpty());

    if (!m_chip)
        return;
    if (running)
        setPill(m_chip, tr("Игра запущена"), ToneAccent);
    else if (ready)
        setPill(m_chip, tr("Готово к игре"), ToneOk);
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
    // Same lookup as the publish page: the developer module is installed
    // separately, so it is looked for next to the launcher and its data.
    return berry::findDevToolsDir(APPLICATION->dataRoot(), QCoreApplication::applicationDirPath(),
                                  berry::devToolsOverrideDir());
}

QString Panel::envValue(const QString& dir, const QString& key) const
{
    QFile file(QDir(dir).filePath(QStringLiteral(".env")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const int equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0 || line.left(equals).trimmed() != key)
            continue;
        QString value = line.mid(equals + 1).trimmed();
        if (value.size() >= 2 && (value.front() == QLatin1Char('"') || value.front() == QLatin1Char('\'')) &&
            value.front() == value.back())
            value = value.mid(1, value.size() - 2);
        return value;
    }
    return QString();
}

void Panel::openEditor()
{
    if (!m_instance) {
        if (m_devStatus)
            m_devStatus->setText(tr("Сборка ещё не готова."));
        return;
    }
    if (m_instance->isRunning() && m_devStatus)
        m_devStatus->setText(tr("Minecraft запущен: файлы, которые держит игра, не сохранятся."));

    // Full Edit Instance (version, modpack, mods, resource packs, worlds,
    // servers, settings, logs) with the publishing page on top of it. The
    // editor never depends on the developer module: the publish page checks the
    // pack checkout itself and explains what is missing on its own screen.
    auto* window = new InstanceWindow(m_instance);
    if (window->width() < 1000 || window->height() < 640)
        window->resize(1120, 760);
}

void Panel::openDevConsole()
{
    const QString dir = devToolsDir();
    if (dir.isEmpty()) {
        if (m_devStatus)
            m_devStatus->setText(tr("Модуль разработчика не установлен: нет push.ps1 рядом с лаунчером."));
        return;
    }

    DevConsole console(dir, envValue(dir, QStringLiteral("PACKWIZ_DIR")), this);
    console.exec();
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
    // notice() paints the label orange; a fresh attempt is a normal status.
    m_status->setStyleSheet(QString());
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
            m_statusBase = tr("Обновление: %1 (%2/%3)").arg(QFileInfo(file).fileName()).arg(done).arg(total);
            m_status->setText(m_statusBase);
        });
        connect(m_sync, &PackSync::finished, this, [this](bool ok, const QString& error) {
            m_progress->hide();
            m_retry->setVisible(!ok);
            if (!ok) {
                // The site is unreachable but the pack is already installed:
                // a temporary outage must not lock the player out of the game.
                if (m_sync && m_sync->indexUnreachable() && m_sync->hasInstalledState()) {
                    m_syncFinished = true;
                    m_status->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Warn.name()));
                    m_status->setText(tr("Сайт сборки недоступен — запускаю установленную версию."));
                    Tweaks::applyAll();
                    rebuildModSwitches();
                    installMissingOptionalMods();
                    refreshLaunch();
                    refreshDiagnostics();
                    return;
                }
                // Never let the player start the game on a half-updated pack.
                m_syncFinished = false;
                m_status->setText(tr("Не удалось обновить: %1").arg(error));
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
                // The sync may have brought a new berry-clients.json: pick up
                // added and removed optional mods without a restart.
                rebuildModSwitches();
                if (m_packs)
                    m_packs->setChecked(Tweaks::packsEnabled());
                if (m_shaders)
                    m_shaders->setChecked(Tweaks::shadersEnabled());
                m_syncFinished = true;
                m_status->setStyleSheet(QString());
                m_status->setText(tr("Сборка готова"));
                installMissingOptionalMods();
                refreshLaunch();
                refreshDiagnostics();
                refreshSkins();
            });
        });
    }

    m_progress->setMaximum(0);
    m_progress->setValue(0);
    m_progress->show();
    m_retry->hide();
    m_statusBase = tr("Проверка файлов сборки…");
    m_status->setText(m_statusBase);
    m_sync->start();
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
        if (!mod.downloadable() || !Tweaks::modEnabled(mod) || Tweaks::modPresent(mod))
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
            Tweaks::setModEnabled(missing, false);
            if (m_settingsStatus)
                m_settingsStatus->setText(tr("%1: %2").arg(missing.label, error));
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
    const QVector<Tweaks::Mod> mods = Tweaks::mods();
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
        java.isEmpty() ? tr("автоматически") : QDir::toNativeSeparators(java),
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

    Tweaks::applyAll();
    // Plain launch: the player lands in the main menu, not on the server.
    if (!APPLICATION->launch(m_instance, LaunchMode::Normal))
        notice(tr("Запуск не удался — проверь аккаунт и Java."));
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
    auto target = std::make_shared<MinecraftTarget>(MinecraftTarget::parse(m_servers.at(index).address(), false));
    if (!APPLICATION->launch(m_instance, LaunchMode::Normal, target))
        notice(tr("Запуск не удался — проверь аккаунт и Java."));
}
void Panel::pickSkin()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Выбери скин"), QString(),
                                                      tr("Изображения (*.png *.gif)"), nullptr,
                                                      QFileDialog::DontUseNativeDialog);
    if (file.isEmpty())
        return;

    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();
    QString error;
    if (!Skins::applySkin(file, nick, modelValue(), &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    m_pickedSkin = file;
    setStatusLabel(m_skinStatus, tr("Скин установлен: %1").arg(QFileInfo(file).fileName()), theme::Ok);
    refreshSkins();
}

void Panel::applySelectedSkin()
{
    auto* item = m_skinList ? m_skinList->currentItem() : nullptr;
    if (!item) {
        setStatusLabel(m_skinStatus, tr("Выбери скин в списке или нажми «Выбрать файл»."), theme::Warn);
        return;
    }

    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();
    QString error;
    if (!Skins::activateSkin(item->data(Qt::UserRole).toString(), nick, modelValue(), &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    setStatusLabel(m_skinStatus, tr("Скин включён: %1").arg(item->text().mid(3)), theme::Ok);
    refreshSkins();
}

void Panel::pickCape()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Выбери плащ"), QString(),
                                                      tr("Изображения (*.png *.gif)"), nullptr,
                                                      QFileDialog::DontUseNativeDialog);
    if (file.isEmpty())
        return;
    QString error;
    if (!Skins::applyCape(file, &error)) {
        setStatusLabel(m_skinStatus, error, theme::Err);
        return;
    }
    setStatusLabel(m_skinStatus, tr("Плащ установлен: %1").arg(QFileInfo(file).fileName()), theme::Ok);
    refreshSkins();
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
    m_status->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Warn.name()));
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
        QTimer::singleShot(1200, panel, [panel, dir] {
            panel->capturePages(dir);
            qApp->quit();
        });
    }
    if (qEnvironmentVariableIsSet("BERRY_PUBLISH_SHOT")) {
        const QString dir = qEnvironmentVariable("BERRY_PUBLISH_SHOT");
        QTimer::singleShot(1500, panel, [panel, dir] {
            panel->capturePublish(dir);
            qApp->quit();
        });
    }
    if (qEnvironmentVariableIsSet("BERRY_CONSOLE_SHOT")) {
        const QString dir = qEnvironmentVariable("BERRY_CONSOLE_SHOT");
        QTimer::singleShot(1500, panel, [panel, dir] {
            panel->captureDevConsole(dir);
            qApp->quit();
        });
    }
}

}  // namespace berry
