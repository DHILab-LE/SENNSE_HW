#include "tb_controls.h"

#include <Arduino.h>
#include <ThingsBoard.h>
#include <Attribute_Request.h>
#include <ArduinoJson.h>
#include <array>
#include <string.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <rom/crc.h>

#include "config.h"
#include "data_buffer.h"
#include "network.h"
#include "provenance.h"
#include "sensors.h"
#include "thingsboard_client.h"


namespace
{
static volatile bool sharedAttrReceived = false;
// Firmware assigned on the server, read with the shared attributes.
static char assignedFwTitle[sizeof(DeviceConfig::firmwareTitle)] = "";
static char assignedFwVersion[sizeof(DeviceConfig::firmwareVersion)] = "";

// CRC of the last device attributes published, so that unchanged attributes
// are not sent again. RTC memory is trusted only after a deep-sleep wake-up
// (a new image may place it elsewhere), so every other boot publishes once.
RTC_DATA_ATTR static uint32_t publishedAttributesCrc = 0U;
RTC_DATA_ATTR static bool publishedAttributesValid = false;
RTC_DATA_ATTR static uint32_t reportedFirmwareCrc = 0U;
RTC_DATA_ATTR static bool reportedFirmwareValid = false;

void forgetPublishedStateAfterColdBoot()
{
    static bool checked = false;
    if (checked)
        return;
    checked = true;
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause != ESP_SLEEP_WAKEUP_TIMER && cause != ESP_SLEEP_WAKEUP_EXT0)
    {
        publishedAttributesValid = false;
        reportedFirmwareValid = false;
    }
}

void processSharedAttributes(JsonObjectConst const &data)
{
    Serial.println("[TB] Received shared attributes from server:");
    bool configChanged = false;

    strlcpy(assignedFwTitle, data["fw_title"] | "", sizeof(assignedFwTitle));
    strlcpy(assignedFwVersion, data["fw_version"] | "", sizeof(assignedFwVersion));

    // Process each attribute and update local config if different
    if (data.containsKey("baseIntervalSeconds") &&
        data["baseIntervalSeconds"].as<uint32_t>() != SAMPLE_INTERVAL_SECONDS) {
        // Fixed by the BSEC2 ULP mode; a different server value is ignored.
        Serial.printf("  baseIntervalSeconds ignored: fixed at %u s (BSEC2 ULP)\n",
                      static_cast<unsigned>(SAMPLE_INTERVAL_SECONDS));
    }

    if (data.containsKey("dataSendEvery")) {
        uint32_t val = data["dataSendEvery"].as<uint32_t>();
        if (val >= 1 && val <= 1000 && val != deviceConfig.dataSendEvery) {
            Serial.printf("  dataSendEvery: %u -> %u\n", deviceConfig.dataSendEvery, val);
            deviceConfig.dataSendEvery = val;
            configChanged = true;
        }
    }

    if (data.containsKey("sendChannelValues"))
    {
        const bool value = data["sendChannelValues"].as<bool>();
        if (value != deviceConfig.sendChannelValues)
        {
            Serial.printf("  sendChannelValues: %s -> %s\n",
                          deviceConfig.sendChannelValues ? "true" : "false", value ? "true" : "false");
            deviceConfig.sendChannelValues = value;
            configChanged = true;
        }
    }

    // Read and stored for compatibility; it has no effect (dropped in a later release).
    if (data.containsKey("bmeCalibrationMode")) {
        bool val = data["bmeCalibrationMode"].as<bool>();
        if (val != deviceConfig.bmeCalibrationMode) {
            Serial.printf("  bmeCalibrationMode: %s -> %s\n",
                deviceConfig.bmeCalibrationMode ? "true" : "false",
                val ? "true" : "false");
            deviceConfig.bmeCalibrationMode = val;
            configChanged = true;
        }
    }

    if (data.containsKey("connectionPriority")) {
        bool val = data["connectionPriority"].as<bool>();
        if (val != deviceConfig.connectionPriority) {
            Serial.printf("  connectionPriority: %s -> %s\n",
                deviceConfig.connectionPriority ? "true" : "false",
                val ? "true" : "false");
            deviceConfig.connectionPriority = val;
            configChanged = true;
        }
    }

    if (data.containsKey("sdLogEnabled"))
    {
        const bool value = data["sdLogEnabled"].as<bool>();
        if (value != deviceConfig.sdLogEnabled)
        {
            Serial.printf("  sdLogEnabled: %s -> %s\n",
                          deviceConfig.sdLogEnabled ? "true" : "false", value ? "true" : "false");
            deviceConfig.sdLogEnabled = value;
            configChanged = true;
        }
    }

    if (data.containsKey("externalSensorsEnabled"))
    {
        const bool value = data["externalSensorsEnabled"].as<bool>();
        if (value != deviceConfig.externalSensorsEnabled)
        {
            Serial.printf("  externalSensorsEnabled: %s -> %s\n",
                          deviceConfig.externalSensorsEnabled ? "true" : "false", value ? "true" : "false");
            deviceConfig.externalSensorsEnabled = value;
            configChanged = true;
        }
    }
    else if (data.containsKey("e0Enabled") || data.containsKey("e1Enabled"))
    {
        const bool value = (data["e0Enabled"] | false) || (data["e1Enabled"] | false);
        if (value != deviceConfig.externalSensorsEnabled)
        {
            Serial.printf("  legacy e0Enabled/e1Enabled -> externalSensorsEnabled=%s\n", value ? "true" : "false");
            deviceConfig.externalSensorsEnabled = value;
            configChanged = true;
        }
    }
    else if (data.containsKey("hasTwoBME"))
    {
        const bool value = data["hasTwoBME"].as<bool>();
        if (value != deviceConfig.externalSensorsEnabled)
        {
            Serial.printf("  legacy hasTwoBME -> externalSensorsEnabled=%s\n", value ? "true" : "false");
            deviceConfig.externalSensorsEnabled = value;
            configChanged = true;
        }
    }

    if (data.containsKey("loraEnabled")) {
        bool val = data["loraEnabled"].as<bool>();
        if (val != deviceConfig.loraEnabled) {
            Serial.printf("  loraEnabled: %s -> %s\n",
                deviceConfig.loraEnabled ? "true" : "false",
                val ? "true" : "false");
            deviceConfig.loraEnabled = val;
            configChanged = true;
        }
    }

    if (data.containsKey("loraAppPort")) {
        uint32_t val = data["loraAppPort"].as<uint32_t>();
        if (val >= 1 && val <= 255 && static_cast<uint8_t>(val) != deviceConfig.loraAppPort) {
            Serial.printf("  loraAppPort: %u -> %u\n", deviceConfig.loraAppPort, val);
            deviceConfig.loraAppPort = static_cast<uint8_t>(val);
            configChanged = true;
        }
    }

    if (data.containsKey("loraDevEUI")) {
        const char* val = data["loraDevEUI"].as<const char*>();
        if (val && strlen(val) == 16 && strcmp(val, deviceConfig.loraDevEUI) != 0) {
            Serial.println("[TB] LoRa DevEUI updated");
            strncpy(deviceConfig.loraDevEUI, val, sizeof(deviceConfig.loraDevEUI));
            deviceConfig.loraDevEUI[sizeof(deviceConfig.loraDevEUI) - 1] = '\0';
            configChanged = true;
        }
    }

    if (data.containsKey("loraAppEUI")) {
        const char* val = data["loraAppEUI"].as<const char*>();
        if (val && strlen(val) == 16 && strcmp(val, deviceConfig.loraAppEUI) != 0) {
            Serial.println("[TB] LoRa AppEUI updated");
            strncpy(deviceConfig.loraAppEUI, val, sizeof(deviceConfig.loraAppEUI));
            deviceConfig.loraAppEUI[sizeof(deviceConfig.loraAppEUI) - 1] = '\0';
            configChanged = true;
        }
    }

    if (data.containsKey("loraAppKey")) {
        const char* val = data["loraAppKey"].as<const char*>();
        if (val && strlen(val) == 32 && strcmp(val, deviceConfig.loraAppKey) != 0) {
            Serial.println("[TB] LoRa AppKey updated");
            strncpy(deviceConfig.loraAppKey, val, sizeof(deviceConfig.loraAppKey));
            deviceConfig.loraAppKey[sizeof(deviceConfig.loraAppKey) - 1] = '\0';
            configChanged = true;
        }
    }

    if (data.containsKey("staticIP")) {
        const char* val = data["staticIP"].as<const char*>();
        if (val) {
            IPAddress newIP;
            if (newIP.fromString(val) && !(newIP == deviceConfig.staticIP)) {
                Serial.println("[TB] Static IP updated");
                deviceConfig.staticIP = newIP;
                configChanged = true;
            }
        }
    }

    // Save config if any values changed
    if (configChanged) {
        Serial.println("[TB] Shared attributes changed, saving config...");
        saveConfig();
    } else {
        Serial.println("[TB] Shared attributes match local config");
    }

    sharedAttrReceived = true;
}
} // namespace

void publishConfigAttributes()
{
    if (!tb || !tb->connected())
        return;

    forgetPublishedStateAfterColdBoot();

    // One message instead of one per key. The LoRa AppKey is a secret and is
    // not published. bmeCalibrationMode has no effect and is not published.
    StaticJsonDocument<1536> doc;
    doc["nodeId"] = nodeIdentifier();
    doc["macAddress"] = getNetworkMAC();
    doc["connectionType"] = getConnectionTypeString();
    doc["ipAddress"] = getNetworkIP();
    doc["connectionPriority"] = deviceConfig.connectionPriority;
    doc["externalSensorsEnabled"] = deviceConfig.externalSensorsEnabled;
    doc["sdLogEnabled"] = deviceConfig.sdLogEnabled;
    doc["sendChannelValues"] = deviceConfig.sendChannelValues;

    // Record v2 provenance (identity and configuration of the measurements).
    char hex[9];
    snprintf(hex, sizeof(hex), "%08lx", static_cast<unsigned long>(Provenance::configCrc32()));
    doc["cfgCrc32"] = hex; // copied: non-const char array
    snprintf(hex, sizeof(hex), "%08lx", static_cast<unsigned long>(recordSequenceEpoch()));
    doc["seqEpoch"] = hex;
    char modules[384];
    if (Provenance::sensorModulesJson(modules, sizeof(modules)) > 0U)
        doc["sensorModules"] = serialized(modules);
    doc["bsecVersion"] = bsecVersionText();
    doc["baseIntervalSeconds"] = deviceConfig.baseIntervalSeconds;
    doc["dataSendEvery"] = deviceConfig.dataSendEvery;
    doc["loraEnabled"] = deviceConfig.loraEnabled;
    doc["loraAppPort"] = deviceConfig.loraAppPort;
    doc["loraDevEUI"] = deviceConfig.loraDevEUI;
    doc["loraAppEUI"] = deviceConfig.loraAppEUI;
    doc["staticIP"] = deviceConfig.staticIP.toString();
    doc["firmwareVersion"] = deviceConfig.firmwareVersion;
    char json[1280];
    const size_t length = serializeJson(doc, json, sizeof(json));
    const uint32_t crc = crc32_le(0U, reinterpret_cast<const uint8_t *>(json), length);

    // The signal strength changes at every session: sent on its own.
    if (current_connection == WIFI)
        tb->sendAttributeData("wifiRSSI", WiFi.RSSI());

    if (publishedAttributesValid && crc == publishedAttributesCrc)
        return;
    if (length == 0U || length >= sizeof(json) - 1U || !tb->sendAttributeString(json))
    {
        Serial.println("[TB] Device attributes: send FAILED");
        return;
    }
    publishedAttributesCrc = crc;
    publishedAttributesValid = true;
    Serial.printf("[TB] Device attributes published (%u bytes)\n", static_cast<unsigned>(length));
}

bool firmwareUpdateOffered()
{
    // Unknown (no answer): let the OTA module ask the server itself.
    if (!sharedAttrReceived)
        return true;
    return assignedFwVersion[0] != '\0' &&
           strcmp(assignedFwTitle, deviceConfig.firmwareTitle) == 0 &&
           strcmp(assignedFwVersion, deviceConfig.firmwareVersion) != 0;
}

void reportFirmwareUpToDate()
{
    if (!tb || !tb->connected())
        return;
    // Same keys the OTA module sends after a check, so that ThingsBoard closes
    // an update once the new image runs. Sent again only when the assignment
    // changes or after a boot that is not a deep-sleep wake-up.
    forgetPublishedStateAfterColdBoot();
    const uint32_t crc = crc32_le(0U, reinterpret_cast<const uint8_t *>(assignedFwVersion),
                                  strlen(assignedFwVersion));
    if (reportedFirmwareValid && crc == reportedFirmwareCrc)
        return;
    const bool runningAssigned = strcmp(assignedFwTitle, deviceConfig.firmwareTitle) == 0 &&
                                 strcmp(assignedFwVersion, deviceConfig.firmwareVersion) == 0;
    char json[128];
    snprintf(json, sizeof(json),
             "{\"current_fw_title\":\"%s\",\"current_fw_version\":\"%s\"%s}",
             deviceConfig.firmwareTitle, deviceConfig.firmwareVersion,
             runningAssigned ? ",\"fw_state\":\"UPDATED\"" : "");
    if (tb->sendTelemetryString(json))
    {
        reportedFirmwareCrc = crc;
        reportedFirmwareValid = true;
    }
}

void syncSharedAttributes()
{
    if (!tb || !tb->connected())
        return;

    Serial.println("[TB] Requesting shared attributes from server...");
    sharedAttrReceived = false;
    assignedFwTitle[0] = '\0';
    assignedFwVersion[0] = '\0';

    // List of shared attributes we want to sync - must match MAX_SHARED_ATTRS
    constexpr size_t MAX_SHARED_ATTRS = THINGSBOARD_MAX_SHARED_ATTRIBUTES;
    constexpr uint64_t ATTR_REQUEST_TIMEOUT_US = 5000U * 1000U; // 5 seconds
    constexpr std::array<const char*, MAX_SHARED_ATTRS> SHARED_ATTRS = {
        "baseIntervalSeconds",
        "dataSendEvery",
        "bmeCalibrationMode",
        "connectionPriority",
        "externalSensorsEnabled",
        "sdLogEnabled",
        "sendChannelValues",
        "e0Enabled",
        "e1Enabled",
        "hasTwoBME",
        "loraEnabled",
        "loraAppPort",
        "loraDevEUI",
        "loraAppEUI",
        "loraAppKey",
        "staticIP",
        "fw_title",
        "fw_version"
    };

    // Create callback for attribute request
    // Constructor: callback function, timeout (microseconds), timeout callback, attribute keys...
    const Attribute_Request_Callback<MAX_SHARED_ATTRS> sharedCallback(
        &processSharedAttributes,
        ATTR_REQUEST_TIMEOUT_US,
        nullptr,  // No timeout callback needed
        SHARED_ATTRS
    );

    // Send the request
    bool success = attrRequest.Shared_Attributes_Request(sharedCallback);

    if (!success) {
        Serial.println("[TB] Failed to request shared attributes");
        return;
    }

    // Wait for response (up to 5 seconds to match timeout)
    unsigned long startTime = millis();
    while (!sharedAttrReceived && millis() - startTime < 5000) {
        tb->loop();
        delay(50);
    }

    if (!sharedAttrReceived) {
        Serial.println("[TB] Timeout waiting for shared attributes response");
    }
}
