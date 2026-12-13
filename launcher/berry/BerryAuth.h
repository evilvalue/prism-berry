// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>

class QJsonObject;
class QNetworkReply;

namespace berry {

/// Login through the Telegram bot, with no Microsoft account involved.
///
/// The launcher posts only the nick to the berryauth server, the server returns
/// a one-time t.me link, the bot whitelists the nick on Start, and the launcher
/// polls for the signed token. The token ends up in
/// <game dir>/config/berryauth-token.json where the client mod reads it.
class TelegramAuth : public QObject {
    Q_OBJECT

   public:
    enum class TokenState { None, Ok, Expired, OtherNick, Broken };

    explicit TelegramAuth(QObject* parent = nullptr);

    TokenState tokenState() const;
    QString tokenNick() const;
    /// Telegram user id from the signed token (0 when there is no valid token).
    qint64 telegramId() const;
    /// Nick remembered by this launcher (also used for the offline Prism account).
    QString nick() const;

    bool pending() const;
    QString pendingLink() const;

    /// Validates the nick, asks the server for a link and opens Telegram.
    void start(const QString& nick);

    /// Надетые вещи игрока с сервера: `{"ok":true,"armor":[...],"curios":[...]}`.
    /// Ходит тем же пиннингованным HTTPS, что и вход; ошибки отдаются в `done`.
    void fetchProfile(const QString& nick, const std::function<void(int, const QByteArray&, const QString&)>& done);
    /// One status check; safe to call from a timer while pending().
    void poll();
    /// Re-opens an already issued link instead of creating a new one.
    bool openPendingLink();
    /// Opens a t.me link in Telegram Desktop when it is installed, otherwise
    /// in the browser. Works for both https://t.me/... and tg:// forms.
    static bool openTelegramLink(const QString& link);
    /// Removes the saved token and forgets the nick.
    void logout();

    /// Makes sure Prism has an offline account named `nick` and selects it.
    static bool useOfflineAccount(const QString& nick);

   signals:
    /// Human readable line for the account block; `error` makes it red.
    void message(const QString& text, bool error);
    /// Emitted after a successful verification; the token file is already written.
    void authenticated(const QString& nick);

   private:
    void requestLink(const QString& nick);
    void requestStatus();
    /// POSTs to the auth API over pinned HTTPS only. There is deliberately no
    /// plaintext or relay fallback: the one-time secret and the token must not
    /// travel over a hop that someone on the path could read.
    void postAuth(const QString& path, const QJsonObject& body,
                  const std::function<void(int, const QByteArray&, const QString&)>& done);
    bool writeToken(const QString& nick, const QString& token);
    void clearPending();
    QString tokenFilePath() const;

    QString m_pendingId;
    QString m_pendingSecret;
    QString m_pendingNick;
    QString m_pendingLink;
    qint64 m_pendingUntil = 0;
    bool m_busy = false;
};

/// What a login token says. The signature is not checked here: the server
/// issues it and the mod verifies it, the launcher only reads the claims.
struct TokenClaims {
    /// Nick the token was issued for; empty when the token carries none.
    QString nick;
    /// Expiry in unix seconds; 0 when the token carries none.
    double expires = 0;
    /// Telegram id of the account, 0 when absent.
    qint64 telegramId = 0;
};

/// Reads the claims of "claims.claims.signature". Of the two claim segments
/// the first one with both `nick` and `exp` wins, and the first `tg` found is
/// the account id. Pure: no game folder, no settings, no network.
TokenClaims tokenClaims(const QString& token);

/// How a token reads at `nowMs` for the nick this launcher remembers (empty
/// `currentNick` means nothing was remembered yet). Pure, so the expiry and
/// nick rules can be tested without a game folder.
TelegramAuth::TokenState tokenStateFor(const TokenClaims& claims, qint64 nowMs, const QString& currentNick);

}  // namespace berry
