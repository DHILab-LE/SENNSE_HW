/**
 * @file wifi_eap_probe.cpp
 * @brief Bench probe for WPA2-Enterprise networks. Not part of the firmware.
 *
 * Built only by tools/wifi_eap_probe/build.sh, in a temporary copy of the
 * sources, with the credentials of local/eap_probe_credentials.h (a local,
 * git-ignored file). The image contains those credentials: it must never be
 * distributed or published as an OTA package.
 *
 * At every start the probe scans for the SSID, then tries the EAP methods the
 * ESP32 supplicant supports, one attempt each, and stops at the first that
 * obtains an address. Passwords are never printed.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <esp_wifi.h>
#include <esp_wpa2.h>

#include "eap_probe_credentials.h"

#ifndef EAP_PROBE_HOST
#define EAP_PROBE_HOST ""
#endif
#ifndef EAP_PROBE_PORT
#define EAP_PROBE_PORT 1883
#endif

namespace
{
constexpr uint32_t ATTEMPT_TIMEOUT_MS = 20000U;
constexpr size_t MAX_REASONS = 8U;

struct Account
{
    const char *user;
    const char *pass;
};

struct Method
{
    const char *name;
    bool ttls;
    esp_eap_ttls_phase2_types phase2;
    bool anonymousOuter;
};

const Account ACCOUNTS[] = {
    {EAP_PROBE_USER_1, EAP_PROBE_PASS_1},
    {EAP_PROBE_USER_2, EAP_PROBE_PASS_2},
};

// Most likely first; one attempt each, to keep failed logins few.
const Method METHODS[] = {
    {"PEAP/MSCHAPv2", false, ESP_EAP_TTLS_PHASE2_MSCHAPV2, false},
    {"TTLS/PAP", true, ESP_EAP_TTLS_PHASE2_PAP, false},
    {"TTLS/MSCHAPv2", true, ESP_EAP_TTLS_PHASE2_MSCHAPV2, false},
    {"PEAP/MSCHAPv2, outer identity 'anonymous'", false, ESP_EAP_TTLS_PHASE2_MSCHAPV2, true},
    {"TTLS/PAP, outer identity 'anonymous'", true, ESP_EAP_TTLS_PHASE2_PAP, true},
    {"TTLS/MSCHAP", true, ESP_EAP_TTLS_PHASE2_MSCHAP, false},
    {"TTLS/CHAP", true, ESP_EAP_TTLS_PHASE2_CHAP, false},
};

volatile uint8_t reasons[MAX_REASONS];
volatile size_t reasonCount = 0U;
volatile bool gotIp = false;
volatile bool associated = false;

char summary[2048];
size_t summaryLength = 0U;

void note(const char *format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    Serial.println(line);
    const int written = snprintf(summary + summaryLength, sizeof(summary) - summaryLength, "%s\n", line);
    if (written > 0 && summaryLength + static_cast<size_t>(written) < sizeof(summary))
        summaryLength += static_cast<size_t>(written);
}

void onEvent(arduino_event_id_t event, arduino_event_info_t info)
{
    switch (event)
    {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
        associated = true;
        Serial.printf("[PROBE]   associated (802.1X complete), channel %u\n", info.wifi_sta_connected.channel);
        break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        gotIp = true;
        break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        if (reasonCount < MAX_REASONS)
            reasons[reasonCount++] = info.wifi_sta_disconnected.reason;
        Serial.printf("[PROBE]   disconnected, reason %u (%s)\n", info.wifi_sta_disconnected.reason,
                      WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(info.wifi_sta_disconnected.reason)));
        break;
    default:
        break;
    }
}

const char *authName(wifi_auth_mode_t mode)
{
    switch (mode)
    {
    case WIFI_AUTH_OPEN: return "OPEN";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-ENTERPRISE";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    default: return "OTHER";
    }
}

/** Lists the access points of the SSID; returns how many were seen. */
int scanTarget()
{
    const int found = WiFi.scanNetworks(false, true);
    int matches = 0;
    for (int i = 0; i < found; ++i)
    {
        if (WiFi.SSID(i) != EAP_PROBE_SSID)
            continue;
        ++matches;
        note("[PROBE] AP %s | channel %d | %d dBm | %s", WiFi.BSSIDstr(i).c_str(), static_cast<int>(WiFi.channel(i)),
             static_cast<int>(WiFi.RSSI(i)), authName(WiFi.encryptionType(i)));
    }
    note("[PROBE] Scan: %d network(s) on 2.4 GHz, %d access point(s) for '%s'", found, matches, EAP_PROBE_SSID);
    WiFi.scanDelete();
    return matches;
}

void clearEnterprise()
{
    WiFi.disconnect(true, true);
    esp_wifi_sta_wpa2_ent_disable();
    esp_wifi_sta_wpa2_ent_clear_identity();
    esp_wifi_sta_wpa2_ent_clear_username();
    esp_wifi_sta_wpa2_ent_clear_password();
    delay(1500);
}

bool attempt(const Account &account, const Method &method)
{
    clearEnterprise();
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    reasonCount = 0U;
    gotIp = false;
    associated = false;

    Serial.printf("[PROBE] Trying %s | user '%s' (%u chars) | password %u bytes\n", method.name, account.user,
                  static_cast<unsigned>(strlen(account.user)), static_cast<unsigned>(strlen(account.pass)));
    if (method.ttls)
        esp_wifi_sta_wpa2_ent_set_ttls_phase2_method(method.phase2);
    const char *identity = method.anonymousOuter ? "anonymous" : account.user;
    const uint32_t startMs = millis();
    WiFi.begin(EAP_PROBE_SSID, method.ttls ? WPA2_AUTH_TTLS : WPA2_AUTH_PEAP, identity, account.user, account.pass);
    while (!gotIp && millis() - startMs < ATTEMPT_TIMEOUT_MS)
    {
        // One disconnection ends the attempt: no automatic retry, so that a
        // rejected login is sent to the RADIUS server only once.
        if (reasonCount > 0U && millis() - startMs > 1000U)
            break;
        delay(50);
    }
    const uint32_t elapsedMs = millis() - startMs;

    char reasonText[96] = "";
    size_t used = 0U;
    for (size_t i = 0U; i < reasonCount && used < sizeof(reasonText) - 8U; ++i)
        used += static_cast<size_t>(snprintf(reasonText + used, sizeof(reasonText) - used, "%s%u", i ? "," : "",
                                             static_cast<unsigned>(reasons[i])));
    if (gotIp)
    {
        note("[PROBE] RESULT %-44s user '%s': CONNECTED in %lu ms | IP %s | gateway %s | %d dBm", method.name,
             account.user, static_cast<unsigned long>(elapsedMs), WiFi.localIP().toString().c_str(),
             WiFi.gatewayIP().toString().c_str(), static_cast<int>(WiFi.RSSI()));
        return true;
    }
    note("[PROBE] RESULT %-44s user '%s': FAILED after %lu ms | %s | reasons [%s]", method.name, account.user,
         static_cast<unsigned long>(elapsedMs), associated ? "802.1X passed, no address" : "not authenticated",
         reasonCount ? reasonText : "none (timeout)");
    return false;
}

void checkServer()
{
    if (EAP_PROBE_HOST[0] == '\0')
        return;
    WiFiClient client;
    const uint32_t startMs = millis();
    const bool reached = client.connect(EAP_PROBE_HOST, EAP_PROBE_PORT, 5000);
    note("[PROBE] TCP %s:%d: %s (%lu ms)", EAP_PROBE_HOST, EAP_PROBE_PORT, reached ? "REACHABLE" : "NOT reachable",
         static_cast<unsigned long>(millis() - startMs));
    client.stop();
}
} // namespace

void runWifiEapProbe()
{
    Serial.begin(115200);
    delay(300);
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    Serial.println();
    note("[PROBE] ==== Wi-Fi Enterprise probe | node SENNSE-%02X%02X | SSID '%s' ====", mac[4], mac[5], EAP_PROBE_SSID);

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.onEvent(onEvent);

    bool connected = false;
    if (scanTarget() == 0)
    {
        note("[PROBE] The SSID is not visible on 2.4 GHz: nothing to try");
    }
    else
    {
        for (const Account &account : ACCOUNTS)
        {
            if (connected || account.user[0] == '\0' || account.pass[0] == '\0')
                continue;
            for (const Method &method : METHODS)
            {
                if (attempt(account, method))
                {
                    connected = true;
                    checkServer();
                    break;
                }
            }
        }
        if (ACCOUNTS[0].user[0] == '\0' && ACCOUNTS[1].user[0] == '\0')
            note("[PROBE] No account in local/eap_probe_credentials.h");
    }
    note("[PROBE] ==== end: %s ====", connected ? "a working method was found" : "no method connected");
    clearEnterprise();
    WiFi.mode(WIFI_OFF);

    // Keep the result readable from a serial monitor opened later.
    for (;;)
    {
        delay(15000);
        Serial.println();
        Serial.print(summary);
    }
}
