// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <berry/BerryAuth.h>

namespace {

constexpr qint64 kHourMs = 3600 * 1000;

/// One "claims" segment of the token, base64url without padding, exactly as
/// the server writes it.
QString segment(const QJsonObject& claims)
{
    return QString::fromLatin1(QJsonDocument(claims).toJson(QJsonDocument::Compact)
                                   .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString tokenFor(const QJsonObject& claims, const QString& signature = QStringLiteral("sig"))
{
    // The launcher's format is "claims.claims.signature"; both claim segments
    // carry the same object.
    const QString part = segment(claims);
    return part + QLatin1Char('.') + part + QLatin1Char('.') + signature;
}

QJsonObject claimsFor(const QString& nick, double expires, qint64 telegramId = 0)
{
    QJsonObject claims;
    if (!nick.isEmpty())
        claims.insert(QStringLiteral("nick"), nick);
    if (expires > 0)
        claims.insert(QStringLiteral("exp"), expires);
    if (telegramId > 0)
        claims.insert(QStringLiteral("tg"), static_cast<double>(telegramId));
    return claims;
}

double inSeconds(qint64 ms)
{
    return static_cast<double>(ms) / 1000.0;
}

}  // namespace

class BerryAuthTest : public QObject {
    Q_OBJECT

   private slots:
    /// No token at all, or something that is not "a.b.c", is Broken rather
    /// than "logged in".
    void brokenTokensAreRejected()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();

        const QStringList broken{
            QString(),
            QStringLiteral("not-a-token"),
            QStringLiteral(".nothing.before"),
            QStringLiteral("!!!!.!!!!.sig"),
            QStringLiteral("%1.%1.sig").arg(segment(claimsFor(QString(), inSeconds(now) + 3600))),
            QStringLiteral("%1.%1.sig").arg(segment(claimsFor(QStringLiteral("Berry"), 0))),
        };
        for (const QString& token : broken) {
            const auto claims = berry::tokenClaims(token);
            QCOMPARE(berry::tokenStateFor(claims, now, QString()), berry::TelegramAuth::TokenState::Broken);
        }
    }

    /// A token past its expiry is Expired, not Broken: the UI has to say
    /// "log in again" instead of "token damaged".
    void expiredTokenIsExpired()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto claims = berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("Berry"), inSeconds(now - kHourMs))));

        QCOMPARE(claims.nick, QStringLiteral("Berry"));
        QCOMPARE(berry::tokenStateFor(claims, now, QStringLiteral("Berry")), berry::TelegramAuth::TokenState::Expired);
    }

    /// A live token for the remembered nick is Ok, and the nick comparison is
    /// case-insensitive because Minecraft nicks are.
    void validTokenIsOk()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto claims = berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("KillBerry"), inSeconds(now + kHourMs))));

        QCOMPARE(berry::tokenStateFor(claims, now, QStringLiteral("KillBerry")), berry::TelegramAuth::TokenState::Ok);
        QCOMPARE(berry::tokenStateFor(claims, now, QStringLiteral("killberry")), berry::TelegramAuth::TokenState::Ok);
        // Nothing remembered yet: the token still decides the account.
        QCOMPARE(berry::tokenStateFor(claims, now, QString()), berry::TelegramAuth::TokenState::Ok);
    }

    /// A token that belongs to another nick is OtherNick: the launcher must not
    /// silently log the player in as someone else.
    void otherNickIsReported()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto claims = berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("Berry"), inSeconds(now + kHourMs))));

        QCOMPARE(berry::tokenStateFor(claims, now, QStringLiteral("Someone")),
                 berry::TelegramAuth::TokenState::OtherNick);
    }

    /// A refreshed token replaces the expired one: same nick, later expiry, and
    /// the state follows the expiry the token now carries.
    void refreshedTokenWins()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto oldClaims = berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("Berry"), inSeconds(now - 1000))));
        const auto newClaims = berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("Berry"), inSeconds(now + kHourMs))));

        QCOMPARE(berry::tokenStateFor(oldClaims, now, QStringLiteral("Berry")),
                 berry::TelegramAuth::TokenState::Expired);
        QCOMPARE(berry::tokenStateFor(newClaims, now, QStringLiteral("Berry")), berry::TelegramAuth::TokenState::Ok);
        QVERIFY(newClaims.expires > oldClaims.expires);
    }

    /// The claims are read from the claim segments only: a broken or missing
    /// signature segment does not change what the token says.
    void signatureSegmentIsIgnored()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QString claims = segment(claimsFor(QStringLiteral("Berry"), inSeconds(now + kHourMs)));

        for (const QString& token : { claims + QLatin1Char('.') + claims + QLatin1String(".sig"),
                                      claims + QLatin1Char('.') + claims + QLatin1String("."),
                                      claims + QLatin1Char('.') + claims }) {
            QCOMPARE(berry::tokenClaims(token).nick, QStringLiteral("Berry"));
        }
    }

    /// The Telegram id travels in the claims, not in the nick, and is read from
    /// whichever of the two segments carries it.
    void telegramIdIsRead()
    {
        const QJsonObject withId = claimsFor(QStringLiteral("Berry"), 2000000000, 424242);
        QCOMPARE(berry::tokenClaims(tokenFor(withId)).telegramId, qint64(424242));

        // Only the second segment carries the id.
        const QString first = segment(claimsFor(QStringLiteral("Berry"), 2000000000));
        const QString second = segment(withId);
        QCOMPARE(berry::tokenClaims(first + QLatin1Char('.') + second).telegramId, qint64(424242));

        // No id in the token at all.
        QCOMPARE(berry::tokenClaims(tokenFor(claimsFor(QStringLiteral("Berry"), 2000000000))).telegramId, qint64(0));
    }

    /// The first claim segment with nick and expiry wins, so a token whose
    /// first segment is unreadable but whose second one is fine still works.
    void secondClaimSegmentIsUsed()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QString good = segment(claimsFor(QStringLiteral("Berry"), inSeconds(now + kHourMs)));
        const auto claims = berry::tokenClaims(QLatin1String("!!!!") + QLatin1Char('.') + good + QLatin1String(".sig"));

        QCOMPARE(claims.nick, QStringLiteral("Berry"));
        QCOMPARE(berry::tokenStateFor(claims, now, QStringLiteral("Berry")), berry::TelegramAuth::TokenState::Ok);
    }
};

QTEST_GUILESS_MAIN(BerryAuthTest)

#include "BerryAuth_test.moc"
