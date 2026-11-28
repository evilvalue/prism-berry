// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QString>

class QPainter;
class QRectF;
class QWidget;

namespace berry {

/// Design system of the launcher.
///
/// The launcher is a dark desktop app, not a game menu: one typeface with a
/// clear hierarchy, 8/10 px rounded surfaces, 1 px hairline borders, a single
/// accent colour and line icons drawn as vectors at any size. Nothing is
/// scaled from a pixel grid, so text stays sharp on every display.
namespace theme {

// ------------------------------------------------------------------ colours
inline const QColor Window{ 0x0B, 0x0E, 0x14 };    // window background
inline const QColor Sidebar{ 0x0E, 0x12, 0x19 };   // navigation column
inline const QColor Topbar{ 0x0B, 0x0E, 0x14 };    // title strip
inline const QColor Card{ 0x13, 0x19, 0x23 };      // surfaces
inline const QColor CardHi{ 0x18, 0x20, 0x2C };    // hover / raised
inline const QColor Input{ 0x0D, 0x12, 0x1A };     // fields, lists, holes
inline const QColor Line{ 0x1E, 0x26, 0x33 };      // hairline borders
inline const QColor LineStrong{ 0x2C, 0x37, 0x47 };  // hover borders

inline const QColor Text{ 0xEE, 0xF2, 0xF9 };
inline const QColor Muted{ 0x9B, 0xA7, 0xB9 };
inline const QColor Dim{ 0x6C, 0x78, 0x8A };

inline const QColor Accent{ 0xFF, 0x5C, 0x8A };     // berry
inline const QColor AccentHi{ 0xFF, 0x84, 0xA9 };   // hover
inline const QColor AccentDeep{ 0xD8, 0x43, 0x6C }; // pressed
inline const QColor OnAccent{ 0x1C, 0x08, 0x10 };   // text on accent

inline const QColor Ok{ 0x4A, 0xDE, 0x9B };
inline const QColor Warn{ 0xF5, 0xC1, 0x5A };
inline const QColor Err{ 0xFF, 0x6F, 0x7F };
inline const QColor Telegram{ 0x4F, 0xB8, 0xEC };

/// Corner radii used by every rounded surface.
inline constexpr int Radius = 10;
inline constexpr int RadiusSmall = 8;

// -------------------------------------------------------------------- icons
/// Line icons, authored on a 24x24 grid and stroked with round caps, so they
/// stay crisp at 16 px and at 32 px without a bitmap per size.
enum class Icon {
    Home,
    User,
    Shirt,
    Sliders,
    Pulse,
    Info,
    Play,
    Download,
    Refresh,
    Folder,
    Copy,
    Check,
    Plus,
    Minus,
    Trash,
    Logout,
    External,
    Globe,
    Server,
    Warn,
    Clock,
    Telegram,
    Shield,
    Key,
    Chevron,
    Close,
    Maximize,
    Restore,
    Minimize,
};

void init();

/// The UI typeface: the first installed sans-serif that covers Cyrillic.
QString family();
QFont ui(int pixelSize, int weight = QFont::Normal);

QColor mix(const QColor& a, const QColor& b, int percent);
QString elide(const QString& text, const QFont& font, int maxWidth);

void paintIcon(QPainter& painter, Icon icon, const QRectF& area, const QColor& color, qreal stroke = 1.7);
QIcon icon(Icon icon, const QColor& color);

/// Telegram's paper plane; kept separate because it reads as a filled mark.
void paintTelegram(QPainter& painter, const QRectF& area, const QColor& color);

/// Styles the launcher's plain Qt widgets (fields, lists, menus, scrollbars).
void apply(QWidget* root);
/// The same for the application-wide chrome: dialogs, menus, Prism leftovers.
void applyApplication();

QIcon appIcon();

}  // namespace theme
}  // namespace berry
