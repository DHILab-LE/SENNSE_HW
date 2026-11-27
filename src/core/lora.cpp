#include "lora.h"
#include "phase_timing.h"
#include "telemetry_record.h"

#include <Arduino.h>
#include <SPI.h>
#include <lmic.h>
#include <hal/hal.h>
#include <math.h>
#include <string.h>

#include "config.h"
#include "pins.h"
#include "board_power.h"
#include "logging.h"

// ---- Internal state ----
static bool lmicReady = false;         // LMIC initialized
static bool loraJoined = false;        // Set on EV_JOINED
static bool loraTxPending = false;
static bool loraTxComplete = false;

static uint8_t devEui_lsb[8];
static uint8_t appEui_lsb[8];
static uint8_t appKey_msb[16];

constexpr uint8_t QUEUE_ERROR_GROUP_COUNT = 5U;

struct QueueErrorGroup
{
    lmic_tx_error_t result = LMIC_ERROR_SUCCESS;
    uint16_t count = 0U;
    uint16_t payloadLength = 0U;
    u2_t lastOpmode = 0U;
    bool used = false;
};

struct QueueAttemptErrors
{
    QueueErrorGroup groups[QUEUE_ERROR_GROUP_COUNT]{};
};

static const char *lmicTxErrorName(lmic_tx_error_t result)
{
    switch (result)
    {
    case LMIC_ERROR_SUCCESS: return "LMIC_ERROR_SUCCESS";
    case LMIC_ERROR_TX_BUSY: return "LMIC_ERROR_TX_BUSY";
    case LMIC_ERROR_TX_TOO_LARGE: return "LMIC_ERROR_TX_TOO_LARGE";
    case LMIC_ERROR_TX_NOT_FEASIBLE: return "LMIC_ERROR_TX_NOT_FEASIBLE";
    case LMIC_ERROR_TX_FAILED: return "LMIC_ERROR_TX_FAILED";
    default: return "LMIC_ERROR_UNKNOWN";
    }
}

static void recordQueueError(QueueAttemptErrors &errors, lmic_tx_error_t result,
                             uint16_t payloadLength, u2_t opmode)
{
    QueueErrorGroup *available = nullptr;
    for (QueueErrorGroup &group : errors.groups)
    {
        if (group.used && group.result == result)
        {
            available = &group;
            break;
        }
        if (!group.used && available == nullptr)
            available = &group;
    }

    if (available == nullptr)
        return;

    if (!available->used)
    {
        available->used = true;
        available->result = result;
    }
    ++available->count;
    available->payloadLength = payloadLength;
    available->lastOpmode = opmode;
}

static void reportQueueErrors(const QueueAttemptErrors &errors, uint8_t attempt,
                              uint8_t maxAttempts)
{
    for (const QueueErrorGroup &group : errors.groups)
    {
        if (!group.used)
            continue;

        Serial.printf("[LORA] Uplink queue rejected | attempt=%u/%u | error=%s (%d) | payload=%u B | count=%u\n",
                      static_cast<unsigned>(attempt), static_cast<unsigned>(maxAttempts),
                      lmicTxErrorName(group.result), static_cast<int>(group.result),
                      static_cast<unsigned>(group.payloadLength),
                      static_cast<unsigned>(group.count));
        SENNSE_DEBUG_PRINTF("[LORA][DEBUG] Last queue rejection state | error=%s (%d) | opmode=0x%04X\n",
                            lmicTxErrorName(group.result), static_cast<int>(group.result),
                            static_cast<unsigned>(group.lastOpmode));
    }
}

bool loraIsInitialized()
{
    return lmicReady;
}

// Pin mapping for SX1276 (shared SPI with SD: see pins.h)
static const lmic_pinmap LORA_LOCAL_PINMAP = {
    .nss = PIN_LORA_CS,
    .rxtx = LMIC_UNUSED_PIN,
    .rst = PIN_LORA_RST,
    .dio = {PIN_LORA_DIO0, PIN_LORA_DIO1, LMIC_UNUSED_PIN},
    .rxtx_rx_active = 0,
    .rssi_cal = 0,
    .spi_freq = 1000000};

void os_getArtEui(u1_t *b) { memcpy(b, appEui_lsb, 8); }
void os_getDevEui(u1_t *b) { memcpy(b, devEui_lsb, 8); }
void os_getDevKey(u1_t *b) { memcpy(b, appKey_msb, 16); }

static bool parseHex(const char *hex, uint8_t *out, size_t len)
{
    if (!hex || strlen(hex) != len * 2)
        return false;
    auto n = [](char c) -> int
    { if(c>='0'&&c<='9')return c-'0'; if(c>='A'&&c<='F')return c-'A'+10; if(c>='a'&&c<='f')return c-'a'+10; return -1; };
    for (size_t i = 0; i < len; i++)
    {
        int hi = n(hex[2 * i]);
        int lo = n(hex[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}
static void msbToLsb(const uint8_t *msb, uint8_t *lsb, size_t len)
{
    for (size_t i = 0; i < len; i++)
        lsb[i] = msb[len - 1 - i];
}

static void cleanupFailedLoraBringup()
{
    lmicReady = false;
    loraJoined = false;
    loraTxPending = false;
    loraTxComplete = false;
    BoardPower::set(BoardPower::Domain::LORA, false);
}

// Queues one telemetry record as an unconfirmed uplink.
static bool do_send(const TelemetryRecord::Record &record, QueueAttemptErrors &queueErrors)
{
    if (!lmicReady)
        return false;
    if (LMIC.opmode & OP_TXRXPEND)
        return false;
    uint8_t payload[TelemetryRecord::BINARY_SIZE];
    size_t length = 0U;
    if (!TelemetryRecord::encodeBinary(record, payload, sizeof(payload), length))
        return false;

    const auto result = LMIC_setTxData2(deviceConfig.loraAppPort ? deviceConfig.loraAppPort : 2,
                                        payload, static_cast<u1_t>(length), 0);
    if (result != LMIC_ERROR_SUCCESS)
    {
        recordQueueError(queueErrors, result, static_cast<uint16_t>(length), LMIC.opmode);
        return false;
    }
    loraTxPending = true;
    loraTxComplete = false;
    Serial.printf("[LORA] Uplink queued | %s record | payload: %u B\n",
                  record.origin == TelemetryRecord::Origin::Buffered ? "buffered" : "live",
                  static_cast<unsigned>(length));
    return true;
}

bool loraBegin()
{
    if (!deviceConfig.loraEnabled)
        return false;
    if (strlen(deviceConfig.loraDevEUI) != 16 || strlen(deviceConfig.loraAppEUI) != 16 || strlen(deviceConfig.loraAppKey) != 32)
    {
        Serial.println("[LORA] Join: FAILED | configuration incomplete");
        return false;
    }
    if (!BoardPower::set(BoardPower::Domain::LORA, true))
    {
        Serial.println("[LORA] Radio power: FAILED");
        return false;
    }
    delay(10);
    uint8_t devEui_msb[8], appEui_msb[8];
    if (!parseHex(deviceConfig.loraDevEUI, devEui_msb, 8) || !parseHex(deviceConfig.loraAppEUI, appEui_msb, 8) || !parseHex(deviceConfig.loraAppKey, appKey_msb, 16))
    {
        Serial.println("[LORA] Join: FAILED | configuration invalid");
        cleanupFailedLoraBringup();
        return false;
    }
    msbToLsb(devEui_msb, devEui_lsb, 8);
    msbToLsb(appEui_msb, appEui_lsb, 8);
    // Initialize VSPI for LoRa (shares bus with SD, distinct CS)
    SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_LORA_CS);
    // Deassert SD CS to avoid bus contention when LMIC accesses the radio
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
    pinMode(PIN_LORA_CS, OUTPUT);
    digitalWrite(PIN_LORA_CS, HIGH);
    pinMode(PIN_LORA_DIO0, INPUT);
    pinMode(PIN_LORA_DIO1, INPUT);
    pinMode(PIN_LORA_RST, OUTPUT);
    os_init_ex(&LORA_LOCAL_PINMAP);
    LMIC_reset();
    LMIC_setAdrMode(1);
#ifdef DR_SF9
    LMIC_setDrTxpow(DR_SF9, 14);
#endif
    LMIC_setClockError(MAX_CLOCK_ERROR / 100); // 1% clock error tolerance
    lmicReady = true;
    loraJoined = false;
    loraTxPending = false;
    loraTxComplete = false;
    LMIC_startJoining();
    SENNSE_DEBUG_PRINTLN("[LoRa] Joining...");
    return true;
}

// Boost servicing during initial join windows (call right after loraBegin in setup)
void loraBoostJoinWindow(uint32_t maxMs)
{
    if (!lmicReady)
        return;
    uint32_t start = millis();
    while (!loraJoined && (millis() - start) < maxMs)
    {
        // Service LMIC rapidly to avoid missing join-accept RX windows
        os_runloop_once();
        // Very small delay to yield other tasks but keep high frequency
        delay(2);
    }
}

// Shuts LMIC down and powers the radio off.
void loraEnd()
{
    if (lmicReady)
    {
        os_radio(RADIO_RST);
        os_clearCallback(&LMIC.osjob);
        pinMode(LORA_LOCAL_PINMAP.nss, OUTPUT);
        digitalWrite(LORA_LOCAL_PINMAP.nss, HIGH);
    }
    lmicReady = false;
    loraJoined = false;
    BoardPower::set(BoardPower::Domain::LORA, false);
    pinMode(PIN_LORA_CS, INPUT);
    pinMode(PIN_LORA_RST, INPUT);
    SENNSE_DEBUG_PRINTLN("[LoRa] Deinitialized and powered off");
}

// Blocking helper: attempt join and a single unconfirmed uplink. Success means
// LMIC raised EV_TXCOMPLETE (local TX/RX procedure ended), not gateway receipt.
bool loraJoinAndSend(const TelemetryRecord::Record &record, uint8_t maxAttempts, uint32_t perAttemptMs)
{
    if (!deviceConfig.loraEnabled)
        return false;
    if (!lmicReady)
    {
        if (!loraBegin())
            return false;
    }

    for (uint8_t attempt = 1; attempt <= maxAttempts; ++attempt)
    {
        QueueAttemptErrors queueErrors{};
        SENNSE_DEBUG_PRINTF("[LoRa] Attempt %u/%u\n", attempt, maxAttempts);
        bool joining = !loraJoined;
        if (joining)
            PHASE_BEGIN(LoRaJoin);
        if (!loraJoined && !(LMIC.opmode & OP_JOINING))
        {
            LMIC_startJoining();
        }
        unsigned long start = millis();
        bool sent = false;
        while (millis() - start < perAttemptMs)
        {
            os_runloop_once();
            if (joining && loraJoined)
            {
                PHASE_END(LoRaJoin);
                joining = false;
            }
            if (!sent && loraJoined && !(LMIC.opmode & OP_TXRXPEND))
            {
                sent = do_send(record, queueErrors);
                if (sent)
                    PHASE_BEGIN(LoRaUplink);
            }
            delay(2);
        }
        reportQueueErrors(queueErrors, attempt, maxAttempts);
        if (joining)
            PHASE_END(LoRaJoin);
        if (sent)
        {
            // TXCOMPLETE includes the unconfirmed uplink's local receive-window
            // processing, which can extend beyond the join/send-attempt window.
            const uint32_t txWaitStart = millis();
            constexpr uint32_t TX_COMPLETE_TIMEOUT_MS = 12000U;
            while (!loraTxComplete && millis() - txWaitStart < TX_COMPLETE_TIMEOUT_MS)
            {
                os_runloop_once();
                delay(2);
            }
            PHASE_END(LoRaUplink);
            if (loraTxComplete)
            {
                loraTxComplete = false;
                return true;
            }
            Serial.println("[LORA] TX procedure: FAILED | sample remains pending");
            return false;
        }
        SENNSE_DEBUG_PRINTLN("[LoRa] Attempt failed");
    }
    SENNSE_DEBUG_PRINTLN("[LoRa] All attempts exhausted");
    return false;
}

void onEvent(ev_t ev)
{
    switch (ev)
    {
    case EV_JOINING:
        Serial.println("[LORA] Join started");
        break;
    case EV_JOINED:
        Serial.println("[LORA] Join: OK");
        loraJoined = true;
        break;
    case EV_JOIN_FAILED:
        Serial.println("[LORA] Join: FAILED");
        LMIC_startJoining();
        break;
    case EV_REJOIN_FAILED:
        Serial.println("[LORA] Rejoin: FAILED");
        LMIC_startJoining();
        break;
    case EV_TXCOMPLETE:
        // Local completion of the unconfirmed TX/RX procedure; not a remote ACK.
        Serial.println("[LORA] TX complete");
        if (loraTxPending)
        {
            loraTxPending = false;
            loraTxComplete = true;
        }
        if (LMIC.dataLen)
        {
            SENNSE_DEBUG_PRINTF("[LORA][DEBUG] Downlink bytes available: %u\n", LMIC.dataLen);
        }
        break;
    default:
        break;
    }
}
