#include "network.h"
#include "phase_timing.h"

#include <WiFi.h>
#include <esp_wpa2.h>
#include "pins.h"
#include "logging.h"
#include "config.h"
#include "thingsboard_client.h"
#include <time.h>

#undef ETH_PHY_ADDR
#define ETH_PHY_ADDR 0
#define ETH_PHY_TYPE ETH_PHY_LAN8720
#define ETH_PHY_POWER -1
#define ETH_PHY_MDC PIN_ETH_MDC
#define ETH_PHY_MDIO PIN_ETH_MDIO
#define ETH_CLK_MODE ETH_CLOCK_GPIO17_OUT
#include <ETH.h>

const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 3600;
const int daylightOffset_sec = 3600;

bool eth_connected = false;
bool eth_bringup_init_ok = false;
ConnectionType current_connection = ETHERNET;

namespace
{
bool wifi_connected = false;

// The supplicant keeps a pointer to the CA buffer (it does not copy it), so the
// certificate must stay allocated for as long as the station may (re)connect.
String wifiCaPem;

// Reason code of the last station disconnection (0 = none since boot).
volatile uint8_t lastWiFiDisconnectReason = 0;

// Logs why the station left or failed to join the network (Wi-Fi diagnostics).
void logWiFiDisconnectReason(arduino_event_id_t, arduino_event_info_t info)
{
    const uint8_t reason = info.wifi_sta_disconnected.reason;
    lastWiFiDisconnectReason = reason;
    // Useful codes: 201 NO_AP_FOUND (SSID not visible, e.g. 5 GHz only),
    // 202 AUTH_FAIL and 23 802_1X_AUTH_FAILED (EAP credentials or method rejected),
    // 15/204 handshake timeout (wrong password or RADIUS not answering).
    Serial.printf("[WIFI] Disconnected, reason %u (%s)\n", reason,
                  WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(reason)));
}

// Starts the station association with the configured security mode.
// WIFI_STA mode must already be set. Returns false only on a local
// configuration error; the association result is polled by the caller.
bool beginWiFiStation()
{
    static bool reasonLoggerRegistered = false;
    if (!reasonLoggerRegistered)
    {
        WiFi.onEvent(logWiFiDisconnectReason, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
        reasonLoggerRegistered = true;
    }

    if (!isWifiEnterprise())
    {
        // Clear any enterprise state left in the driver by a previous attempt.
        esp_wifi_sta_wpa2_ent_disable();
        WiFi.begin(deviceConfig.wifiSSID, deviceConfig.wifiPassword);
        return true;
    }

    const char *username = deviceConfig.wifiEapUsername;
    const char *identity = strlen(deviceConfig.wifiEapIdentity) > 0 ? deviceConfig.wifiEapIdentity : username;
    if (strlen(deviceConfig.wifiSSID) == 0 || strlen(username) == 0 || strlen(deviceConfig.wifiPassword) == 0)
    {
        Serial.println("[WIFI] ERROR: WPA2-Enterprise requires SSID, username and password");
        return false;
    }

    // Server validation. The Arduino helper passes strlen() as the CA length,
    // which omits the NUL terminator that mbedTLS needs to recognise PEM input,
    // so the certificate is installed here with the terminator included.
    wifiCaPem = loadWifiCaCert();
    if (wifiCaPem.length() > 0)
    {
        esp_wifi_sta_wpa2_ent_set_ca_cert(reinterpret_cast<const unsigned char *>(wifiCaPem.c_str()),
                                          static_cast<int>(wifiCaPem.length() + 1));
        // Before the first NTP sync the RTC clock is not valid (1970), which
        // would make every certificate look "not yet valid". Skip only the
        // validity-period check in that case; the chain is still verified.
        const bool clockValid = time(nullptr) > 1700000000; // after Nov 2023
        esp_wifi_sta_wpa2_ent_set_disable_time_check(!clockValid);
        Serial.printf("[WIFI] EAP server certificate validation: ON%s\n",
                      clockValid ? "" : " (validity dates not checked: clock not synced)");
    }
    else
    {
        Serial.println("[WIFI] WARNING: no CA certificate installed; the EAP server is NOT validated");
    }

    const wpa2_auth_method_t method =
        (deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_TTLS) ? WPA2_AUTH_TTLS : WPA2_AUTH_PEAP;
    if (method == WPA2_AUTH_TTLS)
        esp_wifi_sta_wpa2_ent_set_ttls_phase2_method(ESP_EAP_TTLS_PHASE2_MSCHAPV2);

    Serial.printf("[WIFI] WPA2-Enterprise (%s)\n", method == WPA2_AUTH_TTLS ? "EAP-TTLS" : "EAP-PEAP");
    // Diagnostics only: never print the password itself.
    {
        const char *pw = deviceConfig.wifiPassword;
        const size_t len = strlen(pw);
        bool nonAscii = false;
        for (size_t i = 0; i < len; i++)
            if (static_cast<unsigned char>(pw[i]) > 0x7E || static_cast<unsigned char>(pw[i]) < 0x20)
                nonAscii = true;
        const bool edgeSpace = len > 0 && (pw[0] == ' ' || pw[len - 1] == ' ');
        Serial.printf("[WIFI] EAP user '%s' (%u chars), outer identity %s; password %u bytes, non-ASCII: %s, leading/trailing space: %s%s\n",
                      username, (unsigned)strlen(username), identity == username ? "= username" : "custom",
                      (unsigned)len, nonAscii ? "YES" : "no", edgeSpace ? "YES" : "no",
                      len >= sizeof(deviceConfig.wifiPassword) - 1 ? " (MAX LENGTH: may be truncated)" : "");
    }
    // ca_pem is passed as nullptr: the certificate (if any) was installed above.
    WiFi.begin(deviceConfig.wifiSSID, method, identity, username, deviceConfig.wifiPassword);
    return true;
}

const char *authModeName(wifi_auth_mode_t mode)
{
    switch (mode)
    {
    case WIFI_AUTH_OPEN: return "OPEN";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-ENTERPRISE";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    default: return "OTHER";
    }
}

// Diagnostic run once per boot when the configured SSID was not found:
// lists the 2.4 GHz networks the radio actually receives, and says whether
// the configured SSID is among them (the ESP32 cannot receive 5 GHz).
void scanAfterNoApFound()
{
    static bool scanned = false;
    if (scanned)
        return;
    scanned = true;

    WiFi.disconnect();
    delay(100);
    Serial.println("[WIFI] SSID not found: scanning visible 2.4 GHz networks...");
    const int count = WiFi.scanNetworks(false, true); // include hidden networks
    if (count <= 0)
    {
        Serial.printf("[WIFI] Scan result: %d networks\n", count);
        return;
    }
    bool configuredSeen = false;
    const int shown = count < 20 ? count : 20;
    for (int i = 0; i < shown; ++i)
    {
        const bool match = WiFi.SSID(i) == String(deviceConfig.wifiSSID);
        configuredSeen = configuredSeen || match;
        Serial.printf("[WIFI]  %c ch %2ld  %4ld dBm  %-16s  %s\n", match ? '*' : ' ',
                      static_cast<long>(WiFi.channel(i)), static_cast<long>(WiFi.RSSI(i)),
                      authModeName(WiFi.encryptionType(i)),
                      WiFi.SSID(i).length() > 0 ? WiFi.SSID(i).c_str() : "(hidden)");
    }
    Serial.printf("[WIFI] Configured SSID (%u chars) %s in the scan (%d networks)\n",
                  static_cast<unsigned>(strlen(deviceConfig.wifiSSID)),
                  configuredSeen ? "IS visible" : "is NOT visible", count);
    WiFi.scanDelete();
}

// Waits (up to timeoutMs) for the SNTP time requested with configTime().
void waitForTimeSync(uint32_t timeoutMs)
{
    struct tm timeInfo;
    getLocalTime(&timeInfo, timeoutMs);
}

// Static address: gateway .1, /24 and Cloudflare DNS are assumed.
bool applyStaticIPWiFi()
{
    if (deviceConfig.staticIP == IPAddress(0, 0, 0, 0))
        return true;

    const IPAddress chosen = deviceConfig.staticIP;
    const IPAddress gateway(chosen[0], chosen[1], chosen[2], 1);
    const IPAddress subnet(255, 255, 255, 0);
    const IPAddress dns1(1, 1, 1, 1);
    const IPAddress dns2(1, 0, 0, 1);

    if (WiFi.isConnected())
    {
        WiFi.disconnect(true);
        delay(500);
    }

    if (!WiFi.config(chosen, gateway, subnet, dns1, dns2))
    {
        SENNSE_DEBUG_PRINTLN("[NETWORK] ERROR: Failed to configure WiFi static IP");
        return false;
    }

    if (!beginWiFiStation())
        return false;
    const unsigned long start = millis();
    // EAP adds a TLS handshake with the RADIUS server: allow more time.
    const unsigned long associateTimeoutMs = isWifiEnterprise() ? 15000UL : 8000UL;
    while (WiFi.status() != WL_CONNECTED && millis() - start < associateTimeoutMs)
    {
        delay(200);
        SENNSE_DEBUG_PRINT(".");
    }
    SENNSE_DEBUG_PRINTLN("");
    if (WiFi.status() == WL_CONNECTED)
    {
        SENNSE_DEBUG_PRINTLN("[NETWORK] Wi-Fi static address connected");
        return true;
    }
    SENNSE_DEBUG_PRINTLN("[NETWORK] ERROR: WiFi reconnect with static IP failed");
    return false;
}

int getWiFiRSSI()
{
    return (current_connection == WIFI) ? WiFi.RSSI() : 0;
}

bool eventHandlerRegistered = false;
} // namespace

void WiFiEvent(WiFiEvent_t event)
{
    switch (event)
    {
    case ARDUINO_EVENT_ETH_START:
        Serial.println("[ETH] Started");
        ETH.setHostname("SENNSE_CNR_TEST");
        break;
    case ARDUINO_EVENT_ETH_CONNECTED:
        Serial.println("[ETH] Link up");
        break;
    case ARDUINO_EVENT_ETH_GOT_IP:
        Serial.printf("[ETH] Link: %u Mbps | Duplex: %s\n", ETH.linkSpeed(), ETH.fullDuplex() ? "full" : "half");
        eth_connected = true;
        current_connection = ETHERNET;
        if (tb && tb->connected())
            tb->sendAttributeData("ipAddress", ETH.localIP().toString().c_str());
        break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
        Serial.println("[ETH] Link down");
        eth_connected = false;
        break;
    case ARDUINO_EVENT_ETH_STOP:
        Serial.println("[ETH] Stopped");
        eth_connected = false;
        break;
    case ARDUINO_EVENT_WIFI_STA_START:
        SENNSE_DEBUG_PRINTLN("WiFi Started");
        break;
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
        Serial.println("[WIFI] Connected");
        break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        SENNSE_DEBUG_PRINT("Wi-Fi RSSI: ");
        SENNSE_DEBUG_PRINT(WiFi.RSSI());
        SENNSE_DEBUG_PRINTLN(" dBm");
        wifi_connected = true;
        current_connection = WIFI;
        if (tb && tb->connected())
            tb->sendAttributeData("ipAddress", WiFi.localIP().toString().c_str());
        break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        SENNSE_DEBUG_PRINTLN("WiFi Disconnected");
        wifi_connected = false;
        break;
    default:
        break;
    }
}

void setupNetworkConnection()
{
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, HIGH);
    Serial.println("[ETH] EN_LAN HIGH");
    delay(100);

    if (!eventHandlerRegistered)
    {
        WiFi.onEvent(WiFiEvent);
        eventHandlerRegistered = true;
    }
    Serial.println("[ETH] ETH.begin");
    eth_bringup_init_ok = ETH.begin(ETH_PHY_ADDR, ETH_PHY_POWER, ETH_PHY_MDC, ETH_PHY_MDIO, ETH_PHY_TYPE, ETH_CLK_MODE);
    Serial.printf("[ETH] ETH.begin: %s\n", eth_bringup_init_ok ? "OK" : "FAILED");
}

bool startEthernetForTransmission(uint32_t timeoutMs)
{
    eth_connected = false;
    eth_bringup_init_ok = false;
    setupNetworkConnection();
    if (!eth_bringup_init_ok)
        return false;

    const uint32_t startMs = millis();
    while (static_cast<uint32_t>(millis() - startMs) < timeoutMs)
    {
        if (eth_connected && ETH.localIP() != IPAddress(0, 0, 0, 0))
            return true;
        delay(20);
    }
    return eth_connected && ETH.localIP() != IPAddress(0, 0, 0, 0);
}

void stopEthernetAfterTransmission()
{
    if (tb && tb->connected())
        tb->disconnect();
    eth_connected = false;
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);
}


const char *getConnectionTypeString()
{
    switch (current_connection)
    {
    case ETHERNET: return "Ethernet";
    case WIFI: return "WiFi";
    case LORA: return "LoRa";
    default: return "Unknown";
    }
}

String getNetworkMAC()
{
    return (current_connection == ETHERNET) ? ETH.macAddress() : WiFi.macAddress();
}

String getNetworkIP()
{
    return (current_connection == ETHERNET) ? ETH.localIP().toString() : WiFi.localIP().toString();
}

bool connectToThingsBoard()
{
    if (!tb)
    {
        SENNSE_DEBUG_PRINTLN("[NETWORK] ERROR: ThingsBoard not initialized");
        return false;
    }

    if (!tb->connected())
    {
        SENNSE_DEBUG_PRINTLN("[NETWORK] Connecting to ThingsBoard");

        if (!tb->connect(deviceConfig.thingsBoardServer, deviceConfig.thingsBoardToken, deviceConfig.thingsBoardPort))
        {
            Serial.println("[NETWORK] Cloud connection: FAILED");
            return false;
        }

        SENNSE_DEBUG_PRINTLN("[NETWORK] Syncing NTP time...");
        configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
        delay(500);
        waitForTimeSync(1000);

        tb->sendAttributeData("macAddress", getNetworkMAC().c_str());
        tb->sendAttributeData("connectionType", getConnectionTypeString());
        tb->sendAttributeData("ipAddress", getNetworkIP().c_str());
        if (current_connection == WIFI)
            tb->sendAttributeData("wifiRSSI", getWiFiRSSI());
        tb->sendAttributeData("bmeCalibrationMode", deviceConfig.bmeCalibrationMode);
        tb->sendAttributeData("connectionPriority", deviceConfig.connectionPriority);
        tb->sendAttributeData("externalSensorsEnabled", deviceConfig.externalSensorsEnabled);
        SENNSE_DEBUG_PRINTLN("Connected to ThingsBoard!");
    }
    return true;
}

WiFiConnectResult connectWiFiForTransmission()
{
    PHASE_BEGIN(WiFiAssociate);
    Serial.println("[WIFI] Connecting");
    SENNSE_DEBUG_PRINTLN("[NETWORK] Connecting WiFi for data transmission...");
    if (WiFi.isConnected())
    {
        SENNSE_DEBUG_PRINTLN("Disconnecting existing WiFi connection...");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        delay(1000);
    }

    wifi_connected = false;
    if (tb && tb->connected())
    {
        SENNSE_DEBUG_PRINTLN("Disconnecting existing ThingsBoard connection...");
        tb->disconnect();
        delay(500);
    }

    WiFi.mode(WIFI_STA);
    delay(100);
    if (deviceConfig.staticIP != IPAddress(0, 0, 0, 0))
    {
        const bool ok = applyStaticIPWiFi();
        wifi_connected = ok && (WiFi.status() == WL_CONNECTED);
    }
    else if (!beginWiFiStation())
    {
        PHASE_END(WiFiAssociate);
        Serial.println("[WIFI] Connection: FAILED");
        return WiFiConnectResult::NotAssociated;
    }

    const unsigned long wifiStartTime = millis();
    // EAP adds a TLS handshake with the RADIUS server: allow more time.
    const unsigned long associateTimeoutMs = isWifiEnterprise() ? 25000UL : 15000UL;
    while (!wifi_connected && (millis() - wifiStartTime < associateTimeoutMs))
    {
        delay(500);
        SENNSE_DEBUG_PRINT(".");
        if (WiFi.status() == WL_CONNECTED && !wifi_connected)
        {
            wifi_connected = true;
            break;
        }
    }
    SENNSE_DEBUG_PRINTLN();
    PHASE_END(WiFiAssociate);

    if (wifi_connected)
    {
        SENNSE_DEBUG_PRINTLN("[NETWORK] WiFi connected for transmission");
        SENNSE_DEBUG_PRINTF("[NETWORK] Wi-Fi signal: %d dBm\n", WiFi.RSSI());
        PHASE_BEGIN(CloudConnect);
        delay(500);
        SENNSE_DEBUG_PRINTLN("[NETWORK] Connecting to ThingsBoard");

        for (int attempt = 1; attempt <= 3; attempt++)
        {
            SENNSE_DEBUG_PRINTF("ThingsBoard connection attempt %d/3...\n", attempt);
            if (tb->connect(deviceConfig.thingsBoardServer, deviceConfig.thingsBoardToken, deviceConfig.thingsBoardPort))
            {
                SENNSE_DEBUG_PRINTLN("Connected to ThingsBoard!");
                SENNSE_DEBUG_PRINTLN("[NETWORK] Syncing NTP time...");
                configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
                delay(500);
                waitForTimeSync(1000);
                tb->loop();
                delay(100);
                PHASE_END(CloudConnect);
                return WiFiConnectResult::Ready;
            }
            SENNSE_DEBUG_PRINTF("ThingsBoard connection attempt %d failed\n", attempt);
            if (attempt < 3)
                delay(2000);
        }
        PHASE_END(CloudConnect);

        Serial.println("[NETWORK] Cloud connection: FAILED");
        return WiFiConnectResult::CloudUnreachable;
    }

    Serial.println("[WIFI] Connection: FAILED");
    if (lastWiFiDisconnectReason == WIFI_REASON_NO_AP_FOUND)
        scanAfterNoApFound();
    return WiFiConnectResult::NotAssociated;
}

void disconnectWiFiForPowerSaving()
{
    SENNSE_DEBUG_PRINTLN("[NETWORK] Disconnecting WiFi to save power...");
    if (tb && tb->connected())
    {
        SENNSE_DEBUG_PRINTLN("Disconnecting from ThingsBoard...");
        tb->disconnect();
        delay(500);
    }
    if (WiFi.isConnected())
    {
        SENNSE_DEBUG_PRINTLN("Disconnecting WiFi...");
        WiFi.disconnect(true);
        delay(1000);
    }
    WiFi.mode(WIFI_OFF);
    delay(500);
    wifi_connected = false;
    SENNSE_DEBUG_PRINTLN("[NETWORK] WiFi disconnected - power saving mode active");
}
