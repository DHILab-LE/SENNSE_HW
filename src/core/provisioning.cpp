#include "provisioning.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <SPIFFS.h>
#include <esp_mac.h>
#include <esp_sleep.h>
#include <string.h>

#include "config.h"
#include "data_buffer.h"

// Protocol: docs/specs/serial-provisioning.md.
namespace Provisioning
{
namespace
{
constexpr uint32_t WINDOW_MS = 2000U;      // Listening time after start-up.
constexpr uint32_t WINDOW_MAX_MS = 30000U; // Upper bound when the host keeps asking.
constexpr size_t REQUEST_MAX_BYTES = 8192U;
constexpr size_t DOCUMENT_CAPACITY = 12288U;
constexpr int PROTOCOL_VERSION = 1;

#if defined(SENNSE_BOARD_GEN25)
constexpr const char *BOARD = "gen25";
#elif defined(SENNSE_BOARD_GEN2)
constexpr const char *BOARD = "gen2";
#else
constexpr const char *BOARD = "gen3";
#endif

void reply(const char *text)
{
    Serial.print("\nSENNSE-PROV ");
    Serial.println(text);
    Serial.flush();
}

void replyError(const char *code, const char *message)
{
    Serial.printf("\nSENNSE-PROV ERROR %s %s\n", code, message);
    Serial.flush();
}

void replyHello(bool configured)
{
    StaticJsonDocument<512> doc;
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char macText[18];
    snprintf(macText, sizeof(macText), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
    doc["protocol"] = PROTOCOL_VERSION;
    doc["nodeId"] = nodeIdentifier();
    doc["mac"] = macText;
    doc["board"] = BOARD;
    doc["firmwareTitle"] = deviceConfig.firmwareTitle;
    doc["firmwareVersion"] = deviceConfig.firmwareVersion;
    doc["configured"] = configured;
    if (configured)
    {
        doc["thingsBoardServer"] = deviceConfig.thingsBoardServer;
        doc["thingsBoardPort"] = deviceConfig.thingsBoardPort;
    }
    char json[384];
    serializeJson(doc, json, sizeof(json));
    Serial.print("\nSENNSE-PROV HELLO ");
    Serial.println(json);
    Serial.flush();
}

// ------------------------------------------------------------- validation

struct StringField
{
    const char *key;
    size_t maxBytes;
};

// Limits are the DeviceConfig buffer sizes minus the terminator.
const StringField STRING_FIELDS[] = {
    {"wifiSSID", sizeof(DeviceConfig::wifiSSID) - 1U},
    {"wifiPassword", sizeof(DeviceConfig::wifiPassword) - 1U},
    {"wifiEapIdentity", sizeof(DeviceConfig::wifiEapIdentity) - 1U},
    {"wifiEapUsername", sizeof(DeviceConfig::wifiEapUsername) - 1U},
    {"thingsBoardServer", sizeof(DeviceConfig::thingsBoardServer) - 1U},
    {"thingsBoardToken", sizeof(DeviceConfig::thingsBoardToken) - 1U},
    {"staticIP", 15U},
};

struct IntegerField
{
    const char *key;
    long minimum;
    long maximum;
};

const IntegerField INTEGER_FIELDS[] = {
    {"thingsBoardPort", 1L, 65535L}, {"maxMessageSize", 512L, 8192L}, {"loraAppPort", 0L, 223L},
    {"dataSendEvery", 1L, 288L},     {"firmwareFailureRetries", 0L, 255L}, {"firmwarePacketSize", 256L, 65535L},
};

const char *const BOOLEAN_FIELDS[] = {"loraEnabled",   "connectionPriority", "externalSensorsEnabled",
                                      "sdLogEnabled",  "sendChannelValues",  "bmeCalibrationMode",
                                      "clearQueue"};

bool isHex(const char *value, size_t length)
{
    if (strlen(value) != length)
        return false;
    for (size_t i = 0U; i < length; ++i)
        if (!isxdigit(static_cast<unsigned char>(value[i])))
            return false;
    return true;
}

/// Checks every key; on error writes the offending key to @p badKey.
bool validate(JsonObjectConst config, const char *&badKey)
{
    for (const StringField &field : STRING_FIELDS)
    {
        JsonVariantConst value = config[field.key];
        if (value.isNull())
            continue;
        if (!value.is<const char *>() || strlen(value.as<const char *>()) > field.maxBytes)
        {
            badKey = field.key;
            return false;
        }
    }
    for (const IntegerField &field : INTEGER_FIELDS)
    {
        JsonVariantConst value = config[field.key];
        if (value.isNull())
            continue;
        if (!value.is<long>() || value.as<long>() < field.minimum || value.as<long>() > field.maximum)
        {
            badKey = field.key;
            return false;
        }
    }
    for (const char *key : BOOLEAN_FIELDS)
    {
        JsonVariantConst value = config[key];
        if (!value.isNull() && !value.is<bool>())
        {
            badKey = key;
            return false;
        }
    }
    JsonVariantConst mode = config["wifiAuthMode"];
    if (!mode.isNull())
    {
        const char *text = mode.as<const char *>();
        if (text == nullptr || (strcmp(text, "psk") != 0 && strcmp(text, "peap") != 0 && strcmp(text, "ttls") != 0))
        {
            badKey = "wifiAuthMode";
            return false;
        }
    }
    JsonVariantConst ip = config["staticIP"];
    if (!ip.isNull())
    {
        IPAddress parsed;
        if (!parsed.fromString(ip.as<const char *>()))
        {
            badKey = "staticIP";
            return false;
        }
    }
    const struct
    {
        const char *key;
        size_t length;
    } HEX_FIELDS[] = {{"loraDevEUI", 16U}, {"loraAppEUI", 16U}, {"loraAppKey", 32U}};
    for (const auto &field : HEX_FIELDS)
    {
        JsonVariantConst value = config[field.key];
        if (value.isNull())
            continue;
        const char *text = value.as<const char *>();
        if (text == nullptr || (text[0] != '\0' && !isHex(text, field.length)))
        {
            badKey = field.key;
            return false;
        }
    }
    JsonVariantConst ca = config["wifiCaPem"];
    if (!ca.isNull() && (!ca.is<const char *>() || strlen(ca.as<const char *>()) > WIFI_CA_MAX_BYTES))
    {
        badKey = "wifiCaPem";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- storage

String readConfigFile()
{
    if (!SPIFFS.exists(SPIFFS_CONFIG_FILE))
        return String();
    File file = SPIFFS.open(SPIFFS_CONFIG_FILE, "r");
    if (!file)
        return String();
    String text = file.readString();
    file.close();
    return text;
}

bool writeConfigFile(const char *text, size_t length)
{
    File file = SPIFFS.open(SPIFFS_CONFIG_FILE, "w");
    if (!file)
        return false;
    const size_t written = file.write(reinterpret_cast<const uint8_t *>(text), length);
    file.close();
    return written == length;
}

/// Restores the configuration that was active before the request.
void restore(const String &previousFile, const DeviceConfig &previous)
{
    if (previousFile.length() > 0U)
        writeConfigFile(previousFile.c_str(), previousFile.length());
    else
        SPIFFS.remove(SPIFFS_CONFIG_FILE);
    deviceConfig = previous;
}

void applyConfiguration(const char *json)
{
    DynamicJsonDocument doc(DOCUMENT_CAPACITY);
    const DeserializationError error = deserializeJson(doc, json);
    if (error || !doc.is<JsonObject>())
    {
        replyError("json", error ? error.c_str() : "not an object");
        return;
    }
    JsonObject config = doc.as<JsonObject>();
    const char *badKey = nullptr;
    if (!validate(config, badKey))
    {
        replyError("field", badKey);
        return;
    }

    const bool clearQueue = config["clearQueue"] | false;
    const bool hasCa = config.containsKey("wifiCaPem");
    String caPem = hasCa ? String(config["wifiCaPem"].as<const char *>()) : String();
    config.remove("clearQueue");
    config.remove("wifiCaPem");
    config["onboardingCompleted"] = true;

    // The configuration file is the primary copy (loadConfig() reads it
    // first); it is written, loaded with the usual loader and checked before
    // the NVS copy is replaced.
    const String previousFile = readConfigFile();
    const DeviceConfig previous = deviceConfig;
    String text;
    serializeJson(doc, text);
    if (!writeConfigFile(text.c_str(), text.length()))
    {
        restore(previousFile, previous);
        replyError("storage", "config.json");
        return;
    }
    deviceConfig = DEFAULT_CONFIG;
    if (!loadConfigFromSPIFFS() || !isConfigValid())
    {
        restore(previousFile, previous);
        replyError("invalid", "incomplete configuration");
        return;
    }
    if (!saveConfig())
    {
        restore(previousFile, previous);
        replyError("storage", "configuration");
        return;
    }
    if (hasCa && !(caPem.length() > 0U ? saveWifiCaCert(caPem) : removeWifiCaCert()))
    {
        // The configuration is saved; only the certificate change failed.
        replyError("storage", "wifiCaPem");
        return;
    }
    if (clearQueue)
        removeBufferedReadings(getBufferCount());

    Serial.printf("[PROV] Configuration saved (%u keys)%s; restarting\n", static_cast<unsigned>(config.size()),
                  clearQueue ? ", queue cleared" : "");
    reply("OK");
    delay(200);
    ESP.restart();
}
} // namespace

void serviceAtBoot(bool configured)
{
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER || cause == ESP_SLEEP_WAKEUP_EXT0)
        return;

    const uint32_t start = millis();
    uint32_t deadline = start + WINDOW_MS;
    String line;
    line.reserve(256);
    bool overflow = false;
    while (static_cast<int32_t>(millis() - deadline) < 0)
    {
        while (Serial.available() > 0)
        {
            const char c = static_cast<char>(Serial.read());
            if (c == '\r')
                continue;
            if (c != '\n')
            {
                if (line.length() < REQUEST_MAX_BYTES)
                    line += c;
                else
                    overflow = true;
                continue;
            }
            if (overflow)
            {
                replyError("json", "line too long");
            }
            else if (line == "SENNSE?")
            {
                replyHello(configured);
                const uint32_t extended = millis() + WINDOW_MS;
                if (static_cast<int32_t>(extended - (start + WINDOW_MAX_MS)) < 0)
                    deadline = extended;
            }
            else if (line.startsWith("SENNSE-CONFIG "))
            {
                applyConfiguration(line.c_str() + strlen("SENNSE-CONFIG "));
                // Returns only after an error; the host may retry in the window.
                deadline = millis() + WINDOW_MS;
            }
            line = String();
            overflow = false;
        }
        delay(5);
    }
}
} // namespace Provisioning
