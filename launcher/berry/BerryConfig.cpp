// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryConfig.h"

#include <QDir>

#include "BuildConfig.h"

#include "Application.h"
#include "InstanceList.h"
#include "minecraft/MinecraftInstance.h"

namespace berry {

namespace {
constexpr auto InstanceId = "BerryTrip";
constexpr auto ServerHost = "135.181.126.167";
constexpr quint16 ServerPort = 25737;
// --- Where BerryTrip lives -------------------------------------------------
// Hosting is only GitHub and our own VPS. Nothing here points at a hosted
// service we do not run ourselves.
//
//   pack     GitHub Pages (repo evilvalue/berry, main branch)
//   releases GitHub Releases (repo evilvalue/prism-berry, tag vX.Y.Z)
//   server   135.181.126.167 — game 25737, berryauth TLS/HTTP 25712
//   bot      @killberriesbot (Telegram)
constexpr auto PackBaseUrl = "https://evilvalue.github.io/berry/";
// The mod serves HTTPS itself on its own port. The certificate is self-signed,
// so the launcher trusts exactly this one and nothing else.
constexpr auto AuthApiTlsUrl = "https://135.181.126.167:25712";
constexpr auto AuthApiPinnedPem = R"CERT(-----BEGIN CERTIFICATE-----
MIIDSzCCAjOgAwIBAgIUUlW2AonVnX1RTHt9b4FJY7bE/T4wDQYJKoZIhvcNAQEL
BQAwGTEXMBUGA1UEAwwOYmVycnl0cmlwLWF1dGgwHhcNMjYxMTI4MDcwNjI0WhcN
MzYxMTI1MDcwNjI0WjAZMRcwFQYDVQQDDA5iZXJyeXRyaXAtYXV0aDCCASIwDQYJ
KoZIhvcNAQEBBQADggEPADCCAQoCggEBALLivo8lTt5KgguXlEcHSDfEDqOcSfw8
lACw3EiI5pUdOZCr7jVMvAsK+t0boQ6s58NI7ue1YJmvyHdne9LcfyrbIi506OMT
oSLIrW+G2sBmTUjSTnz7MQ+q0Gh0fsEQtWULKsdYEpq7ryQCCTI0sez/xcsH7F+R
RfWU844pRdRpX3ONLKrtlu4aIddCB+gOgkxeEi2CQg1ULhtIifMyTtvj2NnLWxvz
AW0r9Pgt4fofBygOx6ItqkT51cQzMZP0FQPgFebMT34YTVS0LiheKIylzkU+p9Ln
q/K/LXoHw8ZqqPwhw3P059f3YZB2FEMfYqbFrGhw/cyaQEe0eKj5CWsCAwEAAaOB
ijCBhzAdBgNVHQ4EFgQUoVyJOrj5FZpA1hfgstPjNq/8bJQwHwYDVR0jBBgwFoAU
oVyJOrj5FZpA1hfgstPjNq/8bJQwDwYDVR0RBAgwBocEh7V+pzAPBgNVHRMBAf8E
BTADAQH/MA4GA1UdDwEB/wQEAwICpDATBgNVHSUEDDAKBggrBgEFBQcDATANBgkq
hkiG9w0BAQsFAAOCAQEANWeD4CGUYDPF4hz50VGSrXwtc8X8KP321RVvPm81dz5K
FtClRz2IaWrNrNgq8iNgQhz8sbZsiUnWLegEylx8gWxx1F4cRUUPyggNR8C3Ke1j
YwIGvTOH+tyk9o48cqJ2bO94mcggz0fPqAOrbagT02XRRKNEp/T+YaegxC1dyGUQ
G/HoBoXbjEjviJDHABHeL5pf1EafyUv1JAWw/62KWUL8pAfJYDORapVI1YRrDEVf
42MzonfrW1X3tZVvUenAWOqJ/dVjw3oCfzevXAuNL87TT+LHeh0wxd7TFXy+NJTK
rR7GdiO9Rc1JRuaBp2/Od2ROspsp2tQYZRAoG57aWw==
-----END CERTIFICATE-----)CERT";
// Used only if the mod was not updated yet: the relay, then bare HTTP.
// SHA-256 of AuthApiPinnedPem. Kept as its own constant on purpose: when the
// certificate text cannot be parsed on a player's machine, the login still
// verifies the handshake against this digest.
constexpr auto AuthApiPinnedSha256 =
    "e2b3a65dd2c710d3473efce739584fe5a7c442f7ee22cc76f94cf8e24436bbe2";
// Plain HTTP on the same port, used only when TLS cannot be established at all
// (no TLS backend, or an older mod without the HTTPS listener).
constexpr auto AuthApiDirectUrl = "http://135.181.126.167:25712";
}  // namespace

QString Config::version()
{
    // Taken from the build itself: a hand-written version here silently drifts
    // from the release and makes the updater reinstall the same build forever.
    return BuildConfig.versionString();
}

QString Config::instanceId()
{
    return QString::fromLatin1(InstanceId);
}

QString Config::instanceName()
{
    return instanceId();
}

QString Config::serverHost()
{
    return QString::fromLatin1(ServerHost);
}

quint16 Config::serverPort()
{
    return ServerPort;
}

QString Config::serverAddress()
{
    return QStringLiteral("%1:%2").arg(serverHost()).arg(serverPort());
}

QString Config::authApiDirect()
{
    return QString::fromLatin1(AuthApiDirectUrl);
}

QString Config::authApiTls()
{
    return QString::fromLatin1(AuthApiTlsUrl);
}

QByteArray Config::pinnedCertificate()
{
    // QByteArray(const char*) measures with strlen. sizeof() is wrong here: on
    // some builds the constant arrives as a pointer, sizeof gives 8 and the
    // certificate reads as 7 bytes ("PEM 7 B"), which blocked the login.
    return QByteArray(AuthApiPinnedPem);
}

QByteArray Config::pinnedSha256()
{
    return QByteArray(AuthApiPinnedSha256);
}

namespace {
/// BERRY_PACK_BASE lets the update path run against a local test pack; the
/// shipped build always uses the real one.
QString s_packBaseOverride;

QString packBaseUrl()
{
    const QString custom = qEnvironmentVariable("BERRY_PACK_BASE");
    if (!custom.isEmpty())
        return custom.endsWith(QLatin1Char('/')) ? custom : custom + QLatin1Char('/');
    if (!s_packBaseOverride.isEmpty())
        return s_packBaseOverride;
    return QString::fromLatin1(PackBaseUrl);
}
}  // namespace

QString Config::packBaseUrlValue()
{
    return packBaseUrl();
}

void Config::setPackBaseUrl(const QString& base)
{
    s_packBaseOverride = base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/');
}

QUrl Config::packIndexUrl()
{
    return QUrl(packBaseUrl() + QStringLiteral("index.toml"));
}

QUrl Config::packFileUrl(const QString& relativePath)
{
    // Packwiz paths are relative to the pack root and may contain spaces.
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(relativePath, QByteArrayLiteral("/")));
    return QUrl(packBaseUrl() + encoded);
}

QString Config::instancesRoot()
{
    auto* list = APPLICATION ? APPLICATION->instances() : nullptr;
    return list ? list->primaryDir() : QString();
}

QString Config::instanceRoot()
{
    const QString root = instancesRoot();
    return root.isEmpty() ? QString() : QDir(root).filePath(instanceId());
}

QString Config::gameRoot()
{
    // Test hook: lets the update path run against a plain folder, without a
    // full launcher profile and a provisioned instance.
    const QString override = qEnvironmentVariable("BERRY_GAME_ROOT");
    if (!override.isEmpty())
        return override;

    auto* list = APPLICATION ? APPLICATION->instances() : nullptr;
    if (list) {
        if (auto* instance = list->getInstanceById(instanceId()))
            return instance->gameRoot();
    }
    const QString root = instanceRoot();
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("minecraft"));
}

}  // namespace berry
