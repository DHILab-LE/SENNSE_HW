#include "config.h"

#include <esp_mac.h>

#include <Preferences.h>
#include <SPIFFS.h>
#include <ArduinoJson.h>
#include <string.h>
#include "logging.h"
#include "preferences_utils.h"

DeviceConfig deviceConfig;

const char *SPIFFS_CONFIG_FILE = "/config.json";
const char *CONFIG_NAMESPACE = "device_config";
const char *SPIFFS_WIFI_CA_FILE = "/wifi_ca.pem";
const char *SPIFFS_MQTT_CA_FILE = "/mqtt_ca.pem";
bool configLoadedFromSPIFFS = false;
static constexpr const char *CONFIG_SCHEMA_KEY = "cfgSchema";
static constexpr uint8_t CONFIG_SCHEMA_VERSION = 7U;
static bool configNeedsExternalMigrationSave = false;

namespace
{
// Preferences layout of configuration schema 1 (before the external sensor setting).
struct LegacyDeviceConfig
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool hasTwoBME;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
};

// Preferences layout of configuration schema 2.
struct DeviceConfigV2
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool e0Enabled;
    bool e1Enabled;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
};

// Preferences layout of configuration schema 3.
struct DeviceConfigV3
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool externalSensorsEnabled;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
};

// Preferences layout of configuration schema 4 (before WPA2-Enterprise).
struct DeviceConfigV4
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool externalSensorsEnabled;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
};

// Preferences layout of configuration schema 5 (before the microSD log setting).
struct DeviceConfigV5
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool externalSensorsEnabled;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
    uint8_t wifiAuthMode;
    char wifiEapIdentity[65];
    char wifiEapUsername[65];
};

// Preferences layout of configuration schema 6 (before MQTT over TLS).
struct DeviceConfigV6
{
    bool onboardingCompleted;
    char wifiSSID[32];
    char wifiPassword[64];
    IPAddress staticIP;
    char thingsBoardToken[32];
    char thingsBoardServer[64];
    uint16_t thingsBoardPort;
    uint32_t maxMessageSize;
    bool loraEnabled;
    char loraDevEUI[17];
    char loraAppEUI[17];
    char loraAppKey[33];
    uint8_t loraAppPort;
    bool connectionPriority;
    bool bmeCalibrationMode;
    bool externalSensorsEnabled;
    char firmwareTitle[32];
    char firmwareVersion[16];
    uint8_t firmwareFailureRetries;
    uint16_t firmwarePacketSize;
    uint32_t baseIntervalSeconds;
    uint16_t dataSendEvery;
    uint8_t wifiAuthMode;
    char wifiEapIdentity[65];
    char wifiEapUsername[65];
    bool sdLogEnabled;
};

template <typename OldConfig>
void copyCommonConfig(const OldConfig &old)
{
    deviceConfig.onboardingCompleted = old.onboardingCompleted;
    strlcpy(deviceConfig.wifiSSID, old.wifiSSID, sizeof(deviceConfig.wifiSSID));
    strlcpy(deviceConfig.wifiPassword, old.wifiPassword, sizeof(deviceConfig.wifiPassword));
    deviceConfig.staticIP = old.staticIP;
    strlcpy(deviceConfig.thingsBoardToken, old.thingsBoardToken, sizeof(deviceConfig.thingsBoardToken));
    strlcpy(deviceConfig.thingsBoardServer, old.thingsBoardServer, sizeof(deviceConfig.thingsBoardServer));
    deviceConfig.thingsBoardPort = old.thingsBoardPort;
    deviceConfig.maxMessageSize = old.maxMessageSize;
    deviceConfig.loraEnabled = old.loraEnabled;
    strlcpy(deviceConfig.loraDevEUI, old.loraDevEUI, sizeof(deviceConfig.loraDevEUI));
    strlcpy(deviceConfig.loraAppEUI, old.loraAppEUI, sizeof(deviceConfig.loraAppEUI));
    strlcpy(deviceConfig.loraAppKey, old.loraAppKey, sizeof(deviceConfig.loraAppKey));
    deviceConfig.loraAppPort = old.loraAppPort;
    deviceConfig.connectionPriority = old.connectionPriority;
    deviceConfig.bmeCalibrationMode = old.bmeCalibrationMode;
    strlcpy(deviceConfig.firmwareTitle, DEFAULT_CONFIG.firmwareTitle, sizeof(deviceConfig.firmwareTitle));
    strlcpy(deviceConfig.firmwareVersion, DEFAULT_CONFIG.firmwareVersion, sizeof(deviceConfig.firmwareVersion));
    deviceConfig.firmwareFailureRetries = old.firmwareFailureRetries;
    deviceConfig.firmwarePacketSize = old.firmwarePacketSize;
    deviceConfig.baseIntervalSeconds = old.baseIntervalSeconds;
    deviceConfig.dataSendEvery = old.dataSendEvery;
    // Layouts before schema 5 only supported WPA/WPA2-Personal.
    deviceConfig.wifiAuthMode = WIFI_AUTH_MODE_PSK;
    deviceConfig.wifiEapIdentity[0] = '\0';
    deviceConfig.wifiEapUsername[0] = '\0';
    deviceConfig.sdLogEnabled = DEFAULT_CONFIG.sdLogEnabled;
    // Layouts before schema 7 only supported plain MQTT.
    deviceConfig.thingsBoardTls = false;
}

bool isValidHexField(const char *value, size_t expectedLength)
{
    if (value == nullptr || strlen(value) != expectedLength)
        return false;

    for (size_t i = 0; i < expectedLength; ++i)
    {
        const char c = value[i];
        const bool isDigit = c >= '0' && c <= '9';
        const bool isUpperHex = c >= 'A' && c <= 'F';
        const bool isLowerHex = c >= 'a' && c <= 'f';
        if (!isDigit && !isUpperHex && !isLowerHex)
            return false;
    }
    return true;
}
} // namespace

// Default configuration values
const DeviceConfig DEFAULT_CONFIG = {
    false, // onboardingCompleted

    // WiFi defaults (empty - to be configured)
    "",                          // wifiSSID
    "",                          // wifiPassword
    IPAddress(0, 0, 0, 0),   // staticIP - DHCP 

    // ThingsBoard defaults
    "",                    // thingsBoardToken
    "",                    // thingsBoardServer
    1884,                  // thingsBoardPort
    1024,                  // maxMessageSize

    // LoRaWAN defaults
    false, // loraEnabled
    "",    // loraDevEUI
    "",    // loraAppEUI
    "",    // loraAppKey
    2,     // loraAppPort

    true,  // connectionPriority (true = ETH, WIFI, LORA; false = ETH, LORA, WIFI)
    true,  // bmeCalibrationMode (false = normal reading mode)
    false, // externalSensorsEnabled

    // Firmware defaults
    "SENNSE", // firmwareTitle
    "0.0.19", // firmwareVersion
    12,      // firmwareFailureRetries
    4096,    // firmwarePacketSize

    // Timing defaults
    SAMPLE_INTERVAL_SECONDS, // baseIntervalSeconds (fixed: BSEC2 ULP period)
    2,  // dataSendEvery (every 2 base intervals)

    // WPA2-Enterprise defaults
    WIFI_AUTH_MODE_PSK, // wifiAuthMode
    "",                 // wifiEapIdentity
    "",                 // wifiEapUsername

    true,               // sdLogEnabled

    false               // thingsBoardTls (plain MQTT, port 1884)
};

// Initialize SPIFFS filesystem
bool initSPIFFS()
{
    if (!SPIFFS.begin(true))
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to mount SPIFFS");
        return false;
    }
    SENNSE_DEBUG_PRINTLN("[CONFIG][OK] SPIFFS mounted successfully");
    return true;
}

// Load configuration from SPIFFS JSON file
bool loadConfigFromSPIFFS()
{
    if (!SPIFFS.exists(SPIFFS_CONFIG_FILE))
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][INFO] No SPIFFS config file found");
        return false;
    }

    File configFile = SPIFFS.open(SPIFFS_CONFIG_FILE, "r");
    if (!configFile)
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to open SPIFFS config file");
        return false;
    }

    size_t size = configFile.size();
    if (size > 3072)
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Config file too large");
        configFile.close();
        return false;
    }

    // Parse JSON (use DynamicJsonDocument for ArduinoJson v6)
    DynamicJsonDocument doc(2048);
    DeserializationError error = deserializeJson(doc, configFile);
    configFile.close();

    if (error)
    {
        SENNSE_DEBUG_PRINTF("[CONFIG][ERROR] Failed to parse config JSON: %s\n", error.c_str());
        return false;
    }

    // Check if this is a valid config (has at least onboardingCompleted field)
    if (!doc.containsKey("onboardingCompleted"))
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Invalid config JSON structure");
        return false;
    }

    // Load values from JSON into deviceConfig
    deviceConfig.onboardingCompleted = doc["onboardingCompleted"] | DEFAULT_CONFIG.onboardingCompleted;

    // WiFi Configuration
    strlcpy(deviceConfig.wifiSSID, doc["wifiSSID"] | "", sizeof(deviceConfig.wifiSSID));
    strlcpy(deviceConfig.wifiPassword, doc["wifiPassword"] | "", sizeof(deviceConfig.wifiPassword));
    // Missing keys (configuration files written before schema 5) mean WPA-Personal.
    deviceConfig.wifiAuthMode = wifiAuthModeFromString(doc["wifiAuthMode"] | "psk");
    strlcpy(deviceConfig.wifiEapIdentity, doc["wifiEapIdentity"] | "", sizeof(deviceConfig.wifiEapIdentity));
    strlcpy(deviceConfig.wifiEapUsername, doc["wifiEapUsername"] | "", sizeof(deviceConfig.wifiEapUsername));

    // Static IP
    const String defaultStaticIP = DEFAULT_CONFIG.staticIP.toString();
    const char *staticIPStr = doc["staticIP"] | defaultStaticIP.c_str();
    deviceConfig.staticIP.fromString(staticIPStr);

    // ThingsBoard Configuration
    strlcpy(deviceConfig.thingsBoardToken, doc["thingsBoardToken"] | "", sizeof(deviceConfig.thingsBoardToken));
    strlcpy(deviceConfig.thingsBoardServer, doc["thingsBoardServer"] | DEFAULT_CONFIG.thingsBoardServer, sizeof(deviceConfig.thingsBoardServer));
    deviceConfig.thingsBoardPort = doc["thingsBoardPort"] | DEFAULT_CONFIG.thingsBoardPort;
    deviceConfig.maxMessageSize = doc["maxMessageSize"] | DEFAULT_CONFIG.maxMessageSize;
    // Missing key (configuration files written before schema 7): plain MQTT.
    deviceConfig.thingsBoardTls = doc["thingsBoardTls"] | false;

    // LoRaWAN Configuration
    deviceConfig.loraEnabled = doc["loraEnabled"] | DEFAULT_CONFIG.loraEnabled;
    strlcpy(deviceConfig.loraDevEUI, doc["loraDevEUI"] | "", sizeof(deviceConfig.loraDevEUI));
    strlcpy(deviceConfig.loraAppEUI, doc["loraAppEUI"] | "", sizeof(deviceConfig.loraAppEUI));
    strlcpy(deviceConfig.loraAppKey, doc["loraAppKey"] | "", sizeof(deviceConfig.loraAppKey));
    deviceConfig.loraAppPort = doc["loraAppPort"] | DEFAULT_CONFIG.loraAppPort;

    // Connection and sensor settings
    deviceConfig.connectionPriority = doc["connectionPriority"] | DEFAULT_CONFIG.connectionPriority;
    deviceConfig.bmeCalibrationMode = doc["bmeCalibrationMode"] | DEFAULT_CONFIG.bmeCalibrationMode;
    const bool hasExternalSensorsConfig = doc.containsKey("externalSensorsEnabled");
    const bool hasLegacySlotConfig = doc.containsKey("e0Enabled") || doc.containsKey("e1Enabled");
    configNeedsExternalMigrationSave = !hasExternalSensorsConfig;
    if (hasExternalSensorsConfig)
    {
        deviceConfig.externalSensorsEnabled = doc["externalSensorsEnabled"].as<bool>();
    }
    else if (hasLegacySlotConfig)
    {
        deviceConfig.externalSensorsEnabled = (doc["e0Enabled"] | false) ||
                                              (doc["e1Enabled"] | false);
    }
    else
    {
        deviceConfig.externalSensorsEnabled = doc["hasTwoBME"] | false;
    }
    if (configNeedsExternalMigrationSave)
        SENNSE_DEBUG_PRINTF("[CONFIG] Migrated older external sensor settings to externalSensorsEnabled=%s\n",
                            deviceConfig.externalSensorsEnabled ? "true" : "false");

    // Missing key (configuration files written before schema 6): log on.
    deviceConfig.sdLogEnabled = doc["sdLogEnabled"] | DEFAULT_CONFIG.sdLogEnabled;

    // Firmware Configuration (always use defaults for version/title)
    strlcpy(deviceConfig.firmwareTitle, DEFAULT_CONFIG.firmwareTitle, sizeof(deviceConfig.firmwareTitle));
    strlcpy(deviceConfig.firmwareVersion, DEFAULT_CONFIG.firmwareVersion, sizeof(deviceConfig.firmwareVersion));
    deviceConfig.firmwareFailureRetries = doc["firmwareFailureRetries"] | DEFAULT_CONFIG.firmwareFailureRetries;
    deviceConfig.firmwarePacketSize = doc["firmwarePacketSize"] | DEFAULT_CONFIG.firmwarePacketSize;

    // Timing Configuration
    deviceConfig.baseIntervalSeconds = doc["baseIntervalSeconds"] | DEFAULT_CONFIG.baseIntervalSeconds;
    deviceConfig.dataSendEvery = doc["dataSendEvery"] | DEFAULT_CONFIG.dataSendEvery;

    SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Configuration loaded from SPIFFS");
    configLoadedFromSPIFFS = true;
    return true;
}

// Save configuration to SPIFFS JSON file
bool saveConfigToSPIFFS()
{
    // Use DynamicJsonDocument for ArduinoJson v6
    DynamicJsonDocument doc(2048);

    // Populate JSON document
    doc["onboardingCompleted"] = deviceConfig.onboardingCompleted;

    // WiFi Configuration
    doc["wifiSSID"] = deviceConfig.wifiSSID;
    doc["wifiPassword"] = deviceConfig.wifiPassword;
    doc["wifiAuthMode"] = wifiAuthModeToString(deviceConfig.wifiAuthMode);
    doc["wifiEapIdentity"] = deviceConfig.wifiEapIdentity;
    doc["wifiEapUsername"] = deviceConfig.wifiEapUsername;
    doc["staticIP"] = deviceConfig.staticIP.toString();

    // ThingsBoard Configuration
    doc["thingsBoardToken"] = deviceConfig.thingsBoardToken;
    doc["thingsBoardServer"] = deviceConfig.thingsBoardServer;
    doc["thingsBoardPort"] = deviceConfig.thingsBoardPort;
    doc["maxMessageSize"] = deviceConfig.maxMessageSize;
    doc["thingsBoardTls"] = deviceConfig.thingsBoardTls;

    // LoRaWAN Configuration
    doc["loraEnabled"] = deviceConfig.loraEnabled;
    doc["loraDevEUI"] = deviceConfig.loraDevEUI;
    doc["loraAppEUI"] = deviceConfig.loraAppEUI;
    doc["loraAppKey"] = deviceConfig.loraAppKey;
    doc["loraAppPort"] = deviceConfig.loraAppPort;

    // Connection and sensor settings
    doc["connectionPriority"] = deviceConfig.connectionPriority;
    doc["bmeCalibrationMode"] = deviceConfig.bmeCalibrationMode;
    doc["externalSensorsEnabled"] = deviceConfig.externalSensorsEnabled;
    doc["sdLogEnabled"] = deviceConfig.sdLogEnabled;

    // Firmware Configuration
    doc["firmwareTitle"] = deviceConfig.firmwareTitle;
    doc["firmwareVersion"] = deviceConfig.firmwareVersion;
    doc["firmwareFailureRetries"] = deviceConfig.firmwareFailureRetries;
    doc["firmwarePacketSize"] = deviceConfig.firmwarePacketSize;

    // Timing Configuration
    doc["baseIntervalSeconds"] = deviceConfig.baseIntervalSeconds;
    doc["dataSendEvery"] = deviceConfig.dataSendEvery;

    // Write to file
    File configFile = SPIFFS.open(SPIFFS_CONFIG_FILE, "w");
    if (!configFile)
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to create SPIFFS config file");
        return false;
    }

    if (serializeJsonPretty(doc, configFile) == 0)
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to write config to SPIFFS");
        configFile.close();
        return false;
    }

    configFile.close();
    SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Configuration saved to SPIFFS");
    return true;
}

// Load configuration from flash memory (checks SPIFFS first, then Preferences)
bool loadConfig()
{
    // First, try to load from SPIFFS JSON file
    if (loadConfigFromSPIFFS())
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Config loaded from SPIFFS JSON file");
        printConfig();

        // If SPIFFS config is valid and complete, also sync to Preferences for backup
        if (isConfigValid())
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][INFO] Syncing SPIFFS config to Preferences backup");
            Preferences prefs;
            prefs.begin(CONFIG_NAMESPACE, false);
            prefs.putBytes("config", &deviceConfig, sizeof(DeviceConfig));
            prefs.putUChar(CONFIG_SCHEMA_KEY, CONFIG_SCHEMA_VERSION);
            prefs.end();
        }
        if (configNeedsExternalMigrationSave)
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG] Persisting migrated external sensor settings to SPIFFS");
            saveConfigToSPIFFS();
            configNeedsExternalMigrationSave = false;
        }
        return true;
    }

    // Fall back to Preferences storage
    SENNSE_DEBUG_PRINTLN("[CONFIG][INFO] Loading configuration from Preferences");
    Preferences prefs;
    if (!beginPreferencesReadOnlyIfPresent(prefs, CONFIG_NAMESPACE))
    {
        deviceConfig = DEFAULT_CONFIG;
        return false;
    }

    // Check if configuration exists
    size_t configSize = prefs.getBytesLength("config");
    const uint8_t configSchema = prefs.getUChar(CONFIG_SCHEMA_KEY, 0U);
    if (configSchema == 2U && configSize == sizeof(DeviceConfigV2))
    {
        DeviceConfigV2 previous{};
        const size_t bytesRead = prefs.getBytes("config", &previous, sizeof(previous));
        prefs.end();
        if (bytesRead != sizeof(previous))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read schema 2 Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }
        copyCommonConfig(previous);
        deviceConfig.externalSensorsEnabled = previous.e0Enabled || previous.e1Enabled;
        SENNSE_DEBUG_PRINTF("[CONFIG] Migrated schema 2 e0Enabled/e1Enabled to externalSensorsEnabled=%s\n",
                            deviceConfig.externalSensorsEnabled ? "true" : "false");
        saveConfig();
        return true;
    }

    if (configSchema == 6U && configSize == sizeof(DeviceConfigV6))
    {
        DeviceConfigV6 previous{};
        const size_t bytesRead = prefs.getBytes("config", &previous, sizeof(previous));
        prefs.end();
        if (bytesRead != sizeof(previous))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read schema 6 Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }
        copyCommonConfig(previous);
        deviceConfig.externalSensorsEnabled = previous.externalSensorsEnabled;
        deviceConfig.wifiAuthMode = previous.wifiAuthMode;
        strlcpy(deviceConfig.wifiEapIdentity, previous.wifiEapIdentity, sizeof(deviceConfig.wifiEapIdentity));
        strlcpy(deviceConfig.wifiEapUsername, previous.wifiEapUsername, sizeof(deviceConfig.wifiEapUsername));
        deviceConfig.sdLogEnabled = previous.sdLogEnabled;
        SENNSE_DEBUG_PRINTLN("[CONFIG] Migrated schema 6 configuration (MQTT over TLS: off)");
        saveConfig();
        return true;
    }

    if (configSchema == 5U && configSize == sizeof(DeviceConfigV5))
    {
        DeviceConfigV5 previous{};
        const size_t bytesRead = prefs.getBytes("config", &previous, sizeof(previous));
        prefs.end();
        if (bytesRead != sizeof(previous))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read schema 5 Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }
        copyCommonConfig(previous);
        deviceConfig.externalSensorsEnabled = previous.externalSensorsEnabled;
        deviceConfig.wifiAuthMode = previous.wifiAuthMode;
        strlcpy(deviceConfig.wifiEapIdentity, previous.wifiEapIdentity, sizeof(deviceConfig.wifiEapIdentity));
        strlcpy(deviceConfig.wifiEapUsername, previous.wifiEapUsername, sizeof(deviceConfig.wifiEapUsername));
        SENNSE_DEBUG_PRINTLN("[CONFIG] Migrated schema 5 configuration (microSD log: on)");
        saveConfig();
        return true;
    }

    if (configSchema == 4U && configSize == sizeof(DeviceConfigV4))
    {
        DeviceConfigV4 previous{};
        const size_t bytesRead = prefs.getBytes("config", &previous, sizeof(previous));
        prefs.end();
        if (bytesRead != sizeof(previous))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read schema 4 Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }
        copyCommonConfig(previous);
        deviceConfig.externalSensorsEnabled = previous.externalSensorsEnabled;
        SENNSE_DEBUG_PRINTLN("[CONFIG] Migrated schema 4 configuration (Wi-Fi mode: WPA-Personal)");
        saveConfig();
        return true;
    }

    if (configSchema == 3U && configSize == sizeof(DeviceConfigV3))
    {
        DeviceConfigV3 previous{};
        const size_t bytesRead = prefs.getBytes("config", &previous, sizeof(previous));
        prefs.end();
        if (bytesRead != sizeof(previous))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read schema 3 Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }
        copyCommonConfig(previous);
        deviceConfig.externalSensorsEnabled = previous.externalSensorsEnabled;
        SENNSE_DEBUG_PRINTF("[CONFIG] Migrated schema 3 externalSensorsEnabled=%s\n",
                            deviceConfig.externalSensorsEnabled ? "true" : "false");
        saveConfig();
        return true;
    }

    if (configSchema < 2U && configSize == sizeof(LegacyDeviceConfig))
    {
        LegacyDeviceConfig legacy{};
        const size_t bytesRead = prefs.getBytes("config", &legacy, sizeof(legacy));
        prefs.end();
        if (bytesRead != sizeof(legacy))
        {
            SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to read legacy Preferences configuration");
            deviceConfig = DEFAULT_CONFIG;
            return false;
        }

        copyCommonConfig(legacy);
        deviceConfig.externalSensorsEnabled = legacy.hasTwoBME;
        SENNSE_DEBUG_PRINTF("[CONFIG] Migrated legacy Preferences hasTwoBME to externalSensorsEnabled=%s\n",
                            deviceConfig.externalSensorsEnabled ? "true" : "false");
        printConfig();
        saveConfig();
        return true;
    }

    if (configSize != sizeof(DeviceConfig) || configSchema != CONFIG_SCHEMA_VERSION)
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][WARN] No valid configuration found; using defaults");
        prefs.end();
        deviceConfig = DEFAULT_CONFIG;
        return false;
    }

    // Load configuration
    size_t bytesRead = prefs.getBytes("config", &deviceConfig, sizeof(DeviceConfig));
    prefs.end();

    if (bytesRead == sizeof(DeviceConfig))
    {
        // Always update firmware version to the latest default
        strcpy(deviceConfig.firmwareVersion, DEFAULT_CONFIG.firmwareVersion);
        strcpy(deviceConfig.firmwareTitle, DEFAULT_CONFIG.firmwareTitle);

        SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Configuration loaded from Preferences");
        SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Firmware version updated to: %s\n", deviceConfig.firmwareVersion);
        printConfig();

        // Keep the SPIFFS copy in step
        saveConfigToSPIFFS();
        return true;
    }
    else
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to load configuration; using defaults");
        deviceConfig = DEFAULT_CONFIG;
        return false;
    }
}

// Save configuration to flash memory (saves to both Preferences and SPIFFS)
bool saveConfig()
{
    bool prefsSuccess = false;
    bool spiffsSuccess = false;

    // Save to Preferences
    Preferences prefs;
    prefs.begin(CONFIG_NAMESPACE, false); // Read-write mode

    size_t bytesWritten = prefs.putBytes("config", &deviceConfig, sizeof(DeviceConfig));
    size_t schemaWritten = prefs.putUChar(CONFIG_SCHEMA_KEY, CONFIG_SCHEMA_VERSION);
    prefs.end();

    if (bytesWritten == sizeof(DeviceConfig) && schemaWritten == sizeof(uint8_t))
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Configuration saved to Preferences");
        prefsSuccess = true;
    }
    else
    {
        SENNSE_DEBUG_PRINTLN("[CONFIG][ERROR] Failed to save configuration to Preferences");
    }

    // Also save to SPIFFS JSON file
    spiffsSuccess = saveConfigToSPIFFS();

    return prefsSuccess || spiffsSuccess;
}

// Reset configuration to defaults
void resetConfig()
{
    deviceConfig = DEFAULT_CONFIG;
    saveConfigToSPIFFS(); // Also update SPIFFS file
    SENNSE_DEBUG_PRINTLN("[CONFIG][OK] Configuration reset to defaults");
}

// Print current configuration (hide sensitive data)
void printConfig()
{
    SENNSE_DEBUG_PRINTLN("[CONFIG][INFO] Current configuration:");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Onboarding completed: %s\n", deviceConfig.onboardingCompleted ? "Yes" : "No");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Wi-Fi network: %s\n", strlen(deviceConfig.wifiSSID) > 0 ? "configured" : "not configured");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] WiFi password: %s\n", strlen(deviceConfig.wifiPassword) > 0 ? "[Set]" : "[Not set]");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Wi-Fi security: %s\n", wifiAuthModeToString(deviceConfig.wifiAuthMode));
    if (isWifiEnterprise())
    {
        SENNSE_DEBUG_PRINTF("[CONFIG][INFO] EAP username: %s\n", strlen(deviceConfig.wifiEapUsername) > 0 ? "configured" : "not configured");
        SENNSE_DEBUG_PRINTF("[CONFIG][INFO] EAP CA certificate: %s\n", SPIFFS.exists(SPIFFS_WIFI_CA_FILE) ? "installed (server validated)" : "not installed (server NOT validated)");
    }
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Network addressing: %s\n", deviceConfig.staticIP != IPAddress(0, 0, 0, 0) ? "static" : "DHCP");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] ThingsBoard endpoint: %s\n", strlen(deviceConfig.thingsBoardServer) > 0 ? "configured" : "not configured");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] MQTT transport: %s, port %u\n", deviceConfig.thingsBoardTls ? "TLS" : "plain",
                        static_cast<unsigned>(deviceConfig.thingsBoardPort));
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] ThingsBoard token: %s\n", strlen(deviceConfig.thingsBoardToken) > 0 ? "[Set]" : "[Not set]");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Max message size: %d\n", deviceConfig.maxMessageSize);
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] LoRa enabled: %s\n", deviceConfig.loraEnabled ? "Yes" : "No");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] LoRa DevEUI: %s\n", strlen(deviceConfig.loraDevEUI) > 0 ? "configured" : "not configured");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] LoRa AppEUI: %s\n", strlen(deviceConfig.loraAppEUI) > 0 ? "configured" : "not configured");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] LoRa AppKey: %s\n", strlen(deviceConfig.loraAppKey) > 0 ? "[Set]" : "[Not set]");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] LoRa App port: %d\n", deviceConfig.loraAppPort);
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Firmware: %s v%s\n", deviceConfig.firmwareTitle, deviceConfig.firmwareVersion);
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Base sample/log interval: %u seconds\n", deviceConfig.baseIntervalSeconds);
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Data send every: %u base intervals (TB & LoRa)\n", deviceConfig.dataSendEvery);
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] BME calibration mode: %s\n", deviceConfig.bmeCalibrationMode ? "Enabled" : "Disabled");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] External sensors: %s\n",
                        deviceConfig.externalSensorsEnabled ? "Enabled" : "Disabled");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] microSD log: %s\n", deviceConfig.sdLogEnabled ? "Enabled" : "Disabled");
    SENNSE_DEBUG_PRINTF("[CONFIG][INFO] Connection priority: %s\n", deviceConfig.connectionPriority ? "ETH -> WiFi -> LoRa" : "ETH -> LoRa -> WiFi");
}

// Validate configuration
bool isConfigValid()
{
    if (!deviceConfig.onboardingCompleted)
        return false;

    // Ethernet is available independently of Wi-Fi configuration.
    const bool thingsBoardConfigured =
        strlen(deviceConfig.thingsBoardServer) > 0 &&
        strlen(deviceConfig.thingsBoardToken) > 0 &&
        deviceConfig.thingsBoardPort != 0;

    // loraBegin() requires valid OTAA identifiers and key. A zero port is
    // accepted because do_send() maps it to application port 2.
    const bool applicationPortValid = deviceConfig.loraAppPort <= 223;
    const bool loraConfigured =
        deviceConfig.loraEnabled &&
        isValidHexField(deviceConfig.loraDevEUI, 16) &&
        isValidHexField(deviceConfig.loraAppEUI, 16) &&
        isValidHexField(deviceConfig.loraAppKey, 32) &&
        applicationPortValid;

    return thingsBoardConfigured || loraConfigured;
}

// ---------------------------------------------------------------------------
// Wi-Fi authentication helpers (WPA2-Enterprise support, schema 5)
// ---------------------------------------------------------------------------

bool isWifiEnterprise()
{
    return deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_PEAP ||
           deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_TTLS;
}

const char *wifiAuthModeToString(uint8_t mode)
{
    switch (mode)
    {
    case WIFI_AUTH_MODE_PEAP: return "peap";
    case WIFI_AUTH_MODE_TTLS: return "ttls";
    default: return "psk";
    }
}

uint8_t wifiAuthModeFromString(const char *value)
{
    if (value == nullptr)
        return WIFI_AUTH_MODE_PSK;
    if (strcasecmp(value, "peap") == 0)
        return WIFI_AUTH_MODE_PEAP;
    if (strcasecmp(value, "ttls") == 0)
        return WIFI_AUTH_MODE_TTLS;
    return WIFI_AUTH_MODE_PSK;
}

namespace
{
// Returns the PEM file, or an empty string when it is missing or is not a
// plausible PEM certificate.
String loadPemFile(const char *path, size_t maxBytes, const char *what)
{
    if (!SPIFFS.exists(path))
        return String();

    File file = SPIFFS.open(path, "r");
    if (!file)
        return String();
    if (file.size() == 0 || file.size() > maxBytes)
    {
        Serial.printf("[CONFIG][ERROR] %s CA certificate file has an invalid size; ignored\n", what);
        file.close();
        return String();
    }
    String pem = file.readString();
    file.close();
    if (pem.indexOf("-----BEGIN CERTIFICATE-----") < 0)
    {
        Serial.printf("[CONFIG][ERROR] %s CA certificate is not PEM; ignored\n", what);
        return String();
    }
    return pem;
}

bool savePemFile(const char *path, size_t maxBytes, const char *what, const String &pem)
{
    if (pem.length() == 0 || pem.length() > maxBytes ||
        pem.indexOf("-----BEGIN CERTIFICATE-----") < 0 ||
        pem.indexOf("-----END CERTIFICATE-----") < 0)
    {
        Serial.printf("[CONFIG][ERROR] Rejected %s CA certificate (not a PEM certificate or too large)\n", what);
        return false;
    }
    File file = SPIFFS.open(path, "w");
    if (!file)
    {
        Serial.printf("[CONFIG][ERROR] Failed to create %s CA certificate file\n", what);
        return false;
    }
    const size_t written = file.print(pem);
    file.close();
    if (written != pem.length())
    {
        SPIFFS.remove(path);
        Serial.printf("[CONFIG][ERROR] Failed to write %s CA certificate\n", what);
        return false;
    }
    Serial.printf("[CONFIG][OK] %s CA certificate saved\n", what);
    return true;
}

bool removePemFile(const char *path, const char *what)
{
    if (!SPIFFS.exists(path))
        return true;
    const bool removed = SPIFFS.remove(path);
    Serial.printf(removed ? "[CONFIG][OK] %s CA certificate removed\n"
                          : "[CONFIG][ERROR] Failed to remove %s CA certificate\n", what);
    return removed;
}
} // namespace

String loadWifiCaCert() { return loadPemFile(SPIFFS_WIFI_CA_FILE, WIFI_CA_MAX_BYTES, "Wi-Fi"); }
bool saveWifiCaCert(const String &pem) { return savePemFile(SPIFFS_WIFI_CA_FILE, WIFI_CA_MAX_BYTES, "Wi-Fi", pem); }
bool removeWifiCaCert() { return removePemFile(SPIFFS_WIFI_CA_FILE, "Wi-Fi"); }

String loadMqttCaCert() { return loadPemFile(SPIFFS_MQTT_CA_FILE, MQTT_CA_MAX_BYTES, "MQTT"); }
bool saveMqttCaCert(const String &pem) { return savePemFile(SPIFFS_MQTT_CA_FILE, MQTT_CA_MAX_BYTES, "MQTT", pem); }
bool removeMqttCaCert() { return removePemFile(SPIFFS_MQTT_CA_FILE, "MQTT"); }

uint16_t mqttPortForTransport(bool tls, uint16_t currentPort)
{
    // Only the well-known ports are switched; a custom port is kept.
    if (tls && (currentPort == 0U || currentPort == 1883U || currentPort == 1884U))
        return MQTT_PORT_TLS_DEFAULT;
    if (!tls && (currentPort == 0U || currentPort == 8883U || currentPort == 8884U))
        return MQTT_PORT_PLAIN_DEFAULT;
    return currentPort;
}

const char *nodeIdentifier()
{
    static char id[12] = "";
    if (id[0] == '\0')
    {
        uint8_t mac[6] = {};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(id, sizeof(id), "SENNSE-%02X%02X", mac[4], mac[5]);
    }
    return id;
}
