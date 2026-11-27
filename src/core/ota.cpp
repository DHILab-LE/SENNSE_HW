#include "ota.h"

#include <Arduino.h>
#include <ThingsBoard.h>
#include <OTA_Firmware_Update.h>
#include <Espressif_Updater.h>

#include "config.h"
#include "thingsboard_client.h"


namespace
{
// These objects have static lifetime because ThingsBoard retains the API
// pointer for the lifetime of its client instance.
Espressif_Updater<> updater;
OTA_Firmware_Update<> ota;

bool updateRequestSent = false;
bool updateSubscriptionSent = false;
bool otaInProgress = false;

void update_starting_callback()
{
    Serial.println();
    Serial.println("========================================");
    Serial.println("OTA UPDATE STARTING...");
    Serial.print("Current version: ");
    Serial.println(deviceConfig.firmwareVersion);
    Serial.println("Downloading new firmware...");
    Serial.println("========================================");
    otaInProgress = true;
}

void finished_callback(const bool &success)
{
    otaInProgress = false;
    if (success)
    {
        Serial.println("Done, Reboot now");
        esp_restart();
        return;
    }
    Serial.println("Downloading firmware failed");
}

void progress_callback(const size_t &current, const size_t &total)
{
    Serial.printf("Progress %.2f%%\n", static_cast<float>(current * 100U) / total);
}
} // namespace

IAPI_Implementation *otaGetThingsBoardApi()
{
    return &ota;
}

bool otaIsInProgress()
{
    return otaInProgress;
}

void otaStopFirmwareUpdate()
{
    ota.Stop_Firmware_Update();
}

// Request the current firmware assignment and subscribe to changes while this
// normal MQTT transmission session remains open.
void handleOTASetup()
{
    if (otaInProgress)
        return;

    if (!tb || !tb->connected())
        return;

    const OTA_Update_Callback callback(deviceConfig.firmwareTitle, deviceConfig.firmwareVersion,
                                      &updater, &finished_callback, &progress_callback,
                                      &update_starting_callback, deviceConfig.firmwareFailureRetries,
                                      deviceConfig.firmwarePacketSize);

    if (!updateRequestSent)
    {
        Serial.println("[OTA] Checking firmware assignment for this telemetry session");
        updateRequestSent = ota.Start_Firmware_Update(callback);
        Serial.printf("[OTA] Firmware assignment request %s\n", updateRequestSent ? "sent" : "failed");
    }

    if (!updateSubscriptionSent)
    {
        updateSubscriptionSent = ota.Subscribe_Firmware_Update(callback);
        Serial.printf("[OTA] Firmware attribute subscription %s\n",
                      updateSubscriptionSent ? "active" : "failed");
    }
}
