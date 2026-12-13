// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryAuth.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QDebug>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <memory>

#include "Application.h"
#include "berry/BerryConfig.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/auth/MinecraftAccount.h"

namespace berry {

namespace {

QString settingsPath()
{
    return QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("berry.ini"));
}

QByteArray stripBom(QByteArray data)
{
    if (data.startsWith("\xEF\xBB\xBF"))
        data.remove(0, 3);
    return data;
}

QByteArray base64UrlDecode(const QString& input)
{
    QString padded = input;
    padded.replace(QLatin1Char('-'), QLatin1Char('+')).replace(QLatin1Char('_'), QLatin1Char('/'));
    while (padded.size() % 4 != 0)
        padded.append(QLatin1Char('='));
    return QByteArray::fromBase64(padded.toLatin1());
}

}  // namespace

TelegramAuth::TelegramAuth(QObject* parent) : QObject(parent)
{
    // Older builds kept the pending login next to the nick; the one-time
    // secret does not belong in a plain-text file, so drop the leftovers.
    QSettings store(settingsPath(), QSettings::IniFormat);
    if (store.contains(QStringLiteral("auth/request_id")))
        clearPending();
}

QString TelegramAuth::nick() const
{
    QSettings store(settingsPath(), QSettings::IniFormat);
    return store.value(QStringLiteral("auth/nick")).toString();
}

bool TelegramAuth::pending() const
{
    return !m_pendingId.isEmpty() && QDateTime::currentMSecsSinceEpoch() < m_pendingUntil;
}

QString TelegramAuth::pendingLink() const
{
    return m_pendingLink;
}

QString TelegramAuth::tokenFilePath() const
{
    const QString root = Config::gameRoot();
    if (root.isEmpty())
        return {};
    return QDir(root).filePath(QStringLiteral("config/berryauth-token.json"));
}

void TelegramAuth::start(const QString& nick)
{
    if (m_busy)
        return;

    const QString clean = nick.trimmed();
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_]{3,16}$"));
    if (!valid.match(clean).hasMatch()) {
        emit message(tr("Ник: 3–16 символов, латиница, цифры и _."), true);
        return;
    }

    if (pending()) {
        if (!m_pendingNick.isEmpty() && clean.compare(m_pendingNick, Qt::CaseInsensitive) != 0) {
            emit message(tr("Уже открыт вход для %1. Заверши его или выйди и начни снова.").arg(m_pendingNick), true);
            return;
        }
        if (!openPendingLink()) {
            emit message(tr("Не удалось открыть Telegram. Скопируй ссылку кнопкой ниже."), true);
            return;
        }
        emit message(tr("Telegram открыт — нажмите Start в боте."), false);
        return;
    }

    // The nick is remembered only once the bot confirms it (see poll()): a
    // failed attempt must not make an already valid token look like it belongs
    // to another nick, which would disable the Play button until a new login.
    requestLink(clean);
}

namespace {
/// The pinned, self-signed certificate, built from the DER body ourselves.
///
/// Qt's Schannel backend does not always parse PEM (and a build without the
/// tls/ plugins cannot parse anything), which used to surface as "в сборке нет
/// сертификата сервера входа" on machines where the launcher itself was fine.
/// DER goes through every backend, PEM stays as the last resort.
QSslCertificate pinnedCertificate()
{
    static const QSslCertificate cached = [] {
        const QByteArray pem = Config::pinnedCertificate();
        const QByteArray beginMarker = QByteArrayLiteral("-----BEGIN CERTIFICATE-----");
        const QByteArray endMarker = QByteArrayLiteral("-----END CERTIFICATE-----");
        const int begin = pem.indexOf(beginMarker);
        const int end = pem.indexOf(endMarker);
        if (begin >= 0 && end > begin) {
            QByteArray base64 = pem.mid(begin + beginMarker.size(), end - begin - beginMarker.size());
            base64.replace("\r", "").replace("\n", "").replace(" ", "");
            const QSslCertificate fromDer(QByteArray::fromBase64(base64), QSsl::Der);
            if (!fromDer.isNull())
                return fromDer;
        }
        return QSslCertificate(pem, QSsl::Pem);
    }();
    return cached;
}

/// A TLS failure reads like a network error otherwise, and the two most common
/// causes here are a wrong system clock and a launcher copied out of the zip.
/// The pinned certificate as DER, decoded from the PEM body without asking Qt
/// to build a QSslCertificate. On some machines the certificate parser is the
/// one thing that fails while TLS itself works, and the login must not depend
/// on it.
QByteArray pinnedDerBytes()
{
    static const QByteArray cached = [] {
        const QByteArray pem = Config::pinnedCertificate();
        const QByteArray beginMarker = QByteArrayLiteral("-----BEGIN CERTIFICATE-----");
        const QByteArray endMarker = QByteArrayLiteral("-----END CERTIFICATE-----");
        const int begin = pem.indexOf(beginMarker);
        const int end = pem.indexOf(endMarker);
        auto decode = [](QByteArray body) {
            body.replace("\r", "").replace("\n", "").replace("\t", "").replace(" ", "");
            const QByteArray der = QByteArray::fromBase64(body);
            // A DER certificate always starts with a SEQUENCE tag.
            return der.isEmpty() || static_cast<quint8>(der.at(0)) != 0x30 ? QByteArray() : der;
        };

        if (begin >= 0 && end > begin) {
            QByteArray der = decode(pem.mid(begin + beginMarker.size(), end - begin - beginMarker.size()));
            if (!der.isEmpty())
                return der;
        }
        // Marker lines damaged but the base64 body survived.
        return decode(pem);
    }();
    return cached;
}

QByteArray dechunk(const QByteArray& data)
{
    QByteArray out;
    int pos = 0;
    while (pos < data.size()) {
        const int lineEnd = data.indexOf("\r\n", pos);
        if (lineEnd < 0)
            break;
        bool ok = false;
        const int size = data.mid(pos, lineEnd - pos).toInt(&ok, 16);
        if (!ok || size <= 0)
            break;
        pos = lineEnd + 2;
        out += data.mid(pos, size);
        pos += size + 2;
    }
    return out;
}

bool parseHttpResponse(const QByteArray& raw, int* status, QByteArray* body)
{
    const int headerEnd = raw.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return false;

    const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
    const QList<QByteArray> statusParts = lines.value(0).trimmed().split(' ');
    bool ok = false;
    const int code = statusParts.value(1).toInt(&ok);
    if (!ok || code <= 0)
        return false;

    QByteArray data = raw.mid(headerEnd + 4);
    qint64 length = -1;
    bool chunked = false;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const QByteArray lower = line.toLower();
        if (lower.startsWith("content-length:"))
            length = line.mid(15).trimmed().toLongLong();
        else if (lower.startsWith("transfer-encoding:") && lower.contains("chunked"))
            chunked = true;
    }
    if (chunked)
        data = dechunk(data);
    else if (length >= 0 && data.size() > length)
        data.truncate(static_cast<int>(length));

    *status = code;
    *body = data;
    return true;
}

/// A minimal HTTPS POST that pins the server by its exact DER bytes. This is
/// the fallback for machines where QSslCertificate cannot parse the built-in
/// certificate: the certificate still comes from the handshake, and the body
/// (which may carry the one-time secret) is written only after the peer's DER
/// matched, so a proxy cannot read it.
void rawPinnedPost(const QString& path, const QByteArray& payload,
                   const std::function<void(int, const QByteArray&, const QString&)>& done)
{
    const QByteArray expected = pinnedDerBytes();
    QByteArray expectedSha = Config::pinnedSha256().trimmed().toLower();
    if (expectedSha.size() != 64) {
        // Second copy, right where it is used: even if the certificate constant
        // is unreadable on this build, the login still has a digest to pin.
        static constexpr char PinnedShaFallback[] =
            "e2b3a65dd2c710d3473efce739584fe5a7c442f7ee22cc76f94cf8e24436bbe2";
        expectedSha = QByteArray(PinnedShaFallback).toLower();
    }
    // The digest is the pin now; the PEM is only a fallback. A short or
    // unreadable PEM no longer blocks the login (it used to say "PEM 7 Б").
    if (expectedSha.isEmpty()) {
        qWarning() << "berryauth: no pin at all" << "pem:" << Config::pinnedCertificate().size()
                   << "der:" << expected.size();
        done(0, QByteArray(),
             TelegramAuth::tr("Не удалось проверить сертификат сервера входа. "
                              "Переустанови лаунчер из установщика."));
        return;
    }

    const QUrl url(Config::authApiTls());
    auto* socket = new QSslSocket;
    auto* timer = new QTimer(socket);
    timer->setSingleShot(true);
    timer->setInterval(12000);

    auto finished = std::make_shared<bool>(false);
    auto finish = [socket, timer, finished, done](int code, const QByteArray& data, const QString& error) {
        if (*finished)
            return;
        *finished = true;
        timer->stop();
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        done(code, data, error);
    };

    auto incoming = std::make_shared<QByteArray>();
    QObject::connect(timer, &QTimer::timeout, socket,
                     [finish] { finish(0, QByteArray(), TelegramAuth::tr("сервер входа не ответил")); });
    QObject::connect(socket, &QSslSocket::errorOccurred, socket,
                     [socket, incoming, finish](QAbstractSocket::SocketError) {
                         // The server closes the connection right after its answer
                         // (Connection: close), and Qt reports that close as
                         // RemoteHostClosedError. The body is already buffered by
                         // then, so use it instead of blaming the network.
                         int status = 0;
                         QByteArray body;
                         if (!incoming->isEmpty() && parseHttpResponse(*incoming, &status, &body)) {
                             finish(status, body, QString());
                             return;
                         }
                         finish(0, QByteArray(), socket->errorString());
                     });
    QObject::connect(socket, &QSslSocket::encrypted, socket,
                     [socket, url, path, payload, expected, expectedSha, finish] {
        const QByteArray peer = socket->peerCertificate().toDer();
        if (peer.isEmpty()) {
            qWarning() << "berryauth: the system returned an empty peer certificate";
            finish(0, QByteArray(),
                   TelegramAuth::tr("система не отдала сертификат сервера входа (пустой ответ TLS). "
                                    "Проверь дату и время, антивирус с проверкой HTTPS и переустанови "
                                    "лаунчер из установщика."));
            return;
        }
        // Prefer the digest: it is a short constant, so a damaged certificate
        // text on this machine no longer matters as long as the handshake
        // produced the right certificate.
        const QByteArray peerSha = QCryptographicHash::hash(peer, QCryptographicHash::Sha256).toHex();
        const bool matches = !expectedSha.isEmpty() ? peerSha == expectedSha : peer == expected;
        if (!matches) {
            qWarning() << "berryauth: peer certificate mismatch" << peer.size() << peerSha << expectedSha;
            finish(0, QByteArray(), TelegramAuth::tr("сертификат сервера не совпал с встроенным"));
            return;
        }

        QByteArray request;
        request += "POST " + path.toUtf8() + " HTTP/1.1\r\n";
        request += "Host: " + url.host().toUtf8() + ":" + QByteArray::number(url.port(443)) + "\r\n";
        request += "Content-Type: application/json; charset=utf-8\r\n";
        request += "Content-Length: " + QByteArray::number(static_cast<int>(payload.size())) + "\r\n";
        request += "Connection: close\r\n\r\n";
        request += payload;
        socket->write(request);
        socket->flush();
    });
    QObject::connect(socket, &QSslSocket::readyRead, socket,
                     [socket, incoming] { *incoming += socket->readAll(); });
    QObject::connect(socket, &QSslSocket::disconnected, socket, [incoming, finish] {
        int status = 0;
        QByteArray body;
        if (!parseHttpResponse(*incoming, &status, &body)) {
            finish(0, QByteArray(), TelegramAuth::tr("сервер входа закрыл соединение без ответа"));
            return;
        }
        finish(status, body, QString());
    });

    socket->setPeerVerifyMode(QSslSocket::VerifyNone);
    socket->connectToHostEncrypted(url.host(), static_cast<quint16>(url.port(443)));
    timer->start();
}

QString tlsHintFor(const QString& netError)
{
    const bool tls = netError.contains(QLatin1String("SSL"), Qt::CaseInsensitive)
                     || netError.contains(QLatin1String("TLS"), Qt::CaseInsensitive)
                     || netError.contains(QLatin1String("certificate"), Qt::CaseInsensitive)
                     || netError.contains(QLatin1String("handshake"), Qt::CaseInsensitive)
                     || netError.contains(QStringLiteral("сертификат"), Qt::CaseInsensitive);
    if (!tls)
        return {};
    return TelegramAuth::tr(" Проверь дату и время на компьютере: сертификат сервера действует с 28.11.2026 по "
                            "25.11.2036, и при сбитых часах проверка не проходит. Если время верное — переустанови "
                            "лаунчер, не запускай его из архива.");
}
}  // namespace

void TelegramAuth::postAuth(const QString& path, const QJsonObject& body,
                            const std::function<void(int, const QByteArray&, const QString&)>& done)
{
    // Login secrets travel only over the pinned HTTPS endpoint. There is no
    // relay or plaintext fallback: a downgrade is exactly how someone on the
    // path could read the one-time secret and receive the nick's token. If the
    // handshake fails, the login fails loudly instead.
    const QSslCertificate pinned = pinnedCertificate();
    if (pinned.isNull()) {
        // The certificate parser is the broken part, not TLS: connect with a
        // handshake-only verification and compare the DER bytes directly.
        qWarning() << "berryauth: certificate parser unavailable, using raw pin."
                   << "backend:" << QSslSocket::activeBackend() << "supportsSsl:" << QSslSocket::supportsSsl()
                   << "der:" << pinnedDerBytes().size();
        if (!QSslSocket::supportsSsl()) {
            done(0, QByteArray(),
                 tr("Нет сертификата сервера входа: рядом с лаунчером нет папки tls с модулем Qt. "
                    "Переустанови лаунчер BerryTrip и запускай его из установленной папки."));
            return;
        }
        rawPinnedPost(path, QJsonDocument(body).toJson(QJsonDocument::Compact), done);
        return;
    }

    QNetworkRequest request(QUrl(Config::authApiTls() + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    request.setTransferTimeout(12000);

    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    // Trust nothing but our own certificate: a proxy on the way cannot present
    // its own and read the login secret.
    ssl.setCaCertificates({ pinned });
    ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
    request.setSslConfiguration(ssl);

    auto* reply = APPLICATION->network()->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = stripBom(reply->readAll());
        const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
        reply->deleteLater();
        done(code, data, netError);
    });
}

void TelegramAuth::fetchProfile(const QString& nick,
                                const std::function<void(int, const QByteArray&, const QString&)>& done)
{
    // Не секрет и не меняет аккаунт: только чтение того, что надето на сервере.
    postAuth(QStringLiteral("/profile"), QJsonObject{ { "nick", nick } }, done);
}

void TelegramAuth::requestLink(const QString& nick)
{
    m_busy = true;

    postAuth(QStringLiteral("/auth/link"), QJsonObject{ { "nick", nick } },
             [this, nick](int code, const QByteArray& body, const QString& netError) {
        m_busy = false;

        if (!netError.isEmpty() && code == 0) {
            emit message(tr("Сервер входа недоступен: %1").arg(netError) + tlsHintFor(netError), true);
            return;
        }

        const auto json = QJsonDocument::fromJson(body).object();
        if (code != 200 || !json.value(QStringLiteral("ok")).toBool()) {
            const QString reason = json.value(QStringLiteral("error")).toString(json.value(QStringLiteral("message")).toString());
            emit message(reason.isEmpty() ? tr("Сервер входа ответил ошибкой %1.").arg(code) : reason, true);
            return;
        }

        const QString id = json.value(QStringLiteral("id")).toString();
        const QString secret = json.value(QStringLiteral("secret")).toString();
        const QString link = json.value(QStringLiteral("link")).toString();
        qint64 expires = static_cast<qint64>(json.value(QStringLiteral("expires")).toDouble());
        // The bot API has used both Unix seconds and milliseconds for this
        // field; accept either instead of declaring a fresh link expired.
        if (expires > 0 && expires < 1000000000000LL)
            expires *= 1000;

        const QUrl botLink(link);
        if (id.isEmpty() || secret.isEmpty() || !botLink.isValid() ||
            (botLink.scheme() != QLatin1String("https") && botLink.scheme() != QLatin1String("http")) ||
            botLink.host().compare(QLatin1String("t.me"), Qt::CaseInsensitive) != 0 ||
            expires <= QDateTime::currentMSecsSinceEpoch()) {
            emit message(tr("Сервер выдал некорректную ссылку. Попробуйте ещё раз."), true);
            return;
        }

        m_pendingId = id;
        m_pendingSecret = secret;
        m_pendingNick = nick;
        m_pendingLink = link;
        m_pendingUntil = expires;

        if (openTelegramLink(link)) {
            emit message(tr("Telegram открыт — нажмите Start в боте."), false);
        } else {
            QApplication::clipboard()->setText(link);
            emit message(tr("Не удалось открыть Telegram. Ссылка скопирована — открой её вручную."), true);
        }
    });
}

void TelegramAuth::poll()
{
    if (m_busy)
        return;

    if (m_pendingId.isEmpty() || m_pendingSecret.isEmpty()) {
        emit message(tr("Ссылка входа не найдена."), true);
        return;
    }

    if (QDateTime::currentMSecsSinceEpoch() >= m_pendingUntil) {
        clearPending();
        emit message(tr("Ссылка истекла — начните вход заново."), true);
        return;
    }

    m_busy = true;

    const QJsonObject payload{ { "id", m_pendingId }, { "secret", m_pendingSecret } };
    postAuth(QStringLiteral("/auth/status"), payload,
             [this](int code, const QByteArray& data, const QString& netError) {
        m_busy = false;

        // A blink of the network must not kill a still valid link, but a
        // refused certificate must be said out loud: silence reads as "nothing
        // happens" and the player never learns why.
        if (code == 0) {
            if (!tlsHintFor(netError).isEmpty())
                emit message(tr("Сервер входа недоступен: %1").arg(netError) + tlsHintFor(netError), true);
            return;
        }

        const auto json = QJsonDocument::fromJson(data).object();
        const QString nick = json.value(QStringLiteral("nick")).toString();
        const QString status = json.value(QStringLiteral("status")).toString();

        if (code == 404) {
            clearPending();
            // The server keeps pending links in memory: a restart drops them,
            // and "ссылка не найдена" then reads as if the player did something
            // wrong. Say what most likely happened and what to do.
            emit message(tr("Сервер входа не знает эту ссылку: он перезапускался, пока ждали, или ссылка уже "
                            "использована. Начните вход заново."),
                         true);
            return;
        }
        if (code != 200) {
            emit message(tr("Сервер входа ответил ошибкой %1.").arg(code), true);
            return;
        }

        if (status == QLatin1String("waiting")) {
            emit message(tr("Ждём Start в Telegram…"), false);
            return;
        }

        if (status == QLatin1String("verified")) {
            const QString token = json.value(QStringLiteral("token")).toString();
            if (token.isEmpty()) {
                emit message(tr("Ждём подтверждение в Telegram…"), false);
                return;
            }
            const QString who = nick.isEmpty() ? m_pendingNick : nick;
            if (!writeToken(who, token)) {
                emit message(tr("Не удалось записать токен в сборку."), true);
                return;
            }
            QSettings verified(settingsPath(), QSettings::IniFormat);
            verified.setValue(QStringLiteral("auth/nick"), who);
            clearPending();
            emit message(tr("Вход подтверждён: %1").arg(who), false);
            emit authenticated(who);
            return;
        }

        if (status == QLatin1String("expired")) {
            clearPending();
            emit message(tr("Ссылка истекла — начните вход заново."), true);
            return;
        }

        const QString reason = json.value(QStringLiteral("error")).toString(json.value(QStringLiteral("message")).toString());
        clearPending();
        emit message(reason.isEmpty() ? tr("Вход отклонён.") : reason, true);
    });
}

bool TelegramAuth::openPendingLink()
{
    if (!pending() || m_pendingLink.isEmpty())
        return false;
    return openTelegramLink(m_pendingLink);
}

bool TelegramAuth::openTelegramLink(const QString& link)
{
    const QUrl https(link);
    // Only Telegram links are opened here. Anything else (including a value
    // planted in the config) is ignored instead of being handed to the
    // desktop URL handler.
    if (!https.isValid() || https.scheme() != QLatin1String("https"))
        return false;

    const QString host = https.host().toLower();
    if (host != QLatin1String("t.me") && host != QLatin1String("telegram.me"))
        return false;

    // "killberriesbot?start=..." -> bot name without a trailing slash.
    const QString path = https.path().mid(1);
    const QString bot = path.section(QLatin1Char('/'), 0, 0);
    if (bot.isEmpty())
        return QDesktopServices::openUrl(https);

    const QUrlQuery query(https);
    QString startToken = query.queryItemValue(QStringLiteral("start"));
    if (startToken.isEmpty() && path.contains(QLatin1Char('/')))
        startToken = path.section(QLatin1Char('/'), 1, 1);

    QUrl deep(QStringLiteral("tg://resolve"));
    QUrlQuery deepQuery;
    deepQuery.addQueryItem(QStringLiteral("domain"), bot);
    if (!startToken.isEmpty())
        deepQuery.addQueryItem(QStringLiteral("start"), startToken);
    deep.setQuery(deepQuery);

#ifdef Q_OS_WIN
    // Telegram Desktop requires the double dash before its URI argument.
    // Starting the app directly keeps the full ?start= token; the URL handler
    // used by QDesktopServices sometimes passes only the domain.
    const QString roaming = qEnvironmentVariable("APPDATA");
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    const QStringList candidates{
        local + QStringLiteral("/Programs/Telegram Desktop/Telegram.exe"),
        roaming + QStringLiteral("/Telegram Desktop/Telegram.exe"),
        QStringLiteral("C:/Program Files/Telegram Desktop/Telegram.exe"),
        QStringLiteral("C:/Program Files (x86)/Telegram Desktop/Telegram.exe"),
    };
    for (const QString& executable : candidates) {
        if (executable.isEmpty() || !QFileInfo::exists(executable))
            continue;
        if (QProcess::startDetached(executable, { QStringLiteral("--"), deep.toString(QUrl::FullyEncoded) }))
            return true;
    }
#endif

    // No desktop client: the t.me URL is canonical and keeps ?start= intact.
    return QDesktopServices::openUrl(https);
}

void TelegramAuth::logout()
{
    const QString path = tokenFilePath();
    if (!path.isEmpty()) {
        QFile::remove(path);
        // An older build left its link file next to the token; never resolve
        // that name against the working directory when the path is unknown.
        const QString legacy = QFileInfo(path).dir().filePath(QStringLiteral("berryauth-link.json"));
        if (QFile::exists(legacy))
            QFile::remove(legacy);
    }

    clearPending();
    QSettings store(settingsPath(), QSettings::IniFormat);
    store.remove(QStringLiteral("auth/nick"));
    store.sync();

    emit message(tr("Вы вышли из аккаунта."), false);
}

bool TelegramAuth::writeToken(const QString& nick, const QString& token)
{
    const QString path = tokenFilePath();
    if (path.isEmpty())
        return false;

    QDir().mkpath(QFileInfo(path).absolutePath());

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(QJsonObject{ { "nick", nick }, { "token", token } }).toJson(QJsonDocument::Compact));
    return file.commit();
}

void TelegramAuth::clearPending()
{
    m_pendingId.clear();
    m_pendingSecret.clear();
    m_pendingNick.clear();
    m_pendingLink.clear();
    m_pendingUntil = 0;

    QSettings store(settingsPath(), QSettings::IniFormat);
    store.remove(QStringLiteral("auth/request_id"));
    store.remove(QStringLiteral("auth/request_secret"));
    store.remove(QStringLiteral("auth/request_nick"));
    store.remove(QStringLiteral("auth/request_link"));
    store.remove(QStringLiteral("auth/request_until"));
    store.sync();
}

TokenClaims tokenClaims(const QString& token)
{
    TokenClaims result;
    const QStringList segments = token.split(QLatin1Char('.'));
    for (int i = 0; i < segments.size() && i < 2; ++i) {
        const auto claims = QJsonDocument::fromJson(base64UrlDecode(segments.at(i))).object();
        if (result.nick.isEmpty()) {
            const QString nick = claims.value(QStringLiteral("nick")).toString();
            const double expires = claims.value(QStringLiteral("exp")).toDouble();
            if (!nick.isEmpty() && expires > 0) {
                result.nick = nick;
                result.expires = expires;
            }
        }
        if (result.telegramId == 0) {
            const qint64 id = static_cast<qint64>(claims.value(QStringLiteral("tg")).toDouble());
            if (id > 0)
                result.telegramId = id;
        }
    }
    return result;
}

TelegramAuth::TokenState tokenStateFor(const TokenClaims& claims, qint64 nowMs, const QString& currentNick)
{
    if (claims.nick.isEmpty() || claims.expires <= 0)
        return TelegramAuth::TokenState::Broken;

    if (claims.expires * 1000.0 < static_cast<double>(nowMs))
        return TelegramAuth::TokenState::Expired;

    if (!currentNick.isEmpty() && claims.nick.compare(currentNick, Qt::CaseInsensitive) != 0)
        return TelegramAuth::TokenState::OtherNick;

    return TelegramAuth::TokenState::Ok;
}

TelegramAuth::TokenState TelegramAuth::tokenState() const
{
    const QString path = tokenFilePath();
    if (path.isEmpty())
        return TokenState::None;

    QFile file(path);
    if (!file.exists() || file.size() == 0)
        return TokenState::None;
    if (!file.open(QIODevice::ReadOnly))
        return TokenState::Broken;

    const auto json = QJsonDocument::fromJson(file.readAll()).object();
    const QString token = json.value(QStringLiteral("token")).toString();
    if (token.indexOf(QLatin1Char('.')) <= 0)
        return TokenState::Broken;

    return tokenStateFor(tokenClaims(token), QDateTime::currentMSecsSinceEpoch(), nick());
}

QString TelegramAuth::tokenNick() const
{
    const QString path = tokenFilePath();
    if (path.isEmpty())
        return {};

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("nick")).toString();
}

qint64 TelegramAuth::telegramId() const
{
    const QString path = tokenFilePath();
    if (path.isEmpty())
        return 0;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;

    const QString token = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("token")).toString();
    return tokenClaims(token).telegramId;
}

bool TelegramAuth::useOfflineAccount(const QString& nick)
{
    auto* accounts = APPLICATION->accounts();
    if (!accounts || nick.isEmpty())
        return false;

    // Pick only an offline account. An MSA account with the same profile name
    // must never be selected, otherwise the game would try to refresh it.
    MinecraftAccountPtr account;
    for (int i = 0; i < accounts->count(); ++i) {
        const auto candidate = accounts->at(i);
        if (candidate->accountType() == AccountType::Offline &&
            candidate->profileName().compare(nick, Qt::CaseInsensitive) == 0) {
            account = candidate;
            break;
        }
    }
    if (!account) {
        account = MinecraftAccount::createOffline(nick);
        if (!account)
            return false;
        accounts->addAccount(account);
    }

    accounts->setDefaultAccount(account);
    accounts->saveList();
    return true;
}

}  // namespace berry
