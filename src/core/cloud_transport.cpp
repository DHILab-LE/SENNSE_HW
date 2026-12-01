#include "cloud_transport.h"

#include <Preferences.h>
#include <SPIFFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <mbedtls/bignum.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "mqtt_ca_bundle.h"
#include "network.h"
#include "preferences_utils.h"
#include "thingsboard_client.h"

namespace CloudTransport
{
namespace
{
// TCP connect and TLS handshake limits. A full handshake with an RSA 2048
// certificate takes about 1-2 s on the ESP32; the library default is 120 s.
constexpr uint32_t TLS_CONNECT_TIMEOUT_S = 8U;
constexpr uint32_t TLS_HANDSHAKE_TIMEOUT_S = 12U;
// Time allowed for the first SNTP answer before a TLS handshake after a cold
// boot (the request left when the address was obtained).
constexpr uint32_t TLS_TIME_WAIT_MS = 3000U;

enum class Failure : uint8_t
{
    None,
    Dns,            // server name not resolved
    Tcp,            // no TCP connection (port closed, filtered, timeout)
    TlsHandshake,   // TLS failed before the certificate check (wrong port, alert, timeout)
    TlsCertificate, // certificate not trusted, wrong name or outside its validity dates
    Memory,         // not enough heap for TLS
    Mqtt            // transport up, MQTT CONNECT refused or unanswered
};

Failure lastFailure = Failure::None;
// Set by the client wrappers when the TCP/TLS connection succeeded.
bool transportUp = false;
bool tlsSessionUsed = false;
bool customCaInUse = false;
String caBuffer;
// A rejected certificate is explained after the MQTT client returned, with a
// shallower stack than inside the handshake.
bool diagnosisPending = false;
IPAddress diagnosisIp;
uint16_t diagnosisPort = 0U;

const char *failureName(Failure failure)
{
    switch (failure)
    {
    case Failure::Dns: return "DNS lookup failed";
    case Failure::Tcp: return "no TCP connection";
    case Failure::TlsHandshake: return "TLS handshake failed";
    case Failure::TlsCertificate: return "server certificate rejected";
    case Failure::Memory: return "not enough memory for TLS";
    case Failure::Mqtt: return "MQTT connection refused";
    default: return "none";
    }
}

bool isIpLiteral(const char *host)
{
    IPAddress ip;
    return host != nullptr && ip.fromString(host);
}

// Built-in roots plus the custom CA from SPIFFS, if it parses.
const char *trustedCaPem()
{
    caBuffer = MQTT_BUILTIN_CA_PEM;
    customCaInUse = false;
    const String custom = loadMqttCaCert();
    if (custom.length() > 0)
    {
        mbedtls_x509_crt test;
        mbedtls_x509_crt_init(&test);
        const int ret = mbedtls_x509_crt_parse(&test, reinterpret_cast<const unsigned char *>(custom.c_str()),
                                               custom.length() + 1U);
        mbedtls_x509_crt_free(&test);
        if (ret == 0)
        {
            caBuffer += "\n";
            caBuffer += custom;
            customCaInUse = true;
        }
        else
        {
            Serial.printf("[MQTT] Custom CA certificate ignored: it does not parse (mbedTLS %d)\n", ret);
        }
    }
    return caBuffer.c_str();
}

// Days since 1970-01-01 of a civil date (proleptic Gregorian calendar).
int64_t daysFromCivil(int year, int month, int day)
{
    year -= month <= 2 ? 1 : 0;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const int64_t yoe = year - era * 400;
    const int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t x509TimeToEpoch(const mbedtls_x509_time &t)
{
    return daysFromCivil(t.year, t.mon, t.day) * 86400 + t.hour * 3600 + t.min * 60 + t.sec;
}

void logCertificate(const char *prefix, const mbedtls_x509_crt *crt)
{
    static char subject[160];
    static char issuer[160];
    mbedtls_x509_dn_gets(subject, sizeof(subject), &crt->subject);
    mbedtls_x509_dn_gets(issuer, sizeof(issuer), &crt->issuer);
    Serial.printf("%s subject: %s\n", prefix, subject);
    Serial.printf("%s issuer:  %s\n", prefix, issuer);
    Serial.printf("%s valid %04d-%02d-%02d .. %04d-%02d-%02d\n", prefix, crt->valid_from.year, crt->valid_from.mon,
                  crt->valid_from.day, crt->valid_to.year, crt->valid_to.mon, crt->valid_to.day);
}

/**
 * @brief Explains a rejected certificate. Once per boot.
 *
 * Opens a second TLS connection WITHOUT verification only to read the
 * certificate chain the server presents, prints it and verifies it offline
 * against the trusted CAs to get the exact reason (unknown CA, name mismatch,
 * ...). The connection is closed right after the handshake: no MQTT packet,
 * no token and no data are sent on it.
 */
void diagnoseCertificate(const char *host, const IPAddress &ip, uint16_t port)
{
    static bool done = false;
    if (done)
        return;
    done = true;

    WiFiClientSecure probe;
    probe.setInsecure(); // diagnostics only: the connection carries no data
    probe.setTimeout(TLS_CONNECT_TIMEOUT_S);
    probe.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
    if (!probe.connect(ip, port, host, nullptr, nullptr, nullptr))
    {
        Serial.println("[MQTT] Certificate diagnostics: could not read the server certificate");
        return;
    }
    const mbedtls_x509_crt *peer = probe.getPeerCertificate();
    if (peer == nullptr)
    {
        probe.stop();
        Serial.println("[MQTT] Certificate diagnostics: the server sent no certificate");
        return;
    }
    Serial.println("[MQTT] Certificate chain presented by the server:");
    int index = 0;
    for (const mbedtls_x509_crt *crt = peer; crt != nullptr && crt->raw.len > 0 && index < 4; crt = crt->next, ++index)
    {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "[MQTT]  #%d", index);
        logCertificate(prefix, crt);
    }

    mbedtls_x509_crt trusted;
    mbedtls_x509_crt_init(&trusted);
    const char *pem = trustedCaPem();
    mbedtls_x509_crt_parse(&trusted, reinterpret_cast<const unsigned char *>(pem), strlen(pem) + 1U);
    uint32_t flags = 0;
    mbedtls_x509_crt_verify(const_cast<mbedtls_x509_crt *>(peer), &trusted, nullptr, host, &flags, nullptr, nullptr);
    mbedtls_x509_crt_free(&trusted);
    probe.stop();

    if (flags == 0)
    {
        Serial.println("[MQTT] Offline check of that chain: OK (the rejection came from the validity dates "
                       "or the server changed meanwhile)");
        return;
    }
    static char info[320];
    mbedtls_x509_crt_verify_info(info, sizeof(info), "[MQTT]   ! ", flags);
    Serial.print("[MQTT] Why it is rejected:\n");
    Serial.print(info);
    if ((flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) != 0U)
        Serial.println("[MQTT] Hint: the issuing CA is not trusted. Built-in roots: Let's Encrypt ISRG Root X1/X2; "
                       "for a self-signed development server install its CA in the portal (Server CA certificate).");
    if ((flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) != 0U)
    {
        Serial.printf("[MQTT] Hint: the certificate does not name '%s'.%s\n", host,
                      isIpLiteral(host) ? " The server is set as an IP address: this mbedTLS matches only DNS names "
                                          "(SAN DNS or CN), so use the server's host name, or a certificate whose "
                                          "SAN lists the address also as a DNS name."
                                        : "");
    }
}

// Plain MQTT: records the outcome so that a refused MQTT CONNECT can be told
// apart from a closed port.
class PlainClient : public WiFiClient
{
public:
    int connect(const char *host, uint16_t port) override
    {
        IPAddress ip;
        if (!WiFi.hostByName(host, ip))
        {
            lastFailure = Failure::Dns;
            return 0;
        }
        return connect(ip, port);
    }

    int connect(IPAddress ip, uint16_t port) override
    {
        const int ok = WiFiClient::connect(ip, port);
        if (ok)
            transportUp = true;
        else
            lastFailure = Failure::Tcp;
        return ok;
    }
};

// MQTT over TLS with mandatory server verification.
class TlsClient : public WiFiClientSecure
{
public:
    TlsClient()
    {
        setTimeout(TLS_CONNECT_TIMEOUT_S);
        setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
    }

    int connect(const char *host, uint16_t port) override
    {
        IPAddress ip;
        if (!WiFi.hostByName(host, ip))
        {
            lastFailure = Failure::Dns;
            return 0;
        }

        // mbedTLS here is built without MBEDTLS_HAVE_TIME_DATE: it verifies the
        // chain and the name but never the validity dates. They are checked
        // below, once the clock is trusted (NTP after a cold boot).
        const bool clockTrusted = waitForTimeSync(TLS_TIME_WAIT_MS);
        const uint32_t heapBefore = ESP.getFreeHeap();
        const uint32_t startMs = millis();
        const char *ca = trustedCaPem();
        if (WiFiClientSecure::connect(ip, port, host, ca, nullptr, nullptr) == 0)
        {
            classifyError(host, ip, port, static_cast<uint32_t>(millis() - startMs), heapBefore);
            return 0;
        }

        if (!checkValidityDates(clockTrusted))
        {
            stop();
            lastFailure = Failure::TlsCertificate;
            return 0;
        }

        transportUp = true;
        tlsSessionUsed = true;
        Serial.printf("[MQTT] TLS session up in %lu ms (%s, %s, CA %s); free heap %u -> %u bytes, "
                      "loop stack never below %u bytes free\n",
                      static_cast<unsigned long>(millis() - startMs), mbedtls_ssl_get_version(&sslclient->ssl_ctx),
                      mbedtls_ssl_get_ciphersuite(&sslclient->ssl_ctx), customCaInUse ? "built-in + custom" : "built-in",
                      static_cast<unsigned>(heapBefore), static_cast<unsigned>(ESP.getFreeHeap()),
                      static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
        return 1;
    }

    int connect(IPAddress ip, uint16_t port) override
    {
        // The MQTT client always passes the host name; keep the name check
        // meaningful if an address is ever passed.
        return connect(ip.toString().c_str(), port);
    }

private:
    bool checkValidityDates(bool clockTrusted)
    {
        const mbedtls_x509_crt *peer = getPeerCertificate();
        if (peer == nullptr)
            return true;
        if (!clockTrusted)
        {
            Serial.println("[MQTT] Clock not synchronized yet: certificate dates not checked this time "
                           "(chain and name were verified)");
            return true;
        }
        const int64_t now = static_cast<int64_t>(time(nullptr));
        const int64_t notBefore = x509TimeToEpoch(peer->valid_from);
        const int64_t notAfter = x509TimeToEpoch(peer->valid_to);
        // One hour of tolerance for a certificate issued just now.
        if (now + 3600 < notBefore || now > notAfter)
        {
            Serial.printf("[MQTT] TLS: server certificate %s (valid %04d-%02d-%02d .. %04d-%02d-%02d)\n",
                          now > notAfter ? "EXPIRED" : "NOT YET VALID", peer->valid_from.year, peer->valid_from.mon,
                          peer->valid_from.day, peer->valid_to.year, peer->valid_to.mon, peer->valid_to.day);
            return false;
        }
        const int64_t daysLeft = (notAfter - now) / 86400;
        if (daysLeft < 10)
            Serial.printf("[MQTT] WARNING: the server certificate expires in %ld day(s)\n", static_cast<long>(daysLeft));
        return true;
    }

    void classifyError(const char *host, const IPAddress &ip, uint16_t port, uint32_t elapsedMs, uint32_t heapBefore)
    {
        char text[100];
        const int code = lastError(text, sizeof(text));
        switch (code)
        {
        case MBEDTLS_ERR_X509_CERT_VERIFY_FAILED:
            lastFailure = Failure::TlsCertificate;
            break;
        case MBEDTLS_ERR_SSL_ALLOC_FAILED:
        case MBEDTLS_ERR_X509_ALLOC_FAILED:
        case MBEDTLS_ERR_MPI_ALLOC_FAILED:
            lastFailure = Failure::Memory;
            break;
        case -1:
            // start_ssl_client() returns -1 both for socket errors and for a
            // handshake timeout.
            lastFailure = elapsedMs >= TLS_HANDSHAKE_TIMEOUT_S * 1000U ? Failure::TlsHandshake : Failure::Tcp;
            break;
        default:
            lastFailure = Failure::TlsHandshake;
            break;
        }

        Serial.printf("[MQTT] TLS connection to %s:%u FAILED after %lu ms: %s", host, static_cast<unsigned>(port),
                      static_cast<unsigned long>(elapsedMs), failureName(lastFailure));
        if (code != -1)
            Serial.printf(" (mbedTLS -0x%04X: %s)", static_cast<unsigned>(-code), text);
        Serial.println();

        switch (lastFailure)
        {
        case Failure::TlsCertificate:
            diagnosisPending = true;
            diagnosisIp = ip;
            diagnosisPort = port;
            break;
        case Failure::Memory:
            Serial.printf("[MQTT] Free heap %u bytes, largest block %u bytes (TLS needs about 45 KB)\n",
                          static_cast<unsigned>(heapBefore), static_cast<unsigned>(ESP.getMaxAllocHeap()));
            break;
        case Failure::TlsHandshake:
        case Failure::Tcp:
            if (port == 1883U || port == 1884U)
                Serial.println("[MQTT] Hint: 1883/1884 are plain MQTT ports; the TLS port is normally 8883/8884");
            else if (code == MBEDTLS_ERR_SSL_CONN_EOF || code == MBEDTLS_ERR_NET_CONN_RESET ||
                     code == MBEDTLS_ERR_SSL_INVALID_RECORD)
                Serial.println("[MQTT] Hint: the server closed the connection during the handshake: "
                               "is TLS enabled on this port?");
            else if (code == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE)
                Serial.println("[MQTT] Hint: the server refused the handshake (TLS version, cipher or server name)");
            break;
        default:
            break;
        }
    }
};

PlainClient plainTransport;
TlsClient tlsTransport;

// ---- Remote transport change (shared attributes) ----

constexpr const char *REMOTE_NAMESPACE = "mqtt_xport";
// Failed connections with the new settings before they are rolled back.
// Wi-Fi tries 3 times per session (only once after a certificate error), so a
// closed port reverts within the first session and a rejected certificate
// within three sessions (the queue in NVS holds 5 samples).
constexpr uint8_t TRIAL_MAX_FAILURES = 3U;

struct RemoteState
{
    bool loaded;
    bool pending;          // a trial is running; fallback* hold the last working settings
    bool fallbackTls;
    uint16_t fallbackPort;
    char fallbackServer[sizeof(DeviceConfig::thingsBoardServer)];
    uint32_t requestHash;  // trial being run
    uint32_t rejectedHash; // request that failed while the fallback worked: not applied again
    uint8_t failures;
    char status[48];
};
RemoteState remote = {};

uint32_t settingsHash(bool tls, uint16_t port, const char *server)
{
    uint32_t h = 2166136261U; // FNV-1a
    auto mix = [&h](uint8_t byte) { h = (h ^ byte) * 16777619U; };
    mix(tls ? 1U : 0U);
    mix(static_cast<uint8_t>(port >> 8));
    mix(static_cast<uint8_t>(port & 0xFFU));
    for (const char *p = server; *p != '\0'; ++p)
        mix(static_cast<uint8_t>(*p));
    return h;
}

void loadRemoteState()
{
    if (remote.loaded)
        return;
    remote = {};
    remote.loaded = true;
    Preferences prefs;
    if (!beginPreferencesReadOnlyIfPresent(prefs, REMOTE_NAMESPACE))
        return; // never written: nothing pending
    remote.pending = prefs.getUChar("pending", 0U) != 0U;
    remote.fallbackTls = prefs.getUChar("fbTls", 0U) != 0U;
    remote.fallbackPort = prefs.getUShort("fbPort", 0U);
    prefs.getString("fbSrv", remote.fallbackServer, sizeof(remote.fallbackServer));
    remote.requestHash = prefs.getULong("reqHash", 0U);
    remote.rejectedHash = prefs.getULong("rejHash", 0U);
    remote.failures = prefs.getUChar("fails", 0U);
    prefs.getString("status", remote.status, sizeof(remote.status));
    prefs.end();
    if (remote.pending && (remote.fallbackPort == 0U || remote.fallbackServer[0] == '\0'))
        remote.pending = false; // incomplete record: ignore
}

void saveRemoteState()
{
    Preferences prefs;
    if (!prefs.begin(REMOTE_NAMESPACE, false))
    {
        Serial.println("[MQTT] ERROR: cannot store the transport change state");
        return;
    }
    prefs.putUChar("pending", remote.pending ? 1U : 0U);
    prefs.putUChar("fbTls", remote.fallbackTls ? 1U : 0U);
    prefs.putUShort("fbPort", remote.fallbackPort);
    prefs.putString("fbSrv", remote.fallbackServer);
    prefs.putULong("reqHash", remote.requestHash);
    prefs.putULong("rejHash", remote.rejectedHash);
    prefs.putUChar("fails", remote.failures);
    prefs.putString("status", remote.status);
    prefs.end();
}

void setStatus(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(remote.status, sizeof(remote.status), format, args);
    va_end(args);
}

const char *transportLabel(bool tls)
{
    return tls ? "tls" : "plain";
}

bool attempt()
{
    lastFailure = Failure::None;
    transportUp = false;
    const bool tls = deviceConfig.thingsBoardTls;
    mqttClient.set_client(tls ? static_cast<Client &>(tlsTransport) : static_cast<Client &>(plainTransport));
    if (tls && isIpLiteral(deviceConfig.thingsBoardServer))
    {
        static bool warned = false;
        if (!warned)
            Serial.println("[MQTT] Note: TLS with the server set as an IP address works only if the certificate "
                           "names that address as a DNS name; public CAs need the host name");
        warned = true;
    }

    diagnosisPending = false;
    if (tb->connect(deviceConfig.thingsBoardServer, deviceConfig.thingsBoardToken, deviceConfig.thingsBoardPort))
        return true;

    if (diagnosisPending)
    {
        diagnosisPending = false;
        diagnoseCertificate(deviceConfig.thingsBoardServer, diagnosisIp, diagnosisPort);
    }
    if (lastFailure == Failure::None)
        lastFailure = transportUp ? Failure::Mqtt : Failure::Tcp;
    if (lastFailure == Failure::Mqtt)
    {
        Serial.printf("[MQTT] Server reached (%s) but the MQTT connection was refused or not answered: "
                      "check the device token%s\n",
                      transportLabel(tls),
                      (!tls && (deviceConfig.thingsBoardPort == 8883U || deviceConfig.thingsBoardPort == 8884U))
                          ? "; 8883/8884 are TLS ports while TLS is off"
                          : "");
    }
    else if (!tls)
    {
        Serial.printf("[MQTT] Plain connection FAILED: %s\n", failureName(lastFailure));
    }
    return false;
}

void restoreFallback()
{
    deviceConfig.thingsBoardTls = remote.fallbackTls;
    deviceConfig.thingsBoardPort = remote.fallbackPort;
    strlcpy(deviceConfig.thingsBoardServer, remote.fallbackServer, sizeof(deviceConfig.thingsBoardServer));
    saveConfig();
}

bool parseBool(JsonVariantConst value, bool &out)
{
    if (value.is<bool>())
    {
        out = value.as<bool>();
        return true;
    }
    if (value.is<long>())
    {
        out = value.as<long>() != 0;
        return true;
    }
    const char *text = value.as<const char *>();
    if (text == nullptr)
        return false;
    if (strcasecmp(text, "true") == 0 || strcmp(text, "1") == 0)
        out = true;
    else if (strcasecmp(text, "false") == 0 || strcmp(text, "0") == 0)
        out = false;
    else
        return false;
    return true;
}

bool parsePort(JsonVariantConst value, uint16_t &out)
{
    long port = 0;
    if (value.is<long>())
        port = value.as<long>();
    else if (value.as<const char *>() != nullptr)
        port = strtol(value.as<const char *>(), nullptr, 10);
    if (port < 1 || port > 65535)
        return false;
    out = static_cast<uint16_t>(port);
    return true;
}
} // namespace

Client &plainClient()
{
    return plainTransport;
}

bool connect()
{
    if (tb == nullptr)
        return false;
    loadRemoteState();

    // During a trial the attempt is counted before it is made, so that a crash
    // or a power loss during the new connection also counts as a failure.
    if (remote.pending)
    {
        remote.failures++;
        setStatus("trial %s:%u, attempt %u", transportLabel(deviceConfig.thingsBoardTls),
                  static_cast<unsigned>(deviceConfig.thingsBoardPort), static_cast<unsigned>(remote.failures));
        saveRemoteState();
    }

    const bool ok = remote.pending && remote.failures > TRIAL_MAX_FAILURES ? false : attempt();
    if (!remote.pending)
        return ok;

    if (ok)
    {
        remote.pending = false;
        remote.failures = 0U;
        setStatus("ok %s:%u", transportLabel(deviceConfig.thingsBoardTls),
                  static_cast<unsigned>(deviceConfig.thingsBoardPort));
        saveRemoteState();
        Serial.printf("[MQTT] Transport change confirmed (%s, port %u)\n",
                      transportLabel(deviceConfig.thingsBoardTls), static_cast<unsigned>(deviceConfig.thingsBoardPort));
        return true;
    }

    if (remote.failures < TRIAL_MAX_FAILURES)
    {
        setStatus("trial %s:%u, %u failed", transportLabel(deviceConfig.thingsBoardTls),
                  static_cast<unsigned>(deviceConfig.thingsBoardPort), static_cast<unsigned>(remote.failures));
        saveRemoteState();
        Serial.printf("[MQTT] New transport settings failed %u/%u time(s)\n", static_cast<unsigned>(remote.failures),
                      static_cast<unsigned>(TRIAL_MAX_FAILURES));
        return false;
    }

    // Roll back to the last working settings and try them right away. More
    // counted attempts than the limit mean the earlier ones never returned
    // (crash or power loss during the connection).
    const char *reason = remote.failures > TRIAL_MAX_FAILURES ? "connection never completed" : failureName(lastFailure);
    Serial.printf("[MQTT] New transport settings failed %u times (%s): restoring %s, port %u\n",
                  static_cast<unsigned>(remote.failures), reason,
                  transportLabel(remote.fallbackTls), static_cast<unsigned>(remote.fallbackPort));
    const uint32_t failedHash = remote.requestHash;
    remote.pending = false;
    remote.failures = 0U;
    restoreFallback();
    const bool fallbackOk = attempt();
    // Only a request that failed while the old settings work is blocked: if
    // both fail the server is probably down, and the same request is tried
    // again once the node reaches the server and reads it.
    remote.rejectedHash = fallbackOk ? failedHash : 0U;
    setStatus("reverted: %s", reason);
    saveRemoteState();
    return fallbackOk;
}

bool lastFailureRetryable()
{
    return lastFailure != Failure::TlsCertificate;
}

void noteSessionEnd()
{
    if (!tlsSessionUsed)
        return;
    tlsSessionUsed = false;
    Serial.printf("[MQTT] TLS session closed; lowest free heap since boot %u bytes\n",
                  static_cast<unsigned>(ESP.getMinFreeHeap()));
}

bool applyRemoteRequest(JsonObjectConst const &data)
{
    const bool hasTls = data.containsKey("mqttTls");
    const bool hasPort = data.containsKey("mqttPort");
    const bool hasServer = data.containsKey("mqttServer");
    if (!hasTls && !hasPort && !hasServer)
        return false;
    loadRemoteState();

    bool tls = deviceConfig.thingsBoardTls;
    if (hasTls && !parseBool(data["mqttTls"], tls))
    {
        Serial.println("  mqttTls ignored: not a boolean");
        tls = deviceConfig.thingsBoardTls;
    }
    uint16_t port = 0U;
    if (hasPort && !parsePort(data["mqttPort"], port))
        Serial.println("  mqttPort ignored: not a port number (1-65535)");
    if (port == 0U)
        port = tls != deviceConfig.thingsBoardTls ? mqttPortForTransport(tls, deviceConfig.thingsBoardPort)
                                                  : deviceConfig.thingsBoardPort;
    char server[sizeof(DeviceConfig::thingsBoardServer)];
    strlcpy(server, deviceConfig.thingsBoardServer, sizeof(server));
    if (hasServer)
    {
        const char *value = data["mqttServer"].as<const char *>();
        if (value != nullptr && value[0] != '\0' && strlen(value) < sizeof(server))
            strlcpy(server, value, sizeof(server));
        else
            Serial.println("  mqttServer ignored: empty, not a string or longer than 63 characters");
    }

    const uint32_t hash = settingsHash(tls, port, server);
    const bool same = tls == deviceConfig.thingsBoardTls && port == deviceConfig.thingsBoardPort &&
                      strcmp(server, deviceConfig.thingsBoardServer) == 0;
    if (same)
    {
        // The platform asks for what the node already uses: a block on an
        // older request is no longer relevant.
        if (remote.rejectedHash != 0U)
        {
            remote.rejectedHash = 0U;
            saveRemoteState();
        }
        return false;
    }
    if (hash == remote.rejectedHash)
    {
        Serial.printf("  MQTT transport request (%s, port %u) ignored: it failed before (%s); change it to retry\n",
                      transportLabel(tls), static_cast<unsigned>(port), remote.status);
        return false;
    }

    // This session is connected with the current settings, so they work:
    // they become the fallback.
    remote.pending = true;
    remote.fallbackTls = deviceConfig.thingsBoardTls;
    remote.fallbackPort = deviceConfig.thingsBoardPort;
    strlcpy(remote.fallbackServer, deviceConfig.thingsBoardServer, sizeof(remote.fallbackServer));
    remote.requestHash = hash;
    remote.failures = 0U;
    setStatus("trial %s:%u", transportLabel(tls), static_cast<unsigned>(port));
    saveRemoteState();

    Serial.printf("  MQTT transport: %s port %u -> %s port %u%s (from the next session; restored after %u failed "
                  "connections)\n",
                  transportLabel(deviceConfig.thingsBoardTls), static_cast<unsigned>(deviceConfig.thingsBoardPort),
                  transportLabel(tls), static_cast<unsigned>(port),
                  strcmp(server, deviceConfig.thingsBoardServer) != 0 ? ", new server" : "",
                  static_cast<unsigned>(TRIAL_MAX_FAILURES));
    deviceConfig.thingsBoardTls = tls;
    deviceConfig.thingsBoardPort = port;
    strlcpy(deviceConfig.thingsBoardServer, server, sizeof(deviceConfig.thingsBoardServer));
    return true;
}

void resetRemoteState()
{
    remote = {};
    remote.loaded = true;
    Preferences prefs;
    if (prefs.begin(REMOTE_NAMESPACE, false))
    {
        prefs.clear();
        prefs.end();
    }
}

const char *remoteStatus()
{
    loadRemoteState();
    return remote.status;
}

const char *caSource()
{
    return SPIFFS.exists(SPIFFS_MQTT_CA_FILE) ? "builtin+custom" : "builtin";
}
} // namespace CloudTransport
