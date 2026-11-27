#include "tb_controls.h"

#include <Arduino.h>
#include <ThingsBoard.h>
#include <Attribute_Request.h>
#include <ArduinoJson.h>
#include <array>
#include <string.h>

#include "config.h"
#include "thingsboard_client.h"


namespace
{
static volatile bool sharedAttrReceived = false;

void processSharedAttributes(JsonObjectConst const &data)
{
    Serial.println("[TB] Received shared attributes from server:");
    bool configChanged = false;

    // Process each attribute and update local config if different
    if (data.containsKey("baseIntervalSeconds")) {
        uint32_t val = data["baseIntervalSeconds"].as<uint32_t>();
        if (val >= 1 && val <= 86400 && val != deviceConfig.baseIntervalSeconds) {
            Serial.printf("  baseIntervalSeconds: %u -> %u\n", deviceConfig.baseIntervalSeconds, val);
            deviceConfig.baseIntervalSeconds = val;
            configChanged = true;
        }
    }

    if (data.containsKey("dataSendEvery")) {
        uint32_t val = data["dataSendEvery"].as<uint32_t>();
        if (val >= 1 && val <= 1000 && val != deviceConfig.dataSendEvery) {
            Serial.printf("  dataSendEvery: %u -> %u\n", deviceConfig.dataSendEvery, val);
            deviceConfig.dataSendEvery = val;
            configChanged = true;
        }
    }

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
    tb->sendAttributeData("bmeCalibrationMode", deviceConfig.bmeCalibrationMode);
    tb->sendAttributeData("connectionPriority", deviceConfig.connectionPriority);
    tb->sendAttributeData("externalSensorsEnabled", deviceConfig.externalSensorsEnabled);
    tb->sendAttributeData("baseIntervalSeconds", deviceConfig.baseIntervalSeconds);
    tb->sendAttributeData("dataSendEvery", deviceConfig.dataSendEvery);
    tb->sendAttributeData("loraEnabled", deviceConfig.loraEnabled);
    tb->sendAttributeData("loraAppPort", deviceConfig.loraAppPort);
    tb->sendAttributeData("loraAppKey", deviceConfig.loraAppKey);
    tb->sendAttributeData("loraDevEUI", deviceConfig.loraDevEUI);
    tb->sendAttributeData("loraAppEUI", deviceConfig.loraAppEUI);
    String ipStr = deviceConfig.staticIP.toString();
    tb->sendAttributeData("staticIP", ipStr.c_str());
}

void syncSharedAttributes()
{
    if (!tb || !tb->connected())
        return;

    Serial.println("[TB] Requesting shared attributes from server...");
    sharedAttrReceived = false;

    // List of shared attributes we want to sync - must match MAX_SHARED_ATTRS
    constexpr size_t MAX_SHARED_ATTRS = 14U;
    constexpr uint64_t ATTR_REQUEST_TIMEOUT_US = 5000U * 1000U; // 5 seconds
    constexpr std::array<const char*, MAX_SHARED_ATTRS> SHARED_ATTRS = {
        "baseIntervalSeconds",
        "dataSendEvery",
        "bmeCalibrationMode",
        "connectionPriority",
        "externalSensorsEnabled",
        "e0Enabled",
        "e1Enabled",
        "hasTwoBME",
        "loraEnabled",
        "loraAppPort",
        "loraDevEUI",
        "loraAppEUI",
        "loraAppKey",
        "staticIP"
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
