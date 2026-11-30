// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryServers.h"

#include <QDir>
#include <QFile>

#include "berry/BerryConfig.h"

namespace berry {

QString ServerEntry::address() const
{
    if (port == 0 || port == 25565)
        return host;
    return QStringLiteral("%1:%2").arg(host).arg(port);
}

namespace {

/// The smallest NBT reader that can walk an untrusted servers.dat: it only has
/// to step over tags it does not understand, never to interpret them.
class Reader {
   public:
    explicit Reader(const QByteArray& data) : m_data(data) {}

    bool ok() const { return m_ok; }

    quint8 u8()
    {
        if (m_pos + 1 > m_data.size()) {
            m_ok = false;
            return 0;
        }
        return static_cast<quint8>(m_data.at(m_pos++));
    }

    quint16 u16()
    {
        if (m_pos + 2 > m_data.size()) {
            m_ok = false;
            return 0;
        }
        const auto value = static_cast<quint16>((static_cast<quint8>(m_data.at(m_pos)) << 8) |
                                                static_cast<quint8>(m_data.at(m_pos + 1)));
        m_pos += 2;
        return value;
    }

    qint32 i32()
    {
        if (m_pos + 4 > m_data.size()) {
            m_ok = false;
            return 0;
        }
        quint32 value = 0;
        for (int i = 0; i < 4; ++i)
            value = (value << 8) | static_cast<quint8>(m_data.at(m_pos + i));
        m_pos += 4;
        return static_cast<qint32>(value);
    }

    QByteArray bytes(int size)
    {
        if (size < 0 || m_pos + size > m_data.size()) {
            m_ok = false;
            return {};
        }
        const QByteArray chunk = m_data.mid(m_pos, size);
        m_pos += size;
        return chunk;
    }

    QString text()
    {
        const int size = u16();
        return QString::fromUtf8(bytes(size));
    }

    void skip(quint8 type)
    {
        switch (type) {
            case 1:
                u8();
                break;
            case 2:
                u16();
                break;
            case 3:
                i32();
                break;
            case 4:
                i32();
                i32();
                break;
            case 5:
                i32();
                break;
            case 6:
                i32();
                i32();
                break;
            case 7: {
                const qint32 size = i32();
                if (size < 0 || size > m_data.size()) {
                    m_ok = false;
                    break;
                }
                bytes(size);
                break;
            }
            case 8:
                text();
                break;
            case 9: {
                const quint8 element = u8();
                const qint32 count = i32();
                for (qint32 i = 0; i < count && m_ok; ++i)
                    skip(element);
                break;
            }
            case 10:
                while (m_ok) {
                    const quint8 child = u8();
                    if (child == 0)
                        break;
                    text();
                    skip(child);
                }
                break;
            case 11: {
                const qint32 size = i32();
                // Guard before multiplying: a huge (or negative) count in a
                // damaged servers.dat would otherwise overflow the byte count.
                if (size < 0 || size > m_data.size() / 4) {
                    m_ok = false;
                    break;
                }
                bytes(size * 4);
                break;
            }
            case 12: {
                const qint32 size = i32();
                if (size < 0 || size > m_data.size() / 8) {
                    m_ok = false;
                    break;
                }
                bytes(size * 8);
                break;
            }
            default:
                m_ok = false;
                break;
        }
    }

   private:
    QByteArray m_data;
    int m_pos = 0;
    bool m_ok = true;
};

ServerEntry readEntry(Reader& reader)
{
    ServerEntry entry;
    while (reader.ok()) {
        const quint8 type = reader.u8();
        if (type == 0)
            break;
        const QString key = reader.text();
        if (type == 8) {
            const QString value = reader.text();
            if (key == QLatin1String("name"))
                entry.name = value.trimmed();
            else if (key == QLatin1String("ip"))
                entry.host = value.trimmed();
        } else {
            reader.skip(type);
        }
    }

    if (entry.host.startsWith(QLatin1Char('['))) {
        const int bracket = entry.host.indexOf(QLatin1Char(']'));
        if (bracket > 0) {
            const QString rest = entry.host.mid(bracket + 1);
            entry.host = entry.host.mid(1, bracket - 1);
            if (rest.startsWith(QLatin1Char(':')))
                entry.port = static_cast<quint16>(rest.mid(1).toUShort());
        }
    } else {
        const int colon = entry.host.lastIndexOf(QLatin1Char(':'));
        if (colon > 0) {
            bool numeric = false;
            const int port = entry.host.mid(colon + 1).toInt(&numeric);
            if (numeric && port > 0 && port < 65536) {
                entry.port = static_cast<quint16>(port);
                entry.host = entry.host.left(colon);
            }
        }
    }

    if (entry.name.isEmpty())
        entry.name = QStringLiteral("Сервер");
    return entry;
}

QVector<ServerEntry> parse(const QByteArray& data)
{
    QVector<ServerEntry> entries;

    Reader reader(data);
    if (reader.u8() != 10)
        return entries;
    reader.text();  // root compound name

    while (reader.ok()) {
        const quint8 type = reader.u8();
        if (type == 0)
            break;
        const QString key = reader.text();
        if (type == 9 && key == QLatin1String("servers")) {
            const quint8 element = reader.u8();
            const qint32 count = reader.i32();
            if (element != 10)
                break;
            for (qint32 i = 0; i < count && reader.ok(); ++i) {
                const ServerEntry entry = readEntry(reader);
                if (!entry.host.isEmpty())
                    entries.append(entry);
            }
        } else {
            reader.skip(type);
        }
    }
    return entries;
}

}  // namespace

QVector<ServerEntry> Servers::entries()
{
    if (!Config::gameRoot().isEmpty()) {
        QFile file(QDir(Config::gameRoot()).filePath(QStringLiteral("servers.dat")));
        if (file.open(QIODevice::ReadOnly)) {
            const QVector<ServerEntry> parsed = parse(file.readAll());
            if (!parsed.isEmpty())
                return parsed;
        }
    }

    // Nothing to read yet (first launch before the instance exists): the build
    // still needs something to show and to connect to.
    ServerEntry fallback;
    fallback.name = QStringLiteral("BerryTrip");
    fallback.host = Config::serverHost();
    fallback.port = Config::serverPort();
    return { fallback };
}

}  // namespace berry
