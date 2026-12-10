#include "transmission.h"

#include <Arduino.h>
#include "esp_sleep.h"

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
        for (uint8_t i = 0; i < 2; ++i)
        {
            tb->loop();
            delay(50);
        }
    }

    PHASE_END(CloudSend);
    // The firmware assignment arrives with the shared attributes: the OTA
    // response window is spent only when another version is assigned.
    if (tb->connected())
    {
        if (firmwareUpdateOffered())
            runOtaCheck();
        else
            reportFirmwareUpToDate();
    }
    // Keep the link up for the NTP answer when the clock needs it.
    completeTimeSync(5000U);
    return sent;
}

// Ethernet without a cable costs about 6 s per session (PHY power-up, link
// wait). After a session that saw no link, the next sessions skip Ethernet and
// it is probed again about once an hour. Every boot that is not a deep-sleep
// wake-up probes it (the counter in RTC memory is not trusted then).
constexpr uint8_t ETHERNET_SKIP_SESSIONS_MAX = 12U;
constexpr uint32_t ETHERNET_PROBE_PERIOD_S = 3600U;
RTC_DATA_ATTR uint8_t ethernetSkipsLeft = 0U;

bool deepSleepWake()
{
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    return cause == ESP_SLEEP_WAKEUP_TIMER || cause == ESP_SLEEP_WAKEUP_EXT0;
}

bool hasOtherTransport()
{
    return deviceConfig.wifiSSID[0] != '\0' || deviceConfig.loraEnabled;
}

uint8_t ethernetSkipSessions()
{
    // Sessions in one probe period: base interval x dataSendEvery per session.
    const uint32_t sessionS = static_cast<uint32_t>(SAMPLE_INTERVAL_SECONDS) *
                              (deviceConfig.dataSendEvery > 0 ? deviceConfig.dataSendEvery : 1U);
    uint32_t sessions = sessionS > 0U ? ETHERNET_PROBE_PERIOD_S / sessionS : 0U;
    if (sessions > 0U)
        sessions -= 1U; // the probing session itself
    return static_cast<uint8_t>(sessions > ETHERNET_SKIP_SESSIONS_MAX ? ETHERNET_SKIP_SESSIONS_MAX : sessions);
}

bool tryEthernet(const Data &sample, bool sampleBuffered, bool currentSampleValid)
{
#if defined(SENNSE_BOARD_GEN2)
    (void)sample;
    (void)sampleBuffered;
    (void)currentSampleValid;
    return false; // No Ethernet on the second-generation board.
#endif
    if (!deepSleepWake() || ethernetSkipsLeft > ETHERNET_SKIP_SESSIONS_MAX)
        ethernetSkipsLeft = 0U;
    if (ethernetSkipsLeft > 0U && hasOtherTransport())
    {
        ethernetSkipsLeft--;
        Serial.printf("[NETWORK] Ethernet skipped (no cable at the last attempt; next check in %u session(s))\n",
                      static_cast<unsigned>(ethernetSkipsLeft) + 1U);
        return false;
    }

    PHASE_SCOPE(Ethernet);
    // Set here, not only by the network event handler: that handler is
    // registered with the Ethernet driver, which skipped sessions never start
    // (the attributes then reported the MAC and IP of the idle Ethernet port).
    current_connection = ETHERNET;
    Serial.println("[NETWORK] Attempt Ethernet");
    PHASE_BEGIN(EthernetLink);
    const bool linkUp = startEthernetForTransmission(ETHERNET_IP_TIMEOUT_MS);
    PHASE_END(EthernetLink);
    if (!linkUp)
    {
        // Only a missing cable is remembered; a link without an address is retried.
        ethernetSkipsLeft = lastEthernetAttemptHadLink() ? 0U : ethernetSkipSessions();
        Serial.println("[ETH] Link/IP unavailable; continuing fallback");
        PHASE_BEGIN(EthernetStop);
        stopEthernetAfterTransmission();
        PHASE_END(EthernetStop);
        return false;
    }

    ethernetSkipsLeft = 0U;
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
    current_connection = WIFI;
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
#if defined(SENNSE_BOARD_GEN2)
    (void)sample;
    (void)sampleBuffered;
    (void)currentSampleValid;
    return false; // No LoRa radio on the second-generation board.
#endif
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
