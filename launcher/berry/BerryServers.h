// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QString>
#include <QVector>

namespace berry {

/// One entry of the instance's own server list (servers.dat).
struct ServerEntry {
    QString name;
    QString host;
    quint16 port = 25565;

    /// "host:port", the form --quickPlayMultiplayer / --server expects.
    QString address() const;
};

/// The networks the player picks between. Only the names Minecraft stores are
/// shown: an address never reaches the interface, it goes straight to the game.
class Servers {
   public:
    static QVector<ServerEntry> entries();
};

}  // namespace berry
