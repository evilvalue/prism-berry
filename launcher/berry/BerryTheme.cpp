// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryTheme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QStringList>
#include <QStyleFactory>
#include <QWidget>

#include <cmath>

namespace berry::theme {

namespace {
QString g_family;

QString pickFamily()
{
    const QStringList wanted{ QStringLiteral("Segoe UI Variable Display"), QStringLiteral("Segoe UI"),
                              QStringLiteral("Inter"), QStringLiteral("Noto Sans"),
                              QStringLiteral("DejaVu Sans"), QStringLiteral("Arial") };
    const QStringList installed = QFontDatabase::families();
    for (const QString& name : wanted) {
        if (installed.contains(name, Qt::CaseInsensitive))
            return name;
    }
    // Keep the bundled Minecraft font as the last resort so Cyrillic is never
    // rendered by a font that has none.
    const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/berry/MinecraftRus.ttf"));
    if (id >= 0) {
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        if (!families.isEmpty())
            return families.first();
    }
    return QStringLiteral("Sans Serif");
}

QPen strokePen(const QColor& color, qreal width)
{
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    return pen;
}
}  // namespace

void init()
{
    if (!g_family.isEmpty())
        return;
    g_family = pickFamily();
}

QString family()
{
    init();
    return g_family;
}

QFont ui(int pixelSize, int weight)
{
    init();
    QFont font(g_family);
    font.setPixelSize(qBound(9, pixelSize, 40));
    font.setWeight(QFont::Weight(weight));
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

QColor mix(const QColor& a, const QColor& b, int percent)
{
    const qreal t = qBound(0, percent, 100) / 100.0;
    return QColor(int(std::lround(a.red() + (b.red() - a.red()) * t)),
                  int(std::lround(a.green() + (b.green() - a.green()) * t)),
                  int(std::lround(a.blue() + (b.blue() - a.blue()) * t)));
}

QString elide(const QString& text, const QFont& font, int maxWidth)
{
    if (maxWidth <= 0 || text.isEmpty())
        return text;
    return QFontMetrics(font).elidedText(text, Qt::ElideRight, maxWidth);
}

void paintTelegram(QPainter& painter, const QRectF& area, const QColor& color)
{
    const auto x = [&area](qreal value) { return area.left() + value * area.width(); };
    const auto y = [&area](qreal value) { return area.top() + value * area.height(); };

    QPainterPath plane;
    plane.moveTo(x(0.95), y(0.06));
    plane.lineTo(x(0.04), y(0.49));
    plane.lineTo(x(0.35), y(0.59));
    plane.lineTo(x(0.38), y(0.90));
    plane.lineTo(x(0.58), y(0.70));
    plane.lineTo(x(0.81), y(0.92));
    plane.closeSubpath();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillPath(plane, color);
    painter.restore();
}

void paintIcon(QPainter& painter, Icon icon, const QRectF& area, const QColor& color, qreal stroke)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal side = qMin(area.width(), area.height());
    const qreal scale = side / 24.0;
    painter.translate(area.center());
    painter.scale(scale, scale);
    painter.translate(-12, -12);

    painter.setPen(strokePen(color, stroke));
    painter.setBrush(Qt::NoBrush);

    const auto line = [&painter](qreal x1, qreal y1, qreal x2, qreal y2) {
        painter.drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };
    const auto polyline = [&painter](const QVector<QPointF>& points) {
        painter.drawPolyline(points.constData(), points.size());
    };

    switch (icon) {
        case Icon::Home: {
            QPainterPath roof;
            roof.moveTo(3.8, 10.9);
            roof.lineTo(12, 3.9);
            roof.lineTo(20.2, 10.9);
            painter.drawPath(roof);
            QPainterPath body;
            body.moveTo(6.2, 9.8);
            body.lineTo(6.2, 20.0);
            body.lineTo(17.8, 20.0);
            body.lineTo(17.8, 9.8);
            painter.drawPath(body);
            break;
        }
        case Icon::User: {
            painter.drawEllipse(QPointF(12, 8.1), 3.6, 3.6);
            QPainterPath shoulders;
            shoulders.moveTo(4.6, 20.2);
            shoulders.cubicTo(4.6, 16.0, 8.0, 14.0, 12.0, 14.0);
            shoulders.cubicTo(16.0, 14.0, 19.4, 16.0, 19.4, 20.2);
            painter.drawPath(shoulders);
            break;
        }
        case Icon::Shirt: {
            QPainterPath shirt;
            shirt.moveTo(8.6, 3.9);
            shirt.lineTo(4.0, 6.4);
            shirt.lineTo(5.7, 10.7);
            shirt.lineTo(8.0, 9.6);
            shirt.lineTo(8.0, 20.1);
            shirt.lineTo(16.0, 20.1);
            shirt.lineTo(16.0, 9.6);
            shirt.lineTo(18.3, 10.7);
            shirt.lineTo(20.0, 6.4);
            shirt.lineTo(15.4, 3.9);
            shirt.cubicTo(14.5, 5.4, 13.3, 6.1, 12.0, 6.1);
            shirt.cubicTo(10.7, 6.1, 9.5, 5.4, 8.6, 3.9);
            painter.drawPath(shirt);
            break;
        }
        case Icon::Sliders: {
            line(3.6, 7.2, 20.4, 7.2);
            line(3.6, 12.0, 20.4, 12.0);
            line(3.6, 16.8, 20.4, 16.8);
            painter.setBrush(color);
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPointF(8.8, 7.2), 2.3, 2.3);
            painter.drawEllipse(QPointF(15.0, 12.0), 2.3, 2.3);
            painter.drawEllipse(QPointF(7.2, 16.8), 2.3, 2.3);
            break;
        }
        case Icon::Pulse: {
            painter.drawRoundedRect(QRectF(3.2, 4.4, 17.6, 15.2), 3.2, 3.2);
            polyline({ QPointF(6.3, 12.2), QPointF(9.0, 12.2), QPointF(10.8, 8.6), QPointF(13.2, 15.6),
                       QPointF(15.0, 12.2), QPointF(17.8, 12.2) });
            break;
        }
        case Icon::Info: {
            painter.drawEllipse(QPointF(12, 12), 8.6, 8.6);
            line(12, 7.3, 12, 7.4);
            line(12, 10.6, 12, 16.6);
            break;
        }
        case Icon::Play: {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            QPainterPath triangle;
            triangle.moveTo(8.4, 5.4);
            triangle.lineTo(19.2, 12.0);
            triangle.lineTo(8.4, 18.6);
            triangle.closeSubpath();
            painter.drawPath(triangle);
            break;
        }
        case Icon::Download: {
            line(12, 3.6, 12, 14.4);
            polyline({ QPointF(7.4, 10.2), QPointF(12, 14.8), QPointF(16.6, 10.2) });
            line(4.8, 19.6, 19.2, 19.6);
            break;
        }
        case Icon::Refresh: {
            painter.drawArc(QRectF(4.2, 4.2, 15.6, 15.6), 60 * 16, 280 * 16);
            polyline({ QPointF(15.6, 3.4), QPointF(19.8, 5.2), QPointF(18.2, 9.2) });
            break;
        }
        case Icon::Folder: {
            QPainterPath folder;
            folder.moveTo(3.4, 7.6);
            folder.lineTo(3.4, 18.4);
            folder.lineTo(20.6, 18.4);
            folder.lineTo(20.6, 8.6);
            folder.lineTo(11.4, 8.6);
            folder.lineTo(9.2, 6.0);
            folder.lineTo(4.6, 6.0);
            folder.closeSubpath();
            painter.drawPath(folder);
            break;
        }
        case Icon::Copy: {
            painter.drawRoundedRect(QRectF(8.6, 8.6, 11.4, 11.4), 2.2, 2.2);
            QPainterPath back;
            back.moveTo(15.4, 5.6);
            back.lineTo(5.6, 5.6);
            back.lineTo(5.6, 15.4);
            painter.drawPath(back);
            break;
        }
        case Icon::Check: {
            polyline({ QPointF(4.8, 12.6), QPointF(9.8, 17.8), QPointF(19.4, 6.2) });
            break;
        }
        case Icon::Plus: {
            line(12, 4.8, 12, 19.2);
            line(4.8, 12, 19.2, 12);
            break;
        }
        case Icon::Minus: {
            line(4.8, 12, 19.2, 12);
            break;
        }
        case Icon::Trash: {
            line(4.2, 6.8, 19.8, 6.8);
            painter.drawRoundedRect(QRectF(6.4, 6.8, 11.2, 12.8), 1.8, 1.8);
            polyline({ QPointF(9.4, 6.8), QPointF(9.4, 4.0), QPointF(14.6, 4.0), QPointF(14.6, 6.8) });
            line(10.6, 10.4, 10.6, 16.0);
            line(13.4, 10.4, 13.4, 16.0);
            break;
        }
        case Icon::Logout: {
            QPainterPath door;
            door.moveTo(14.2, 4.2);
            door.lineTo(5.6, 4.2);
            door.lineTo(5.6, 19.8);
            door.lineTo(14.2, 19.8);
            painter.drawPath(door);
            line(11.4, 12, 20.2, 12);
            polyline({ QPointF(16.8, 8.6), QPointF(20.2, 12), QPointF(16.8, 15.4) });
            break;
        }
        case Icon::External: {
            polyline({ QPointF(13.4, 4.4), QPointF(19.6, 4.4), QPointF(19.6, 10.6) });
            line(19.6, 4.4, 11.4, 12.6);
            QPainterPath box;
            box.moveTo(17.6, 14.4);
            box.lineTo(17.6, 19.0);
            box.lineTo(5.0, 19.0);
            box.lineTo(5.0, 6.4);
            box.lineTo(9.6, 6.4);
            painter.drawPath(box);
            break;
        }
        case Icon::Globe: {
            painter.drawEllipse(QPointF(12, 12), 8.6, 8.6);
            painter.drawEllipse(QPointF(12, 12), 4.1, 8.6);
            line(3.4, 12, 20.6, 12);
            break;
        }
        case Icon::Server: {
            painter.drawRoundedRect(QRectF(3.6, 4.2, 16.8, 6.4), 2.0, 2.0);
            painter.drawRoundedRect(QRectF(3.6, 13.4, 16.8, 6.4), 2.0, 2.0);
            painter.setBrush(color);
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPointF(7.0, 7.4), 1.15, 1.15);
            painter.drawEllipse(QPointF(7.0, 16.6), 1.15, 1.15);
            painter.setPen(strokePen(color, stroke));
            line(10.4, 7.4, 16.8, 7.4);
            line(10.4, 16.6, 16.8, 16.6);
            break;
        }
        case Icon::Warn: {
            QPainterPath triangle;
            triangle.moveTo(12, 3.8);
            triangle.lineTo(21.0, 20.2);
            triangle.lineTo(3.0, 20.2);
            triangle.closeSubpath();
            painter.drawPath(triangle);
            line(12, 9.4, 12, 14.0);
            line(12, 16.9, 12, 17.0);
            break;
        }
        case Icon::Clock: {
            painter.drawEllipse(QPointF(12, 12), 8.6, 8.6);
            polyline({ QPointF(12, 7.2), QPointF(12, 12.4), QPointF(15.6, 14.2) });
            break;
        }
        case Icon::Telegram: {
            paintTelegram(painter, QRectF(2.6, 3.4, 18.8, 17.2), color);
            break;
        }
        case Icon::Shield: {
            QPainterPath shield;
            shield.moveTo(12, 3.4);
            shield.lineTo(19.6, 6.4);
            shield.lineTo(19.6, 12.0);
            shield.cubicTo(19.6, 16.4, 16.4, 19.4, 12.0, 20.8);
            shield.cubicTo(7.6, 19.4, 4.4, 16.4, 4.4, 12.0);
            shield.lineTo(4.4, 6.4);
            shield.closeSubpath();
            painter.drawPath(shield);
            break;
        }
        case Icon::Key: {
            painter.drawEllipse(QPointF(8.8, 15.2), 3.8, 3.8);
            line(11.6, 12.4, 19.8, 4.2);
            line(17.0, 5.0, 19.2, 7.2);
            line(15.2, 6.8, 17.4, 9.0);
            break;
        }
        case Icon::Chevron: {
            polyline({ QPointF(9.2, 5.8), QPointF(15.4, 12.0), QPointF(9.2, 18.2) });
            break;
        }
        case Icon::Close: {
            line(6.2, 6.2, 17.8, 17.8);
            line(17.8, 6.2, 6.2, 17.8);
            break;
        }
        case Icon::Maximize: {
            painter.drawRoundedRect(QRectF(5.4, 5.4, 13.2, 13.2), 1.8, 1.8);
            break;
        }
        case Icon::Restore: {
            painter.drawRoundedRect(QRectF(5.6, 8.6, 9.8, 9.8), 1.6, 1.6);
            QPainterPath back;
            back.moveTo(8.8, 8.6);
            back.lineTo(8.8, 5.6);
            back.lineTo(18.4, 5.6);
            back.lineTo(18.4, 15.2);
            back.lineTo(15.4, 15.2);
            painter.drawPath(back);
            break;
        }
        case Icon::Minimize: {
            line(5.8, 12, 18.2, 12);
            break;
        }
    }

    painter.restore();
}

QIcon icon(Icon which, const QColor& color)
{
    QIcon result;
    for (int size : { 16, 20, 24, 32 }) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paintIcon(painter, which, QRectF(0, 0, size, size), color, size <= 16 ? 1.8 : 1.6);
        painter.end();
        result.addPixmap(pixmap);
    }
    return result;
}

QIcon appIcon()
{
    QIcon icon(QStringLiteral(":/berry/app-icon.ico"));
    if (icon.isNull())
        icon = QIcon(QStringLiteral(":/berry/app-icon.png"));
    if (icon.isNull())
        icon = QIcon(QStringLiteral(":/berry/berry.png"));
    return icon;
}

void applyApplication()
{
    init();
    if (auto* app = qApp) {
        // Fusion is selected in main() before Application is constructed.
        // Setting it here, after widgets exist, made Qt 6.8 wrap styles in a
        // QStyleSheetStyle chain that crashed the mod download dialog.
        QPalette pal;
        pal.setColor(QPalette::Window, Window);
        pal.setColor(QPalette::WindowText, Text);
        pal.setColor(QPalette::Base, Input);
        pal.setColor(QPalette::AlternateBase, Card);
        pal.setColor(QPalette::Text, Text);
        pal.setColor(QPalette::Button, Card);
        pal.setColor(QPalette::ButtonText, Text);
        pal.setColor(QPalette::Highlight, Accent);
        pal.setColor(QPalette::HighlightedText, OnAccent);
        pal.setColor(QPalette::ToolTipBase, Card);
        pal.setColor(QPalette::ToolTipText, Text);
        pal.setColor(QPalette::Disabled, QPalette::WindowText, Dim);
        pal.setColor(QPalette::Disabled, QPalette::Text, Dim);
        app->setPalette(pal);
        app->setFont(ui(13));
        app->setWindowIcon(appIcon());
        app->setStyleSheet(app->styleSheet() + QStringLiteral(R"(
QDialog, QMessageBox, QFileDialog, QWizard, QProgressDialog {
  background: #0B0E14; color: #EEF2F9;
}
QDialog QLabel, QMessageBox QLabel { color: #EEF2F9; background: transparent; }
QDialog QPushButton, QMessageBox QPushButton, QFileDialog QPushButton {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px;
  color: #EEF2F9; padding: 7px 16px; min-height: 22px;
}
QMenu {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px;
  color: #EEF2F9; padding: 6px;
}
QMenu::item { padding: 7px 26px 7px 18px; border-radius: 6px; }
QMenu::item:selected { background: #FF5C8A; color: #1C0810; }
QMenu::separator { height: 1px; background: #1E2633; margin: 6px 10px; }
QMenu::disabled { color: #4C5566; }
QToolBar { background: #0B0E14; border: none; border-bottom: 1px solid #1E2633; spacing: 6px; padding: 6px; }
QToolBar QToolButton { background: transparent; border: 1px solid transparent; border-radius: 7px; padding: 5px; }
QToolBar QToolButton:hover { background: #131923; border-color: #2C3747; }
QStatusBar { background: #0B0E14; color: #9BA7B9; border-top: 1px solid #1E2633; }
QDockWidget { background: #0B0E14; border: 1px solid #1E2633; titlebar-close-icon: none; }
QDockWidget::title { background: #0E1219; color: #EEF2F9; padding: 6px; text-align: left; }
QGroupBox { border: 1px solid #1E2633; border-radius: 10px; margin-top: 12px; padding-top: 8px; color: #EEF2F9; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; }
QComboBox, QTextEdit, QPlainTextEdit, QTextBrowser, QTreeWidget, QTreeView, QTableWidget, QTableView {
  background: #0D121A; border: 1px solid #1E2633; border-radius: 8px; color: #EEF2F9;
  selection-background-color: #FF5C8A; selection-color: #1C0810;
}
QComboBox { padding: 6px 10px; }
QComboBox:focus, QTextEdit:focus, QPlainTextEdit:focus { border-color: #FF5C8A; }
QComboBox QAbstractItemView {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px; padding: 4px;
  selection-background-color: #FF5C8A; selection-color: #1C0810;
}
QRadioButton, QCheckBox { color: #EEF2F9; }
QTabWidget::pane { border: 1px solid #1E2633; border-radius: 10px; background: #0B0E14; }
QTabBar::tab { background: transparent; color: #9BA7B9; border: none; padding: 8px 14px; }
QTabBar::tab:selected { color: #EEF2F9; border-bottom: 2px solid #FF5C8A; }
QHeaderView::section { background: #0E1219; color: #9BA7B9; border: none; border-bottom: 1px solid #1E2633; padding: 6px; }
QSplitter::handle { background: #1E2633; }
QToolTip { background: #131923; color: #EEF2F9; border: 1px solid #2C3747; border-radius: 6px; padding: 6px 8px; }
QFileSystemModel { background: #0D121A; color: #EEF2F9; }
)"));
    }
}

void apply(QWidget* root)
{
    init();
    root->setFont(ui(13));
    root->setStyleSheet(QStringLiteral(R"(
QWidget#berryRoot { background: #0B0E14; color: #EEF2F9; }
QStackedWidget#berryPages, QWidget#berryPage, QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
QLabel { background: transparent; color: #EEF2F9; }
QLabel:disabled { color: #5A6577; }

QLineEdit, QSpinBox {
  background: #0D121A; border: 1px solid #222B38; border-radius: 8px;
  color: #EEF2F9; padding: 6px 10px; min-height: 24px;
  selection-background-color: #FF5C8A; selection-color: #1C0810;
}
QLineEdit:hover, QSpinBox:hover { border-color: #33404F; }
QLineEdit:focus, QSpinBox:focus { border-color: #FF5C8A; background: #101720; }
QLineEdit:disabled, QSpinBox:disabled { color: #5A6577; border-color: #1B2330; }
QLineEdit::placeholder { color: #5F6B7D; }
QSpinBox::up-button, QSpinBox::down-button { width: 0; height: 0; border: none; }
QSpinBox::up-arrow, QSpinBox::down-arrow { width: 0; height: 0; }

QComboBox {
  background: #0D121A; border: 1px solid #222B38; border-radius: 8px;
  color: #EEF2F9; padding: 6px 10px; min-height: 24px;
}
QComboBox:hover { border-color: #33404F; }
QComboBox:focus, QComboBox:on { border-color: #FF5C8A; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox::down-arrow { image: none; border: none; }
QComboBox QAbstractItemView {
  background: #131923; border: 1px solid #2C3747; border-radius: 8px; padding: 4px;
  color: #EEF2F9; selection-background-color: #FF5C8A; selection-color: #1C0810; outline: none;
}

QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #2A3442; border-radius: 4px; min-height: 36px; }
QScrollBar::handle:vertical:hover { background: #3A4757; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: #2A3442; border-radius: 4px; min-width: 36px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

QListWidget {
  background: #0D121A; border: 1px solid #1E2633; border-radius: 8px;
  color: #EEF2F9; outline: none; padding: 4px;
}
QListWidget::item { padding: 9px 10px; border-radius: 6px; margin: 1px 2px; }
QListWidget::item:hover { background: #171F2B; }
QListWidget::item:selected { background: #2A1420; color: #FFD9E4; }

QMenu { background: #131923; border: 1px solid #2C3747; border-radius: 8px; padding: 6px; }
QMenu::item { padding: 7px 24px 7px 16px; border-radius: 6px; }
QMenu::item:selected { background: #FF5C8A; color: #1C0810; }
QToolTip { background: #131923; color: #EEF2F9; border: 1px solid #2C3747; border-radius: 6px; padding: 6px 8px; }
)"));
}

}  // namespace berry::theme
