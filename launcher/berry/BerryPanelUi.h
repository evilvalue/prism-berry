// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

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

#include "berry/BerryTheme.h"

namespace berry {

/// The launcher's own widget kit. Prism's chrome is hidden, so every
/// screen is built from these controls; they are shared by the screens
/// in BerryPanel*.cpp, which is why they live here instead of in one
/// translation unit.
inline namespace panelui {

inline constexpr auto SiteUrl = "https://evilvalue.github.io/berry/";
inline constexpr auto ChannelUrl = "https://t.me/killberries";
inline constexpr auto ChatUrl = "https://t.me/BerryTripChat";
inline constexpr auto SourcesUrl = "https://github.com/evilvalue/prism-berry";
inline constexpr auto UpstreamUrl = "https://github.com/PrismLauncher/PrismLauncher";

// ---------------------------------------------------------------- UI widgets

inline QColor tint(const QColor& color, int alpha)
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
inline QLabel* textLabel(const QString& text, int pixelSize, int weight, const QColor& color, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setFont(theme::ui(pixelSize, weight));
    label->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(color.name()));
    label->setWordWrap(true);
    return label;
}

inline QLabel* title(const QString& text, QWidget* parent)
{
    auto* label = textLabel(text, 24, QFont::DemiBold, theme::Text, parent);
    label->setWordWrap(false);
    return label;
}

inline QLabel* sectionTitle(const QString& text, QWidget* parent)
{
    return textLabel(text, 15, QFont::DemiBold, theme::Text, parent);
}

inline QLabel* body(const QString& text, QWidget* parent)
{
    return textLabel(text, 13, QFont::Normal, theme::Muted, parent);
}

inline QLabel* caption(const QString& text, QWidget* parent)
{
    return textLabel(text, 12, QFont::Normal, theme::Dim, parent);
}

inline QFrame* divider(QWidget* parent)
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

inline const Tone ToneOk{ theme::Ok, theme::Ok, 34 };
inline const Tone ToneWarn{ theme::Warn, theme::Warn, 34 };
inline const Tone ToneAccent{ theme::AccentHi, theme::Accent, 40 };
inline const Tone ToneMuted{ theme::Muted, QColor(Qt::white), 12 };
inline const Tone ToneErr{ theme::Err, theme::Err, 34 };

inline void setPill(QLabel* label, const QString& text, const Tone& tone)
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

inline void setStatusLabel(QLabel* label, const QString& text, const QColor& color)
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

inline Button* button(const QString& text, QWidget* parent, Button::Variant variant = Button::Secondary,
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
inline QWidget* plain(QWidget* widget)
{
    widget->setAttribute(Qt::WA_StyledBackground, false);
    widget->setAutoFillBackground(false);
    widget->setStyleSheet(QStringLiteral("background: transparent;"));
    return widget;
}

/// Icon + text line used by the tips and instruction cards.
inline QWidget* bulletRow(QWidget* parent, theme::Icon icon, const QString& heading, const QString& detail)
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

inline QWidget* pageHeader(QWidget* parent, const QString& heading, const QString& subtitle)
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
inline QWidget* stepsRow(QWidget* parent, const QVector<QPair<QString, QString>>& steps)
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

inline QLabel* iconBadge(QWidget* parent, theme::Icon icon, const QColor& color)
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

/// Total physical memory in gigabytes. Defined in BerryPanelUi.cpp: it needs
/// the platform headers, and every screen includes this header.
int totalRamGb();

inline QRect parseWindowGeometry(const QString& value)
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

inline QString humanGb(qint64 bytes)
{
    return QString::number(bytes / (1024ll * 1024ll * 1024ll));
}

}  // namespace panelui

}  // namespace berry
