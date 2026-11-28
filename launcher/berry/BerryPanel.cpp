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
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QGridLayout>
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
#include <QProgressDialog>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStorageInfo>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QWizard>
#include <QtConcurrent>

#include <functional>

#include "Application.h"
#include "LaunchMode.h"
#include "berry/BerryAuth.h"
#include "berry/BerryConfig.h"
#include "berry/BerryInstance.h"
#include "berry/BerryPackSync.h"
#include "berry/BerryPing.h"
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
#include <QAbstractNativeEventFilter>
#endif

namespace berry {

namespace {

constexpr auto SiteUrl = "https://evilvalue.github.io/berry/";
constexpr auto TelegramUrl = "https://t.me/killberriesbot";
constexpr auto ReleasesUrl = "https://github.com/evilvalue/prism-berry/releases/latest";
constexpr auto SourcesUrl = "https://github.com/evilvalue/prism-berry";
constexpr auto UpstreamUrl = "https://github.com/PrismLauncher/PrismLauncher";
constexpr auto PackLine = "Minecraft 1.21.1 · NeoForge 21.1.267";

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

/// Drags the frameless window from the title strip; double-click toggles maximize.
class TitleDragFilter : public QObject {
   public:
    explicit TitleDragFilter(Panel* panel, QObject* parent = nullptr) : QObject(parent), m_panel(panel) {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* e = static_cast<QMouseEvent*>(event);
            if (e->button() == Qt::LeftButton) {
                auto* window = m_panel->window();
                if (window->isMaximized())
                    window->showNormal();
                m_drag = e->globalPosition().toPoint() - window->pos();
                m_down = true;
            }
        } else if (event->type() == QEvent::MouseMove && m_down) {
            auto* e = static_cast<QMouseEvent*>(event);
            m_panel->window()->move(e->globalPosition().toPoint() - m_drag);
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            m_down = false;
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            auto* w = m_panel->window();
            if (w->isMaximized()) w->showNormal(); else w->showMaximized();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    Panel* m_panel;
    QPoint m_drag;
    bool m_down = false;
};

class PopupFilter : public QObject {
   public:
    PopupFilter(Panel* panel, QObject* parent) : QObject(parent), m_panel(panel) {}

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show) {
            if (auto* box = qobject_cast<QMessageBox*>(watched)) {
                m_panel->notice(box->text().isEmpty() ? box->windowTitle() : box->text());
                box->hide();
                return true;
            }
            if (qobject_cast<QProgressDialog*>(watched) || qobject_cast<QWizard*>(watched)) {
                static_cast<QWidget*>(watched)->hide();
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

   private:
    Panel* m_panel;
};

#ifdef Q_OS_WIN
/// Qt's frameless windows have no resize border. This keeps the native thick
/// frame in place and answers the window edges, so the frame still sizes like
/// a normal window.
class FramelessResizeFilter : public QAbstractNativeEventFilter {
   public:
    explicit FramelessResizeFilter(QWidget* window) : m_window(window) {}

    ~FramelessResizeFilter() override
    {
        if (qApp)
            qApp->removeNativeEventFilter(this);
    }

    static void ensureResizeFrame(HWND hwnd)
    {
        const LONG_PTR style = ::GetWindowLongPtr(hwnd, GWL_STYLE);
        if (style & WS_THICKFRAME)
            return;
        ::SetWindowLongPtr(hwnd, GWL_STYLE, style | WS_THICKFRAME);
        ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override
    {
        if (eventType != QByteArrayLiteral("windows_generic_MSG"))
            return false;
        auto* msg = static_cast<MSG*>(message);
        if (msg->message != WM_NCHITTEST)
            return false;

        const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
        if (!hwnd || msg->hwnd != hwnd || ::IsZoomed(hwnd) || ::IsIconic(hwnd))
            return false;

        ensureResizeFrame(hwnd);

        const POINT point{ GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam) };
        RECT rect{};
        if (!::GetWindowRect(hwnd, &rect))
            return false;

        constexpr int Border = 6;
        const bool left = point.x >= rect.left && point.x < rect.left + Border;
        const bool right = point.x <= rect.right && point.x > rect.right - Border;
        const bool top = point.y >= rect.top && point.y < rect.top + Border;
        const bool bottom = point.y <= rect.bottom && point.y > rect.bottom - Border;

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
        else
            return false;
        return true;
    }

   private:
    QWidget* m_window;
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
        const bool hovered = underMouse() && enabled;
        const bool pressed = isDown() && enabled;
        const bool checked = isCheckable() && isChecked();

        QColor fill;
        QColor border = Qt::transparent;
        QColor label = theme::Text;
        int radius = theme::RadiusSmall;

        switch (m_variant) {
            case Primary:
                fill = pressed ? theme::AccentDeep : (hovered ? theme::AccentHi : theme::Accent);
                label = theme::OnAccent;
                radius = theme::Radius;
                break;
            case Secondary:
                fill = pressed ? theme::Input : (hovered ? theme::CardHi : theme::Card);
                border = hovered ? theme::LineStrong : theme::Line;
                break;
            case Ghost:
                fill = (hovered || pressed) ? theme::CardHi : Qt::transparent;
                label = hovered ? theme::Text : theme::Muted;
                break;
            case GhostDanger:
                fill = (hovered || pressed) ? tint(theme::Err, 32) : Qt::transparent;
                label = hovered ? theme::Err : theme::Muted;
                break;
            case Segment:
                fill = checked ? theme::mix(theme::Card, theme::Accent, 22) : theme::Input;
                border = checked ? theme::mix(theme::Line, theme::Accent, 55) : theme::Line;
                label = checked ? theme::AccentHi : (hovered ? theme::Text : theme::Muted);
                break;
            case IconOnly:
                fill = (hovered || pressed) ? theme::CardHi : Qt::transparent;
                label = hovered ? theme::Text : theme::Muted;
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
    Variant m_variant;
    theme::Icon m_icon = theme::Icon::Info;
    bool m_hasIcon = false;
    bool m_center = true;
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

        const bool on = isChecked();
        const bool hovered = underMouse() && isEnabled();
        const QRectF track(0.5, (height() - 20) / 2.0, 36, 20);

        QColor trackColor = on ? theme::Accent : theme::mix(theme::Input, theme::Text, hovered ? 26 : 18);
        QColor border = on ? theme::Accent : theme::Line;
        if (!isEnabled()) {
            trackColor = theme::Input;
            border = theme::Line;
        }

        painter.setPen(QPen(border, 1));
        painter.setBrush(trackColor);
        painter.drawRoundedRect(track, 10, 10);

        const qreal knobX = on ? track.right() - 10 : track.left() + 10;
        painter.setPen(Qt::NoPen);
        painter.setBrush(isEnabled() ? (on ? QColor(Qt::white) : theme::Muted) : theme::Dim);
        painter.drawEllipse(QPointF(knobX, track.center().y()), 6.5, 6.5);

        painter.setFont(font());
        painter.setPen(isEnabled() ? (hovered ? theme::Text : theme::Muted) : theme::Dim);
        painter.drawText(QRectF(48, 0, width() - 48, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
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
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const bool active = isChecked();
        const bool hovered = underMouse();

        if (active || hovered) {
            const QRectF area = QRectF(rect()).adjusted(0, 1, 0, -1);
            painter.setPen(Qt::NoPen);
            painter.setBrush(active ? theme::mix(theme::Sidebar, theme::Accent, 20)
                                    : theme::mix(theme::Sidebar, QColor(Qt::white), 4));
            painter.drawRoundedRect(area, theme::RadiusSmall, theme::RadiusSmall);
        }
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme::Accent);
            painter.drawRoundedRect(QRectF(0, 11, 3, 18), 1.5, 1.5);
        }

        const QColor iconColor = active ? theme::AccentHi : (hovered ? theme::Muted : theme::Dim);
        theme::paintIcon(painter, m_icon, QRectF(16, (height() - 18) / 2.0, 18, 18), iconColor, 1.6);

        painter.setFont(font());
        painter.setPen(active ? theme::Text : (hovered ? theme::Text : theme::Muted));
        painter.drawText(QRectF(44, 0, width() - 54, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

   private:
    theme::Icon m_icon;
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
    m_ping = new ServerPing(this);
    m_updater = new Updater(this);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // -------------------------------------------------------------- title bar
    auto* top = new QFrame(this);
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
    top->installEventFilter(new TitleDragFilter(this));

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
        { tr("Главная"), theme::Icon::Home },       { tr("Аккаунт"), theme::Icon::User },
        { tr("Скины"), theme::Icon::Shirt },        { tr("Настройки"), theme::Icon::Sliders },
        { tr("Диагностика"), theme::Icon::Pulse },  { tr("О лаунчере"), theme::Icon::Info },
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
    connect(accountOpen, &QPushButton::clicked, this, [this] { goToPage(1); });
    accountLayout->addWidget(accountOpen, 0, Qt::AlignVCenter);

    sideLayout->addWidget(accountCard);

    // ---------------------------------------------------------------- content
    auto* content = new QWidget(body);
    content->setStyleSheet(QStringLiteral("background:#0B0E14;"));
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);

    m_pages->addWidget(buildHome());
    m_pages->addWidget(buildAccount());
    m_pages->addWidget(buildSkins());
    m_pages->addWidget(buildSettings());
    m_pages->addWidget(buildDiagnostics());
    m_pages->addWidget(buildAbout());
    m_pages->setCurrentIndex(0);

    connect(m_nav, &QButtonGroup::idClicked, this, &Panel::goToPage);

    contentLayout->addWidget(m_pages, 1);

    bodyRow->addWidget(sidebar, 0);
    bodyRow->addWidget(content, 1);
    root->addWidget(body, 1);

    // ------------------------------------------------------------------ state
    if (m_shot) {
        setPill(m_chip, tr("Готово к игре"), ToneOk);
        m_motd->setText(tr("Выживание с модами"));
        m_players->setText(QStringLiteral("3 / 20"));
        m_pingLabel->setText(QStringLiteral("34 мс"));
        m_status->setText(tr("Сборка готова"));
        m_play->setEnabled(true);
        m_homeAccount->setText(QStringLiteral("Steve"));
        m_homeAccountNote->setText(tr("вход выполнен"));
        m_progress->hide();
        m_retry->hide();
        setStatusLabel(m_authStatus, tr("Вход выполнен. Ник в вайтлисте."), theme::Ok);
        setStatusLabel(m_skinStatus, tr("Quick Skin готов: изменения видны игре сразу."), theme::Ok);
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
    for (int i = 0; i < Tweaks::mods().size(); ++i)
        m_modChecks.at(i)->setChecked(Tweaks::modEnabled(Tweaks::mods().at(i)));
    m_packs->setChecked(Tweaks::packsEnabled());
    m_shaders->setChecked(Tweaks::shadersEnabled());
    m_loading = false;

    connect(m_instance, &BaseInstance::runningStatusChanged, this, [this] {
        refreshLaunch();
        if (!m_instance->isRunning()) {
            // The game holds mod jars and configs open; the update could not
            // write them while it was running.
            if (!m_syncFinished)
                startSync();
            tryAutoInstall();
        }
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

    connect(m_ping, &ServerPing::finished, this, [this](const ServerPing::Status& status) {
        if (status.ok) {
            m_motd->setText(status.motd.isEmpty() ? tr("Без описания") : status.motd);
            m_players->setText(status.max > 0 ? QStringLiteral("%1 / %2").arg(status.online).arg(status.max)
                                              : QString::number(status.online));
            m_pingLabel->setText(QStringLiteral("%1 мс").arg(status.ping));
            m_pingLabel->setStyleSheet(QStringLiteral("color:%1;")
                                           .arg(status.ping < 120 ? theme::Ok.name()
                                                : status.ping < 300 ? theme::Warn.name()
                                                                    : theme::Err.name()));
        } else {
            m_motd->setText(tr("Сервер недоступен"));
            m_players->setText(QStringLiteral("—"));
            m_pingLabel->setText(QStringLiteral("—"));
            m_pingLabel->setToolTip(status.error);
            m_pingLabel->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Err.name()));
        }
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
        if (m_updateBanner)
            m_updateBanner->hide();
        if (m_aboutUpdate)
            m_aboutUpdate->hide();
        m_updateReady = false;
        m_autoInstallPending = false;
        if (m_aboutStatus) {
            m_aboutStatus->setText(tr("Установлена последняя версия: %1").arg(version));
            m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Ok.name()));
        }
    });
    connect(m_updater, &Updater::available, this,
            [this](const QString& version, const QString&, const QUrl& releasePage, const QUrl& installerUrl,
                   const QString&, qint64) {
                m_updateVersion = version;
                m_updatePageUrl = releasePage.toString();
                m_updateCanAuto = !installerUrl.isEmpty();
                m_updateReady = false;
                m_autoInstallPending = m_updateCanAuto;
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
                    m_aboutStatus->setText(tr("Доступна версия %1 — скачиваю автоматически.").arg(version));
                    m_aboutStatus->setStyleSheet(QStringLiteral("color:%1;").arg(theme::AccentHi.name()));
                }
                if (m_updateCanAuto)
                    m_updater->download();
            });
    connect(m_updater, &Updater::checkFailed, this, [this](const QString& error) {
        m_autoInstallPending = false;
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
        m_autoInstallPending = true;
        if (m_updateBanner) {
            m_updateBanner->show();
            m_updateText->setText(tr("Обновление %1 загружено и проверено. Установлю автоматически…")
                                      .arg(m_updateVersion));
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
            m_aboutStatus->setText(tr("Обновление %1 скачано — установлю автоматически.").arg(m_updateVersion));
        QTimer::singleShot(1500, this, &Panel::tryAutoInstall);
    });
    connect(m_updater, &Updater::failed, this, [this](const QString& error) {
        m_autoInstallPending = false;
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
}

QWidget* Panel::buildHome()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    // ------------------------------------------------------- launcher update
    m_updateBanner = new Card(Card::Accent, content);
    auto* bannerLayout = new QVBoxLayout(m_updateBanner);
    bannerLayout->setContentsMargins(18, 14, 18, 14);
    bannerLayout->setSpacing(10);
    auto* bannerHead = new QHBoxLayout;
    bannerHead->setSpacing(12);
    bannerHead->addWidget(iconBadge(m_updateBanner, theme::Icon::Download, theme::AccentHi), 0, Qt::AlignVCenter);
    auto* bannerText = new QVBoxLayout;
    bannerText->setSpacing(2);
    m_updateText = textLabel(tr("Доступно обновление лаунчера."), 13, QFont::Medium, theme::Text, m_updateBanner);
    bannerText->addWidget(m_updateText);
    bannerText->addWidget(textLabel(tr("Скачается и установится само."), 12, QFont::Normal, theme::Dim,
                                    m_updateBanner));
    bannerHead->addLayout(bannerText, 1);
    m_updateButton = button(tr("Скачать"), m_updateBanner, Button::Primary);
    m_updateButton->setFixedHeight(36);
    connect(m_updateButton, &QPushButton::clicked, this, &Panel::installUpdate);
    bannerHead->addWidget(m_updateButton, 0, Qt::AlignVCenter);
    bannerLayout->addLayout(bannerHead);
    m_updateProgress = new ProgressBar(m_updateBanner);
    m_updateProgress->hide();
    bannerLayout->addWidget(m_updateProgress);
    m_updateBanner->hide();
    layout->addWidget(m_updateBanner);

    // ------------------------------------------------------------ hero + skin
    // One card holds both the launch block and the skin: two separate cards of
    // different heights left a dead gap in the middle of the page.
    auto* hero = new Card(Card::Flat, content);
    auto* heroRow = new QHBoxLayout(hero);
    heroRow->setContentsMargins(26, 22, 22, 22);
    heroRow->setSpacing(24);

    auto* heroLayout = new QVBoxLayout;
    heroLayout->setSpacing(0);

    auto* heroTop = new QHBoxLayout;
    heroTop->setSpacing(10);
    m_chip = new QLabel(hero);
    setPill(m_chip, tr("Проверяю сборку"), ToneMuted);
    heroTop->addWidget(m_chip, 0, Qt::AlignVCenter);
    heroTop->addStretch(1);
    heroTop->addWidget(textLabel(PackLine, 12, QFont::Normal, theme::Dim, hero), 0, Qt::AlignVCenter);
    heroLayout->addLayout(heroTop);

    heroLayout->addSpacing(16);
    auto* heroTitle = textLabel(tr("BerryTrip"), 30, QFont::Bold, theme::Text, hero);
    heroTitle->setWordWrap(false);
    heroLayout->addWidget(heroTitle);
    heroLayout->addSpacing(4);
    heroLayout->addWidget(body(tr("Сервер с модами, русским переводом и своей сборкой. "
                                  "Вход без Microsoft — просто нажми кнопку."),
                               hero));

    heroLayout->addSpacing(22);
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
    heroLayout->addLayout(playRow);

    m_progress = new ProgressBar(hero);
    m_progress->setMaximum(100);
    m_progress->setValue(0);
    m_progress->hide();
    heroLayout->addSpacing(14);
    heroLayout->addWidget(m_progress);
    heroLayout->addStretch(1);

    heroLayout->addSpacing(18);
    heroLayout->addWidget(divider(hero));
    heroLayout->addSpacing(16);
    auto* features = new QHBoxLayout;
    features->setSpacing(22);
    const auto feature = [&](theme::Icon icon, const QString& text) {
        auto* item = plain(new QWidget(hero));
        auto* row = new QHBoxLayout(item);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);
        auto* mark = new QLabel(item);
        mark->setFixedSize(16, 16);
        mark->setPixmap(theme::icon(icon, theme::Accent).pixmap(QSize(16, 16)));
        row->addWidget(mark, 0, Qt::AlignVCenter);
        auto* label = textLabel(text, 12, QFont::Normal, theme::Muted, item);
        label->setWordWrap(false);
        row->addWidget(label);
        return item;
    };
    features->addWidget(feature(theme::Icon::Shield, tr("Без Microsoft")));
    features->addWidget(feature(theme::Icon::Refresh, tr("Авто-обновление")));
    features->addWidget(feature(theme::Icon::Globe, tr("Русский перевод")));
    features->addStretch(1);
    heroLayout->addLayout(features);

    heroRow->addLayout(heroLayout, 1);

    auto* edge = new QFrame(hero);
    edge->setFixedWidth(1);
    edge->setStyleSheet(QStringLiteral("background:#1E2633; border:none;"));
    heroRow->addWidget(edge);

    auto* skinCard = plain(new QWidget(hero));
    skinCard->setFixedWidth(268);
    auto* skinLayout = new QVBoxLayout(skinCard);
    skinLayout->setContentsMargins(0, 0, 0, 0);
    skinLayout->setSpacing(0);

    auto* skinHead = new QHBoxLayout;
    skinHead->setSpacing(8);
    auto* skinTitle = textLabel(tr("Твой скин"), 13, QFont::DemiBold, theme::Text, skinCard);
    skinHead->addWidget(skinTitle, 0, Qt::AlignVCenter);
    skinHead->addStretch(1);
    auto* viewTag = new QLabel(QStringLiteral("3D"), skinCard);
    setPill(viewTag, QStringLiteral("3D"), ToneMuted);
    skinHead->addWidget(viewTag, 0, Qt::AlignVCenter);
    skinLayout->addLayout(skinHead);

    m_skinPreview = new Skin3D(skinCard);
    m_skinPreview->setMinimumWidth(240);
    m_skinPreview->setFixedHeight(206);
    m_skinPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    skinLayout->addWidget(m_skinPreview, 1);

    m_skinName = textLabel(tr("Скин не выбран"), 12, QFont::Normal, theme::Dim, skinCard);
    m_skinName->setAlignment(Qt::AlignHCenter);
    skinLayout->addWidget(m_skinName);
    skinLayout->addSpacing(10);
    auto* openSkins = button(tr("Все скины"), skinCard, Button::Secondary, theme::Icon::Shirt, true);
    connect(openSkins, &QPushButton::clicked, this, [this] { goToPage(2); });
    skinLayout->addWidget(openSkins);

    heroRow->addWidget(skinCard, 0);
    layout->addWidget(hero);

    // ----------------------------------------------------------- three cards
    auto* cards = new QHBoxLayout;
    cards->setSpacing(16);

    auto* server = new Card(Card::Flat, content);
    auto* serverLayout = new QVBoxLayout(server);
    serverLayout->setContentsMargins(18, 16, 18, 16);
    serverLayout->setSpacing(8);

    auto* serverHead = new QHBoxLayout;
    serverHead->setSpacing(10);
    serverHead->addWidget(textLabel(tr("Сервер"), 13, QFont::DemiBold, theme::Text, server), 0, Qt::AlignVCenter);
    serverHead->addStretch(1);
    m_pingLabel = new QLabel(QStringLiteral("—"), server);
    m_pingLabel->setFont(theme::ui(12, QFont::Medium));
    m_pingLabel->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Dim.name()));
    serverHead->addWidget(m_pingLabel, 0, Qt::AlignVCenter);
    serverLayout->addLayout(serverHead);

    m_motd = textLabel(tr("Проверяю сервер…"), 14, QFont::Medium, theme::Text, server);
    m_motd->setWordWrap(true);
    serverLayout->addWidget(m_motd);

    auto* serverMeta = new QHBoxLayout;
    serverMeta->setSpacing(8);
    auto* address = new QLabel(Config::serverAddress(), server);
    address->setFont(theme::ui(12));
    address->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Dim.name()));
    address->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_players = new QLabel(QStringLiteral("—"), server);
    m_players->setFont(theme::ui(12, QFont::Medium));
    m_players->setStyleSheet(QStringLiteral("color:%1;").arg(theme::Muted.name()));
    auto* dot = new QLabel(QStringLiteral("·"), server);
    dot->setStyleSheet(QStringLiteral("color:#3A4757;"));
    serverMeta->addWidget(address);
    serverMeta->addWidget(dot);
    serverMeta->addWidget(m_players);
    serverMeta->addStretch(1);
    serverLayout->addLayout(serverMeta);
    serverLayout->addStretch(1);

    auto* telegram = button(tr("Telegram"), server, Button::Ghost, theme::Icon::Telegram, true);
    telegram->setFixedHeight(32);
    connect(telegram, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(TelegramUrl)); });
    serverLayout->addWidget(telegram, 0, Qt::AlignLeft);
    cards->addWidget(server, 1);

    auto* account = new Card(Card::Flat, content);
    auto* accountLayout = new QVBoxLayout(account);
    accountLayout->setContentsMargins(18, 16, 18, 16);
    accountLayout->setSpacing(8);
    accountLayout->addWidget(textLabel(tr("Аккаунт"), 13, QFont::DemiBold, theme::Text, account));
    m_homeAccount = textLabel(tr("Вход не выполнен"), 14, QFont::Medium, theme::Text, account);
    accountLayout->addWidget(m_homeAccount);
    m_homeAccountNote = textLabel(tr("Telegram · @killberriesbot"), 12, QFont::Normal, theme::Dim, account);
    accountLayout->addWidget(m_homeAccountNote);
    accountLayout->addStretch(1);
    auto* openAccount = button(tr("Открыть"), account, Button::Ghost, theme::Icon::Chevron, true);
    openAccount->setFixedHeight(32);
    connect(openAccount, &QPushButton::clicked, this, [this] { goToPage(1); });
    accountLayout->addWidget(openAccount, 0, Qt::AlignLeft);
    cards->addWidget(account, 1);

    auto* build = new Card(Card::Flat, content);
    auto* buildLayout = new QVBoxLayout(build);
    buildLayout->setContentsMargins(18, 16, 18, 16);
    buildLayout->setSpacing(8);
    buildLayout->addWidget(textLabel(tr("Сборка"), 13, QFont::DemiBold, theme::Text, build));
    buildLayout->addWidget(textLabel(tr("%1 модов · русский перевод · шейдеры").arg(Tweaks::modCount()), 14,
                                     QFont::Medium, theme::Text, build));
    buildLayout->addWidget(textLabel(tr("Обновляется при запуске, твои конфиги не трогает."), 12, QFont::Normal,
                                     theme::Dim, build));
    buildLayout->addStretch(1);
    auto* buildRow = new QHBoxLayout;
    buildRow->setSpacing(6);
    auto* site = button(tr("Сайт"), build, Button::Ghost, theme::Icon::Globe, true);
    site->setFixedHeight(32);
    connect(site, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(SiteUrl)); });
    auto* releases = button(tr("Релизы"), build, Button::Ghost, theme::Icon::Download, true);
    releases->setFixedHeight(32);
    connect(releases, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(ReleasesUrl)); });
    buildRow->addWidget(site);
    buildRow->addWidget(releases);
    buildRow->addStretch(1);
    buildLayout->addLayout(buildRow);
    cards->addWidget(build, 1);

    layout->addLayout(cards);

    // -------------------------------------------------------------- how to
    auto* how = new Card(Card::Flat, content);
    auto* howLayout = new QVBoxLayout(how);
    howLayout->setContentsMargins(22, 18, 22, 20);
    howLayout->setSpacing(14);
    howLayout->addWidget(sectionTitle(tr("Первые шаги"), how));
    howLayout->addWidget(stepsRow(how, {
                                           { tr("Вход"), tr("Введи ник и нажми Start в Telegram-боте.") },
                                           { tr("Сборка"), tr("Скачается сама — качать моды вручную не нужно.") },
                                           { tr("Игра"), tr("Нажми «Играть»: сервер уже подставлен.") },
                                       }));
    layout->addWidget(how);
    layout->addStretch(1);

    return page(content);
}

QWidget* Panel::buildAccount()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(18);

    layout->addWidget(pageHeader(content, tr("Аккаунт"),
                                 tr("Вход только через Telegram-бота: ни Microsoft, ни лицензия не нужны.")));

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* loginCard = new Card(Card::Flat, content);
    auto* loginLayout = new QVBoxLayout(loginCard);
    loginLayout->setContentsMargins(24, 20, 24, 20);
    loginLayout->setSpacing(0);

    auto* loginHead = new QHBoxLayout;
    loginHead->setSpacing(12);
    loginHead->addWidget(iconBadge(loginCard, theme::Icon::Telegram, theme::Telegram), 0, Qt::AlignVCenter);
    auto* loginHeadText = new QVBoxLayout;
    loginHeadText->setSpacing(2);
    loginHeadText->addWidget(textLabel(tr("Вход через Telegram"), 15, QFont::DemiBold, theme::Text, loginCard));
    loginHeadText->addWidget(textLabel(tr("Одна кнопка Start — и ник в вайтлисте."), 12, QFont::Normal,
                                       theme::Dim, loginCard));
    loginHead->addLayout(loginHeadText, 1);
    loginLayout->addLayout(loginHead);

    loginLayout->addSpacing(20);
    loginLayout->addWidget(textLabel(tr("Ник в Minecraft"), 12, QFont::Medium, theme::Muted, loginCard));
    loginLayout->addSpacing(6);

    auto* nickRow = new QHBoxLayout;
    nickRow->setSpacing(10);
    m_nick = new QLineEdit(loginCard);
    m_nick->setPlaceholderText(tr("3–16 символов: латиница, цифры, _"));
    m_nick->setMinimumHeight(42);
    m_nick->setFont(theme::ui(14));
    nickRow->addWidget(m_nick, 1);

    auto* loginButton = button(tr("Войти"), loginCard, Button::Primary);
    loginButton->setIconPainter(theme::paintTelegram);
    loginButton->setMinimumWidth(150);
    loginButton->setFixedHeight(42);
    m_login = loginButton;
    connect(m_login, &QPushButton::clicked, this, &Panel::onAuthClicked);
    nickRow->addWidget(m_login, 0);
    loginLayout->addLayout(nickRow);

    loginLayout->addSpacing(14);
    m_authStatus = new QLabel(loginCard);
    m_authStatus->setWordWrap(true);
    m_authStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setStatusLabel(m_authStatus, tr("Введи ник и подтверди вход в боте."), theme::Dim);
    loginLayout->addWidget(m_authStatus);

    loginLayout->addSpacing(16);
    loginLayout->addWidget(divider(loginCard));
    loginLayout->addSpacing(14);

    auto* secondary = new QHBoxLayout;
    secondary->setSpacing(8);
    m_openTelegram = button(tr("Скопировать ссылку"), loginCard, Button::Ghost, theme::Icon::Copy, true);
    connect(m_openTelegram, &QPushButton::clicked, this, [this] {
        const QString link = m_auth->pendingLink();
        if (link.isEmpty()) {
            setStatusLabel(m_authStatus, tr("Ссылка ещё не получена — начни вход заново."), theme::Warn);
            return;
        }
        QApplication::clipboard()->setText(link);
        setStatusLabel(m_authStatus, tr("Ссылка скопирована — открой её в Telegram."), theme::Ok);
    });
    m_openTelegram->hide();
    m_logout = button(tr("Выйти"), loginCard, Button::GhostDanger, theme::Icon::Logout, true);
    connect(m_logout, &QPushButton::clicked, this, [this] {
        m_auth->logout();
        refreshAuth();
    });
    secondary->addWidget(m_openTelegram);
    secondary->addWidget(m_logout);
    secondary->addStretch(1);
    loginLayout->addLayout(secondary);

    auto* leftColumn = new QVBoxLayout;
    leftColumn->setSpacing(16);
    leftColumn->addWidget(loginCard);
    columns->addLayout(leftColumn, 1);

    auto* tipsColumn = new QVBoxLayout;
    tipsColumn->setSpacing(16);

    auto* tips = new Card(Card::Flat, content);
    tips->setFixedWidth(332);
    auto* tipsLayout = new QVBoxLayout(tips);
    tipsLayout->setContentsMargins(20, 18, 20, 18);
    tipsLayout->setSpacing(16);
    tipsLayout->addWidget(sectionTitle(tr("Как это работает"), tips));
    tipsLayout->addWidget(bulletRow(tips, theme::Icon::Shield, tr("Вайтлист по нику"),
                                    tr("Зайти сможет только тот, кто подтвердил вход.")));
    tipsLayout->addWidget(bulletRow(tips, theme::Icon::Key, tr("Сессия на 30 дней"),
                                    tr("Потом бот попросит новый Start.")));
    tipsLayout->addWidget(bulletRow(tips, theme::Icon::Clock, tr("Первый вход — до минуты"),
                                    tr("Сервер добавляет ник в вайтлист не сразу.")));
    tipsLayout->addStretch(1);
    tipsLayout->addWidget(divider(tips));
    tipsLayout->addWidget(textLabel(QStringLiteral("@killberriesbot"), 13, QFont::DemiBold, theme::Text, tips));
    auto* openBot = button(tr("Открыть бота"), tips, Button::Secondary, theme::Icon::Telegram, true);
    connect(openBot, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(TelegramUrl)); });
    tipsLayout->addWidget(openBot);
    tipsColumn->addWidget(tips);
    tipsColumn->addStretch(1);

    auto* steps = new Card(Card::Flat, content);
    auto* stepsLayout = new QVBoxLayout(steps);
    stepsLayout->setContentsMargins(22, 18, 22, 20);
    stepsLayout->setSpacing(14);
    stepsLayout->addWidget(sectionTitle(tr("Вход за три шага"), steps));
    stepsLayout->addWidget(stepsRow(steps, {
                                               { tr("Ник"), tr("Введи тот же ник, что и в игре.") },
                                               { tr("Telegram"), tr("Лаунчер откроет бота, нажми Start.") },
                                               { tr("Готово"), tr("Кнопка «Играть» станет активной.") },
                                           }));
    leftColumn->addWidget(steps);
    leftColumn->addStretch(1);

    columns->addLayout(tipsColumn, 0);
    layout->addLayout(columns);
    layout->addStretch(1);
    return page(content);
}

QWidget* Panel::buildSkins()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("Скины"),
                                 tr("Скин ставится прямо в библиотеку Quick Skin — в игре он появится сразу.")));

    auto* modelCard = new Card(Card::Flat, content);
    auto* modelLayout = new QHBoxLayout(modelCard);
    modelLayout->setContentsMargins(20, 14, 20, 14);
    modelLayout->setSpacing(12);
    modelLayout->addWidget(textLabel(tr("Модель"), 13, QFont::DemiBold, theme::Text, modelCard), 0,
                           Qt::AlignVCenter);
    modelLayout->addSpacing(6);

    auto* modelGroup = new QButtonGroup(modelCard);
    modelGroup->setExclusive(true);
    const auto addModel = [&](const QString& text, const QString& value) {
        auto* b = button(text, modelCard, Button::Segment);
        b->setCheckable(true);
        modelGroup->addButton(b);
        connect(b, &QPushButton::clicked, this, [this, value] {
            Skins::setModel(value);
            refreshSkins();
        });
        modelLayout->addWidget(b);
        return b;
    };
    m_modelAuto = addModel(tr("Авто"), QStringLiteral("auto"));
    m_modelClassic = addModel(tr("Классическая"), QStringLiteral("classic"));
    m_modelSlim = addModel(tr("Тонкая"), QStringLiteral("slim"));
    modelLayout->addStretch(1);
    layout->addWidget(modelCard);

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* previewCard = new Card(Card::Flat, content);
    previewCard->setFixedWidth(248);
    auto* previewLayout = new QVBoxLayout(previewCard);
    previewLayout->setContentsMargins(14, 14, 14, 14);
    previewLayout->setSpacing(8);
    previewLayout->addWidget(textLabel(tr("Предпросмотр"), 13, QFont::DemiBold, theme::Text, previewCard));
    m_skinPagePreview = new Skin3D(previewCard);
    m_skinPagePreview->setMinimumHeight(300);
    m_skinPagePreview->setToolTip(tr("Крути модель мышью, двойной клик — сброс"));
    m_skinPagePreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    previewLayout->addWidget(m_skinPagePreview, 1);
    columns->addWidget(previewCard, 0);

    auto* skinCard = new Card(Card::Flat, content);
    auto* skinLayout = new QVBoxLayout(skinCard);
    skinLayout->setContentsMargins(18, 16, 18, 16);
    skinLayout->setSpacing(10);
    auto* skinHead = new QHBoxLayout;
    skinHead->setSpacing(8);
    skinHead->addWidget(textLabel(tr("Библиотека"), 13, QFont::DemiBold, theme::Text, skinCard), 0,
                        Qt::AlignVCenter);
    skinHead->addStretch(1);
    auto* pickSkin = button(tr("Файл"), skinCard, Button::Ghost, theme::Icon::Folder, true);
    pickSkin->setFixedHeight(32);
    connect(pickSkin, &QPushButton::clicked, this, &Panel::pickSkin);
    auto* applySkin = button(tr("Применить"), skinCard, Button::Primary);
    applySkin->setFixedHeight(34);
    connect(applySkin, &QPushButton::clicked, this, &Panel::applySelectedSkin);
    skinHead->addWidget(pickSkin);
    skinHead->addWidget(applySkin);
    skinLayout->addLayout(skinHead);

    m_skinList = new QListWidget(skinCard);
    m_skinList->setFont(theme::ui(13));
    m_skinList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_skinList->setMinimumWidth(0);
    m_skinList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    skinLayout->addWidget(m_skinList, 1);
    columns->addWidget(skinCard, 3);

    auto* capeCard = new Card(Card::Flat, content);
    auto* capeLayout = new QVBoxLayout(capeCard);
    capeLayout->setContentsMargins(18, 16, 18, 16);
    capeLayout->setSpacing(10);
    capeLayout->addWidget(textLabel(tr("Плащи"), 13, QFont::DemiBold, theme::Text, capeCard));
    m_capeName = textLabel(tr("Плащ выключен"), 12, QFont::Normal, theme::Dim, capeCard);
    capeLayout->addWidget(m_capeName);

    auto* capeButtons = new QHBoxLayout;
    capeButtons->setSpacing(6);
    auto* pickCape = button(tr("Файл"), capeCard, Button::Ghost, theme::Icon::Folder, true);
    pickCape->setFixedHeight(32);
    connect(pickCape, &QPushButton::clicked, this, &Panel::pickCape);
    auto* applyCape = button(tr("Включить"), capeCard, Button::Secondary);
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
        setStatusLabel(m_skinStatus, tr("Плащ включён: %1").arg(item->text().mid(2)), theme::Ok);
        refreshSkins();
    });
    auto* clearCape = button(QString(), capeCard, Button::IconOnly, theme::Icon::Trash, true);
    clearCape->setFixedSize(34, 32);
    clearCape->setToolTip(tr("Убрать плащ"));
    connect(clearCape, &QPushButton::clicked, this, [this] {
        Skins::clearCape();
        setStatusLabel(m_skinStatus, tr("Плащ выключен."), theme::Ok);
        refreshSkins();
    });
    capeButtons->addWidget(pickCape);
    capeButtons->addWidget(applyCape);
    capeButtons->addWidget(clearCape);
    capeButtons->addStretch(1);
    capeLayout->addLayout(capeButtons);

    m_capeList = new QListWidget(capeCard);
    m_capeList->setFont(theme::ui(13));
    m_capeList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_capeList->setMinimumWidth(0);
    m_capeList->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    capeLayout->addWidget(m_capeList, 1);
    columns->addWidget(capeCard, 2);

    layout->addLayout(columns, 1);

    m_skinStatus = new QLabel(content);
    m_skinStatus->setWordWrap(true);
    setStatusLabel(m_skinStatus, tr("Quick Skin проверяется…"), theme::Dim);
    layout->addWidget(m_skinStatus);

    connect(m_skinList, &QListWidget::itemSelectionChanged, this, [this] {
        if (auto* item = m_skinList->currentItem())
            refreshSkinPreview(item->data(Qt::UserRole).toString());
    });

    return page(content);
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
    if (m_skinName)
        m_skinName->setText(current.isEmpty() ? tr("Скин не выбран") : QFileInfo(current).fileName());

    const QString cape = Skins::currentCape();
    if (m_capeName)
        m_capeName->setText(cape.isEmpty() ? tr("Плащ выключен") : tr("Активен: %1").arg(QFileInfo(cape).fileName()));

    if (available.isEmpty())
        setStatusLabel(m_skinStatus, tr("Quick Skin готов: изменения видны игре без перезапуска лаунчера."), theme::Ok);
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

    layout->addWidget(pageHeader(content, tr("Настройки"), tr("Моды, графика, память и Java. Применяется сразу.")));

    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);

    auto* left = new QVBoxLayout;
    left->setSpacing(16);

    auto* mods = new Card(Card::Flat, content);
    auto* modsLayout = new QVBoxLayout(mods);
    modsLayout->setContentsMargins(20, 18, 20, 18);
    modsLayout->setSpacing(12);
    modsLayout->addWidget(sectionTitle(tr("Моды"), mods));

    auto* modGrid = new QGridLayout;
    modGrid->setHorizontalSpacing(20);
    modGrid->setVerticalSpacing(4);
    int modIndex = 0;
    for (const Tweaks::Mod& mod : Tweaks::mods()) {
        auto* check = new Switch(mod.label, mods);
        check->setToolTip(mod.hint);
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
                        for (int i = 0; i < Tweaks::mods().size(); ++i) {
                            if (Tweaks::mods().at(i).key != mod.key)
                                continue;
                            m_loading = true;
                            m_modChecks.at(i)->setChecked(false);
                            m_loading = false;
                        }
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
        modGrid->addWidget(check, modIndex / 2, modIndex % 2);
        ++modIndex;
    }
    modsLayout->addLayout(modGrid);
    modsLayout->addWidget(textLabel(tr("Всегда включены: JourneyMap · Emotecraft · Immersive Paintings · "
                                       "Not Enough Animations"),
                                    12, QFont::Normal, theme::Dim, mods));
    left->addWidget(mods);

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
    left->addStretch(1);
    columns->addLayout(left, 1);

    auto* right = new QVBoxLayout;
    right->setSpacing(16);

    auto* memoryCard = new Card(Card::Flat, content);
    auto* memoryLayout = new QVBoxLayout(memoryCard);
    memoryLayout->setContentsMargins(20, 18, 20, 18);
    memoryLayout->setSpacing(10);
    memoryLayout->addWidget(sectionTitle(tr("Память"), memoryCard));
    memoryLayout->addWidget(textLabel(tr("Всего в компьютере %1 ГБ").arg(totalRamGb()), 12, QFont::Normal,
                                      theme::Dim, memoryCard));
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

    auto* languageCard = new Card(Card::Flat, content);
    auto* languageLayout = new QVBoxLayout(languageCard);
    languageLayout->setContentsMargins(20, 18, 20, 18);
    languageLayout->setSpacing(10);
    languageLayout->addWidget(sectionTitle(tr("Язык интерфейса"), languageCard));
    m_language = new QComboBox(languageCard);
    m_language->setMinimumHeight(40);
    m_language->setMaxVisibleItems(14);
    m_language->setCursor(Qt::PointingHandCursor);
    connect(m_language, &QComboBox::currentIndexChanged, this, [this](int) {
        if (m_loading || !m_language)
            return;
        auto* translations = APPLICATION->translations();
        const QString key = m_language->currentData().toString();
        if (key.isEmpty()) {
            APPLICATION->settings()->set(QStringLiteral("UseSystemLocale"), true);
            if (translations)
                translations->selectLanguage(QLocale::system().name());
            m_settingsStatus->setText(tr("Язык: как в системе. Применится после перезапуска."));
            return;
        }
        if (!translations)
            return;
        APPLICATION->settings()->set(QStringLiteral("UseSystemLocale"), false);
        translations->selectLanguage(key);
        translations->updateLanguage(key);
        m_settingsStatus->setText(tr("Язык сохранён. Применится после перезапуска."));
    });
    languageLayout->addWidget(m_language);
    m_languageHint = textLabel(QString(), 12, QFont::Normal, theme::Dim, languageCard);
    languageLayout->addWidget(m_languageHint);
    right->addWidget(languageCard);

    auto* actionsCard = new Card(Card::Flat, content);
    auto* actionsLayout = new QVBoxLayout(actionsCard);
    actionsLayout->setContentsMargins(20, 18, 20, 18);
    actionsLayout->setSpacing(10);
    actionsLayout->addWidget(sectionTitle(tr("Действия"), actionsCard));
    auto* apply = button(tr("Применить"), actionsCard, Button::Primary);
    apply->setFixedHeight(38);
    connect(apply, &QPushButton::clicked, this, [this] { applyTweaks(tr("Настройки")); });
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
    actionsLayout->addWidget(apply);
    actionsLayout->addWidget(reset);
    m_settingsStatus = textLabel(tr("Изменения применяются сразу."), 12, QFont::Normal, theme::Dim, actionsCard);
    actionsLayout->addWidget(m_settingsStatus);
    right->addWidget(actionsCard);
    right->addStretch(1);
    columns->addLayout(right, 1);

    layout->addLayout(columns);
    layout->addStretch(1);

    if (auto* translations = APPLICATION->translations())
        connect(translations, &QAbstractItemModel::modelReset, this, [this] { refreshLanguages(false); });
    refreshLanguages(!m_shot);

    return page(content);
}

QWidget* Panel::buildDiagnostics()
{
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(30, 26, 30, 26);
    layout->setSpacing(16);

    layout->addWidget(pageHeader(content, tr("Диагностика"),
                                 tr("Всё, что нужно, чтобы понять, почему игра не запускается.")));

    auto* status = new Card(Card::Flat, content);
    auto* statusLayout = new QVBoxLayout(status);
    statusLayout->setContentsMargins(22, 8, 22, 8);
    statusLayout->setSpacing(0);

    const QStringList keys{ tr("Лаунчер"), tr("Экземпляр"), tr("Java"), tr("Моды"),
                            tr("Сборка"), tr("Память"), tr("Диск") };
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
        const QStringList keys{ tr("Лаунчер"), tr("Экземпляр"), tr("Java"), tr("Моды"),
                                tr("Сборка"), tr("Память"), tr("Диск") };
        QStringList report;
        report << QStringLiteral("BerryTrip %1 · Minecraft 1.21.1 · NeoForge 21.1.267").arg(Config::version());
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

    layout->addWidget(pageHeader(content, tr("О лаунчере"),
                                 tr("Неофициальный форк Prism Launcher для сборки BerryTrip.")));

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
    text->addWidget(textLabel(PackLine, 12, QFont::Normal, theme::Dim, head));
    auto* chips = new QHBoxLayout;
    chips->setSpacing(8);
    chips->addWidget(textLabel(tr("Версия %1").arg(Config::version()), 12, QFont::Medium, theme::Muted, head), 0,
                     Qt::AlignVCenter);
    auto* freeChip = new QLabel(head);
    setPill(freeChip, tr("Без Microsoft"), ToneOk);
    chips->addWidget(freeChip, 0, Qt::AlignVCenter);
    chips->addStretch(1);
    text->addSpacing(4);
    text->addLayout(chips);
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
    addLink(theme::Icon::Globe, tr("Сайт сборки"), QString::fromLatin1(SiteUrl));
    addLink(theme::Icon::Telegram, tr("Telegram-бот"), QString::fromLatin1(TelegramUrl));
    addLink(theme::Icon::Download, tr("Релизы лаунчера"), QString::fromLatin1(ReleasesUrl));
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
    m_aboutStatus = textLabel(tr("Сборка обновляется сама при запуске."), 12, QFont::Normal, theme::Dim,
                              updateCard);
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
    m_pages->setCurrentIndex(index);
    if (m_nav && m_nav->button(index))
        m_nav->button(index)->setChecked(true);
    if (index == 1)
        refreshAuth();
    if (index == 2)
        refreshSkins();
    if (index == 3)
        refreshLanguages(false);
    if (index == 4)
        refreshDiagnostics();
}

void Panel::refreshAuth()
{
    const auto state = m_auth->tokenState();
    const bool pending = m_auth->pending();
    const QString nick = m_auth->tokenNick().isEmpty() ? m_auth->nick() : m_auth->tokenNick();

    if (state == TelegramAuth::TokenState::Ok) {
        m_homeAccount->setText(nick);
        m_homeAccountNote->setText(tr("вход выполнен"));
        m_login->setText(tr("Войти заново"));
        m_logout->setVisible(true);
        if (m_navAccountName)
            m_navAccountName->setText(nick);
        if (m_navAccountState)
            m_navAccountState->setText(tr("вход выполнен"));
    } else {
        m_homeAccount->setText(pending ? tr("Подтверждение…") : tr("Вход не выполнен"));
        m_homeAccountNote->setText(tr("Telegram · @killberriesbot"));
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

    if (state == TelegramAuth::TokenState::Expired)
        setStatusLabel(m_authStatus, tr("Сессия истекла — войди снова."), theme::Warn);
    else if (state == TelegramAuth::TokenState::OtherNick)
        setStatusLabel(m_authStatus, tr("Токен выдан другому нику."), theme::Err);
    else if (state == TelegramAuth::TokenState::Broken)
        setStatusLabel(m_authStatus, tr("Файл токена повреждён — войди снова."), theme::Err);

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
        return;
    }

    const bool running = m_instance->isRunning();
    m_play->setText(running ? tr("Запущено") : tr("Играть"));
    m_play->setEnabled(!running && m_syncFinished && signedIn());

    if (!m_chip)
        return;
    if (running)
        setPill(m_chip, tr("Игра запущена"), ToneAccent);
    else if (m_syncFinished && signedIn())
        setPill(m_chip, tr("Готово к игре"), ToneOk);
    else if (!signedIn())
        setPill(m_chip, tr("Нужен вход"), ToneWarn);
    else
        setPill(m_chip, tr("Обновляю сборку"), ToneMuted);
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
                m_syncFinished = true;
                m_status->setStyleSheet(QString());
                m_status->setText(tr("Сборка готова"));
                refreshLaunch();
                refreshDiagnostics();
                refreshSkins();
                if (m_autoInstallPending && m_updateReady)
                    tryAutoInstall();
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
    m_ping->query(Config::serverHost(), Config::serverPort());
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
        QStringLiteral("%1 %2 · Qt %3").arg(Config::instanceName(), Config::version(), QLatin1String(qVersion())),
        m_instance ? QStringLiteral("%1 · модов: %2").arg(Config::instanceRoot(), QString::number(Tweaks::modCount()))
                   : tr("не создан"),
        java.isEmpty() ? tr("автоматически (Prism)") : QDir::toNativeSeparators(java),
        Tweaks::summary(),
        QStringLiteral("BerryTrip · Minecraft 1.21.1 · NeoForge 21.1.267"),
        tr("%1 ГБ выделено · всего %2 ГБ").arg(memory).arg(totalRamGb()),
        tr("%1 ГБ свободно · %2").arg(humanGb(storage.bytesAvailable()), QDir::toNativeSeparators(root)),
    };

    for (int i = 0; i < m_diagValues.size() && i < values.size(); ++i)
        m_diagValues.at(i)->setText(values.at(i));
}

void Panel::checkUpdates()
{
    if (!m_updater || m_updater->isDownloading())
        return;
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
            const QString message = tr("Сначала закрой Minecraft — обновление заменит файлы лаунчера.");
            if (m_updateText)
                m_updateText->setText(message);
            if (m_aboutStatus)
                m_aboutStatus->setText(message);
            return;
        }
        m_autoInstallPending = false;
        // Stop writing pack files before the installer replaces the launcher.
        if (m_sync && m_sync->isRunning())
            m_sync->abort();
        QString error;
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

void Panel::tryAutoInstall()
{
    if (!m_autoInstallPending || !m_updateReady)
        return;

    if (m_instance && m_instance->isRunning()) {
        const QString message = tr("Обновление установится после закрытия Minecraft.");
        if (m_updateText)
            m_updateText->setText(message);
        if (m_aboutStatus)
            m_aboutStatus->setText(message);
        return;
    }

    m_autoInstallPending = false;
    installUpdate();
}

void Panel::onPlay()
{
    if (!m_instance || m_instance->isRunning())
        return;

    if (!signedIn()) {
        goToPage(1);
        setStatusLabel(m_authStatus, tr("Сначала войди через Telegram-бота."), theme::Warn);
        return;
    }

    Tweaks::applyAll();
    auto target = std::make_shared<MinecraftTarget>(MinecraftTarget::parse(Config::serverAddress(), false));
    if (!APPLICATION->launch(m_instance, LaunchMode::Normal, target))
        notice(tr("Запуск не удался — проверь аккаунт и Java."));
}

void Panel::pickSkin()
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Скин для Quick Skin"), QString(),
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
    const QString file = QFileDialog::getOpenFileName(this, tr("Плащ для Quick Skin"), QString(),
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
    repositionToast();
}

void Panel::refreshLanguages(bool allowDownload)
{
    if (!m_language || !APPLICATION)
        return;
    auto* translations = APPLICATION->translations();
    if (!translations) {
        m_language->addItem(tr("Только русский (переводы недоступны)"), QString());
        return;
    }

    // The index lives online; ask for it once, then repopulate on modelReset.
    if (allowDownload) {
        static bool asked = false;
        if (!asked) {
            asked = true;
            translations->downloadIndex();
        }
    }

    const QString current = APPLICATION->settings()->get(QStringLiteral("Language")).toString();
    const bool systemLocale = APPLICATION->settings()->get(QStringLiteral("UseSystemLocale")).toBool();

    const QSignalBlocker blocker(m_language);
    m_language->clear();
    m_language->addItem(tr("Как в системе (%1)").arg(QLocale::system().nativeLanguageName()), QString());
    for (int row = 0; row < translations->rowCount(); ++row) {
        const QModelIndex index = translations->index(row, 0);
        const QString key = translations->data(index, Qt::UserRole).toString();
        const QString name = translations->data(index, Qt::DisplayRole).toString();
        if (key.isEmpty() || name.isEmpty())
            continue;
        m_language->addItem(name, key);
    }
    const int position = m_language->findData(systemLocale ? QString() : current);
    m_language->setCurrentIndex(position >= 0 ? position : 0);

    if (m_languageHint) {
        m_languageHint->setText(translations->rowCount() <= 0
                                    ? tr("Список языков подгрузится, когда появится интернет.")
                                    : tr("Перевод скачается при выборе. Остальное — после перезапуска."));
    }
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
    FramelessResizeFilter::ensureResizeFrame(reinterpret_cast<HWND>(window->winId()));
    qApp->installNativeEventFilter(new FramelessResizeFilter(window));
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
}

}  // namespace berry
