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
#include <QUrl>

namespace berry {

/// Everything about the one server this build exists for.
class Config {
   public:
    /// Version of the BerryTrip launcher itself (not the Minecraft pack).
    static QString version();

    /// Folder name of the instance in the launcher's instances directory.
    static QString instanceId();
    /// Human readable name shown by the UI.
    static QString instanceName();

    static QString serverHost();
    static quint16 serverPort();
    /// "host:port", the form Minecraft's --server/--quickPlayMultiplayer expects.
    static QString serverAddress();

    /// The same API without TLS, used only when TLS is unavailable.
    static QString authApiDirect();
    /// The mod's own HTTPS listener (self-signed, pinned by us).
    static QString authApiTls();
    /// PEM of the one certificate we accept from authApiTls().
    static QByteArray pinnedCertificate();
    /// SHA-256 of that certificate (lower-case hex). A short constant that the
    /// login can compare against the handshake even when the PEM/DER parser or
    /// the embedded PEM text is unusable on the player's machine.
    static QByteArray pinnedSha256();

    /// packwiz index (HTTPS manifest with a sha256 for every file).
    static QUrl packIndexUrl();
    /// Current pack host (ends with a slash).
    static QString packBaseUrlValue();
    /// Switches the pack host for the rest of the session. Used when the
    /// primary host does not answer: the same files are then fetched from a
    /// mirror instead of leaving the player without an update.
    static void setPackBaseUrl(const QString& base);
    /// Absolute URL of a file listed in the index.
    static QUrl packFileUrl(const QString& relativePath);

    static QString instancesRoot();
    static QString instanceRoot();
    /// Game directory of the instance ("minecraft" next to instance.cfg).
    static QString gameRoot();
};

}  // namespace berry
