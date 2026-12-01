#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>
#include <stdint.h>

// Wi-Fi station authentication modes (DeviceConfig::wifiAuthMode).
enum WifiAuthMode : uint8_t
{
    WIFI_AUTH_MODE_PSK = 0,  // WPA/WPA2/WPA3-Personal: SSID + shared password
    WIFI_AUTH_MODE_PEAP = 1, // WPA2-Enterprise, EAP-PEAP (MSCHAPv2 inner method)
    WIFI_AUTH_MODE_TTLS = 2  // WPA2-Enterprise, EAP-TTLS (MSCHAPv2 inner method)
};

// BSEC2 runs the BME688 in ultra-low-power (ULP) mode: one measurement every
// 300 s. The wake-up cycle must match, so the sample interval is fixed.
constexpr uint32_t SAMPLE_INTERVAL_SECONDS = 300U;

// Configuration structure
struct DeviceConfig
{
    bool onboardingCompleted;

    // WiFi Configuration
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;

    // ThingsBoard Configuration
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;

    // LoRaWAN Configuration (OTAA)
    bool loraEnabled;    // enable LoRa fallback
    char loraDevEUI[17]; // 16 hex chars, MSB order, no separators
    char loraAppEUI[17]; // 16 hex chars, MSB order, no separators
    char loraAppKey[33]; // 32 hex chars, MSB order, no separators
    uint8_t loraAppPort; // FPort for uplinks (default 2)

    bool connectionPriority; // true = ETH, WIFI, LORA, false = ETH, LORA, WIFI
    bool bmeCalibrationMode; // true = calibration mode enabled, false = normal reading mode
    bool externalSensorsEnabled; // Probe external ports E0 and E1 sequentially.

    // Firmware Configuration
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;

    // Timing Configuration
    uint32_t baseIntervalSeconds; // Base sample/log interval (seconds); radio cadence is a multiple of this
    uint16_t dataSendEvery;       // Send data every N base intervals (applies to TB over ETH/WiFi and LoRa)

    // WPA2-Enterprise (schema 5). For WIFI_AUTH_MODE_PEAP/TTLS, wifiPassword
    // holds the account password. An empty identity falls back to the username.
    uint8_t wifiAuthMode;      // WifiAuthMode
    char wifiEapIdentity[65];  // Outer (anonymous) identity, max 64 chars
    char wifiEapUsername[65];  // Inner identity (account username), max 64 chars

    // Local history on the microSD card (schema 6). When false the card is
    // never powered and nothing is logged.
    bool sdLogEnabled;

    // MQTT over TLS to the platform (schema 7). false = plain MQTT (default,
    // compatible with the nodes installed before 0.0.19).
    bool thingsBoardTls;
};

// Default MQTT ports: plain MQTT (port of the existing installations) and MQTT
// over TLS (production: host 8884 -> ThingsBoard 8883).
constexpr uint16_t MQTT_PORT_PLAIN_DEFAULT = 1884U;
constexpr uint16_t MQTT_PORT_TLS_DEFAULT = 8884U;
/** @brief Default port for the given transport, keeping a non-standard port unchanged. */
uint16_t mqttPortForTransport(bool tls, uint16_t currentPort);

// Optional CA certificate (PEM) used to validate the RADIUS server in
// WPA2-Enterprise mode. Stored as a separate SPIFFS file.
extern const char *SPIFFS_WIFI_CA_FILE;
static constexpr size_t WIFI_CA_MAX_BYTES = 4096;

bool isWifiEnterprise();
const char *wifiAuthModeToString(uint8_t mode);
uint8_t wifiAuthModeFromString(const char *value);
String loadWifiCaCert();
bool saveWifiCaCert(const String &pem);
bool removeWifiCaCert();

// Optional custom CA certificate(s) (PEM) for MQTT over TLS, trusted in
// addition to the built-in Let's Encrypt roots (e.g. a development CA).
extern const char *SPIFFS_MQTT_CA_FILE;
static constexpr size_t MQTT_CA_MAX_BYTES = 4096;
String loadMqttCaCert();
bool saveMqttCaCert(const String &pem);
bool removeMqttCaCert();

// Global configuration instance
extern DeviceConfig deviceConfig;

// Default configuration values
extern const DeviceConfig DEFAULT_CONFIG;

// Configuration path, Preferences namespace, and SPIFFS load state
extern const char *SPIFFS_CONFIG_FILE;
extern const char *CONFIG_NAMESPACE;
extern bool configLoadedFromSPIFFS;

// Configuration management functions
bool initSPIFFS();
bool loadConfigFromSPIFFS();
bool saveConfigToSPIFFS();
bool loadConfig();
bool saveConfig();
void resetConfig();
void printConfig();
bool isConfigValid();

/** Node identifier "SENNSE-XXXX" from the last two bytes of the Wi-Fi station MAC (the setup portal network name). */
const char *nodeIdentifier();

#endif // CONFIG_H
