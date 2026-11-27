#include "transmission.h"

#include <Arduino.h>

#include "config.h"
#include "data_buffer.h"
#include "lora.h"
#include "network.h"
#include "ota.h"
#include "sd_log.h"
#include "phase_timing.h"
#include "tb_controls.h"
#include "telemetry_record.h"
#include "thingsboard_client.h"

namespace Transmission
{
namespace
{
constexpr uint32_t ETHERNET_IP_TIMEOUT_MS = 10000U;
// Time allowed for ThingsBoard to answer the firmware-version request.
constexpr uint32_t OTA_RESPONSE_WINDOW_MS = 5500U;
constexpr uint8_t WIFI_ATTEMPTS = 3U;
constexpr uint8_t LORA_SEND_ATTEMPTS = 3U;
constexpr uint32_t LORA_SEND_TIMEOUT_MS = 6000U;
constexpr uint32_t LORA_JOIN_WINDOW_BOOST_MS = 3800U;

/** @brief Gives an available OTA update the chance to start and complete on the open session. */
void runOtaCheck()
{
    if (!tb || !tb->connected())
        return;

    PHASE_SCOPE(OtaCheck);
    handleOTASetup();

    const uint32_t startMs = millis();
    while (tb->connected() && !otaIsInProgress() &&
           static_cast<uint32_t>(millis() - startMs) < OTA_RESPONSE_WINDOW_MS)
    {
        tb->loop();
        delay(10);
    }

    // Keep the transport up for the whole download.
    while (otaIsInProgress() && tb->connected())
    {
        tb->loop();
        delay(10);
    }
    if (otaIsInProgress())
    {
        Serial.println("[OTA] MQTT disconnected during update; aborting safely");
        otaStopFirmwareUpdate();
    }
}

/**
 * @brief Sends over an open ThingsBoard session (Ethernet or Wi-Fi).
 *
 * Order: shared-attribute sync, buffered records (oldest first), current
 * record, OTA check.
 */
bool sendOverThingsBoard(const Data &currentSample, bool sampleBuffered,
                         const char *transport, bool currentSampleValid)
{
    if (!tb || !tb->connected())
        return false;

    PHASE_BEGIN(CloudSend);
    syncSharedAttributes();
    publishConfigAttributes();

    bool sent = true;
    const uint32_t bufferedBefore = getBufferCount();
    if (bufferedBefore > 0)
    {
        const uint32_t count = sendBufferedReadings(transport);
        sent = count > 0 && getBufferCount() == 0;
    }
    else if (sampleBuffered)
    {
        sent = false;
    }
    if (!sampleBuffered && currentSampleValid)
    {
        const bool currentSent = sendTelemetryRecord(currentSample, TelemetryRecord::Origin::Live, transport);
        sent = currentSent && (bufferedBefore == 0 || getBufferCount() == 0);
    }

    if (sent && tb->connected())
    {
        // Let the MQTT client flush the queued messages.
        for (uint8_t i = 0; i < 3; ++i)
        {
            tb->loop();
            delay(100);
        }
    }

    PHASE_END(CloudSend);
    if (tb->connected())
        runOtaCheck();
    return sent;
}

bool tryEthernet(const Data &sample, bool sampleBuffered, bool currentSampleValid)
{
    PHASE_SCOPE(Ethernet);
    Serial.println("[NETWORK] Attempt Ethernet");
    PHASE_BEGIN(EthernetLink);
    const bool linkUp = startEthernetForTransmission(ETHERNET_IP_TIMEOUT_MS);
    PHASE_END(EthernetLink);
    if (!linkUp)
    {
        Serial.println("[ETH] Link/IP unavailable; continuing fallback");
        PHASE_BEGIN(EthernetStop);
        stopEthernetAfterTransmission();
        PHASE_END(EthernetStop);
        return false;
    }

    PHASE_BEGIN(CloudConnect);
    const bool connected = connectToThingsBoard();
    PHASE_END(CloudConnect);
    const bool sent = connected && sendOverThingsBoard(sample, sampleBuffered, "Ethernet", currentSampleValid);
    if (!sent)
        Serial.println("[ETH] ThingsBoard transmission failed; continuing fallback");
    PHASE_BEGIN(EthernetStop);
    stopEthernetAfterTransmission();
    PHASE_END(EthernetStop);
    return sent;
}

bool tryWiFi(const Data &sample, bool sampleBuffered, bool currentSampleValid)
{
    PHASE_SCOPE(WiFi);
    for (uint8_t attempt = 1; attempt <= WIFI_ATTEMPTS; ++attempt)
    {
        Serial.printf("[NETWORK] Wi-Fi attempt %u/%u\n", attempt, WIFI_ATTEMPTS);
        const WiFiConnectResult result = connectWiFiForTransmission();
        const bool sent = result == WiFiConnectResult::Ready &&
                          sendOverThingsBoard(sample, sampleBuffered, "WiFi", currentSampleValid);
        PHASE_BEGIN(WiFiStop);
        disconnectWiFiForPowerSaving();
        PHASE_END(WiFiStop);
        // Only a failed association is worth another attempt: the cloud
        // connection was already retried on the open Wi-Fi session.
        if (result != WiFiConnectResult::NotAssociated)
        {
            if (result == WiFiConnectResult::CloudUnreachable)
                Serial.println("[NETWORK] Wi-Fi up but ThingsBoard unreachable; no further Wi-Fi attempts");
            return sent;
        }
    }
    return false;
}

/**
 * @brief Sends the buffered records (oldest first), then the current one.
 *
 * One record per uplink: 36 bytes fit every EU868 data rate.
 */
bool tryLoRa(const Data &sample, bool sampleBuffered, bool currentSampleValid)
{
    if (!deviceConfig.loraEnabled)
        return false;

    PHASE_SCOPE(LoRa);
    current_connection = LORA;
    if (!loraIsInitialized())
    {
        PHASE_BEGIN(LoRaInit);
        const bool ready = loraBegin();
        if (ready)
            loraBoostJoinWindow(LORA_JOIN_WINDOW_BOOST_MS);
        PHASE_END(LoRaInit);
        if (!ready)
            return false;
    }

    bool sentAny = false;
    while (getBufferCount() > 0)
    {
        Data buffered{};
        int64_t timestamp = 0;
        if (!getBufferedReading(0, buffered, timestamp) ||
            !loraJoinAndSend(TelemetryRecord::fromData(buffered, TelemetryRecord::Origin::Buffered),
                             LORA_SEND_ATTEMPTS, LORA_SEND_TIMEOUT_MS))
        {
            PHASE_BEGIN(LoRaStop);
            loraEnd();
            PHASE_END(LoRaStop);
            return false;
        }
        SdLog::noteSent(buffered, "LoRa");
        removeBufferedReadings(1);
        sentAny = true;
    }

    // A current sample that was buffered has just been sent with the backlog.
    if (currentSampleValid && (!sentAny || !sampleBuffered))
    {
        sentAny = loraJoinAndSend(TelemetryRecord::fromData(sample, TelemetryRecord::Origin::Live),
                                  LORA_SEND_ATTEMPTS, LORA_SEND_TIMEOUT_MS);
        if (sentAny)
            SdLog::noteSent(sample, "LoRa");
    }
    PHASE_BEGIN(LoRaStop);
    loraEnd();
    PHASE_END(LoRaStop);
    return sentAny;
}
} // namespace

bool sendWithFallback(const Data &sample, bool sampleBuffered, bool currentSampleValid)
{
    PHASE_SCOPE(Transmission);
    // A nonnegative profile transport selects a fixed transport for each cycle.
    // -1 uses the configured fallback order.
    switch (SENNSE_PROFILE_TRANSPORT)
    {
    case 0: return false;
    case 1: return tryEthernet(sample, sampleBuffered, currentSampleValid);
    case 2: return tryWiFi(sample, sampleBuffered, currentSampleValid);
    case 3: return tryLoRa(sample, sampleBuffered, currentSampleValid);
    default: break;
    }

    if (tryEthernet(sample, sampleBuffered, currentSampleValid))
        return true;

    if (deviceConfig.connectionPriority)
    {
        Serial.println("[NETWORK] Fallback: Wi-Fi");
        if (tryWiFi(sample, sampleBuffered, currentSampleValid))
            return true;
        if (deviceConfig.loraEnabled)
        {
            Serial.println("[NETWORK] Fallback: LoRa");
            return tryLoRa(sample, sampleBuffered, currentSampleValid);
        }
        return false;
    }

    if (deviceConfig.loraEnabled)
    {
        Serial.println("[NETWORK] Fallback: LoRa");
        if (tryLoRa(sample, sampleBuffered, currentSampleValid))
            return true;
    }
    Serial.println("[NETWORK] Fallback: Wi-Fi");
    return tryWiFi(sample, sampleBuffered, currentSampleValid);
}
} // namespace Transmission
