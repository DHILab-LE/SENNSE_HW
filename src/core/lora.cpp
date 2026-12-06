#include "lora.h"
#include "phase_timing.h"
#include "telemetry_record.h"

#include <Arduino.h>
#include <SPI.h>
#include <lmic.h>
#include <hal/hal.h>
#include <math.h>
#include <string.h>
#include <esp_sleep.h>

#include "config.h"
#include "network.h"
#include "pins.h"
#include "board_power.h"
#include "logging.h"

// ---- Internal state ----
static bool lmicReady = false;         // LMIC initialized
static bool loraJoined = false;        // Set on EV_JOINED
static bool loraTxPending = false;
static bool loraTxComplete = false;
// Set when LMIC dropped the uplink because the frame (payload plus MAC
// answers in FOpts) exceeds the limit of the data rate (TXRX_LENERR).
static bool loraLengthError = false;
// Layout of the record being sent: version 2, or version 1 after a length error.
static TelemetryRecord::Layout loraLayout = TelemetryRecord::Layout::V2;
static bool networkTimeRequested = false;

// ---- Network time (LoRaWAN DeviceTimeReq, record v2) ----
// GPS time started on 1980-01-06; UTC is behind it by the leap seconds added
// since then: 18 since 1 January 2017 (no leap second announced since).
static constexpr int64_t GPS_TO_UNIX_OFFSET_S = 315964800;
static constexpr int64_t GPS_UTC_LEAP_SECONDS = 18;

static void onNetworkTime(void *, int flagSuccess)
{
    networkTimeRequested = false;
    lmic_time_reference_t reference;
    if (!flagSuccess || !LMIC_getNetworkTimeReference(&reference))
    {
        Serial.println("[LORA] Network time: no answer");
        return;
    }
    // tNetwork is the GPS time of the end of the uplink, tLocal the same
    // instant on the LMIC clock: add the time elapsed since then.
    const int64_t elapsedMs = osticks2ms(os_getTime() - reference.tLocal);
    const int64_t utcMs = (static_cast<int64_t>(reference.tNetwork) + GPS_TO_UNIX_OFFSET_S -
                           GPS_UTC_LEAP_SECONDS) * 1000 + elapsedMs;
    setSystemTimeFromNetwork(static_cast<time_t>(utcMs / 1000),
                             static_cast<uint32_t>((utcMs % 1000) * 1000));
}

static uint8_t devEui_lsb[8];
static uint8_t appEui_lsb[8];
static uint8_t appKey_msb[16];

// ---- Session kept across deep sleep ----
// Without it every transmission started with an OTAA join: a join request,
// a 5-6 s wait for the join-accept, and a random 16-bit DevNonce that network
// servers (LoRaWAN 1.0.3+) refuse to see twice, so with one join every
// 10 minutes repeated nonces become likely within days. The session (address,
// keys, frame counters, data rate, channels, link-check counter) is saved in
// RTC memory after each session and restored at the next deep-sleep wake-up.
// LMIC's own link check (ADRACKReq, then rejoin) keeps working across cycles.
// RTC memory is trusted only after a deep-sleep wake-up; any other boot, or
// other LoRaWAN credentials, means a new join.
struct LoraRtcSession
{
    uint32_t magic;
    uint32_t credentialsCrc;
    u4_t netid;
    devaddr_t devaddr;
    u1_t nwkKey[16];
    u1_t artKey[16];
    u4_t seqnoUp;
    u4_t seqnoDn;
    u1_t datarate;
    s1_t adrTxPow;
    s2_t adrAckReq;
    u1_t dn2Dr;
    u4_t dn2Freq;
    u1_t rxDelay;
    u1_t rx1DrOffset;
    u4_t channelFreq[MAX_CHANNELS];
    u2_t channelDrMap[MAX_CHANNELS];
    u2_t channelMap;
};
static constexpr uint32_t LORA_SESSION_MAGIC = 0x4C534531U; // "LSE1"
RTC_DATA_ATTR static LoraRtcSession loraSession;
static bool loraSessionRestored = false;

static uint32_t credentialsCrc()
{
    // FNV-1a over the three credential strings.
    uint32_t hash = 2166136261U;
    const char *fields[] = {deviceConfig.loraDevEUI, deviceConfig.loraAppEUI, deviceConfig.loraAppKey};
    for (const char *field : fields)
        for (const char *c = field; *c != '\0'; ++c)
            hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619U;
    return hash;
}

static bool loraSessionUsable()
{
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause != ESP_SLEEP_WAKEUP_TIMER && cause != ESP_SLEEP_WAKEUP_EXT0)
        return false;
    return loraSession.magic == LORA_SESSION_MAGIC && loraSession.credentialsCrc == credentialsCrc();
}

static void forgetLoraSession()
{
    loraSession.magic = 0U;
}

static void saveLoraSession()
{
    LoraRtcSession session{};
    session.magic = LORA_SESSION_MAGIC;
    session.credentialsCrc = credentialsCrc();
    LMIC_getSessionKeys(&session.netid, &session.devaddr, session.nwkKey, session.artKey);
    session.seqnoUp = LMIC.seqnoUp;
    session.seqnoDn = LMIC.seqnoDn;
    session.datarate = LMIC.datarate;
    session.adrTxPow = LMIC.adrTxPow;
    session.adrAckReq = LMIC.adrAckReq;
    session.dn2Dr = LMIC.dn2Dr;
    session.dn2Freq = LMIC.dn2Freq;
    session.rxDelay = LMIC.rxDelay;
    session.rx1DrOffset = LMIC.rx1DrOffset;
    memcpy(session.channelFreq, LMIC.channelFreq, sizeof(session.channelFreq));
    memcpy(session.channelDrMap, LMIC.channelDrMap, sizeof(session.channelDrMap));
    session.channelMap = LMIC.channelMap;
    loraSession = session;
}

// The node transmits with LoRa modulation only. In EU868 a network server
// may add an FSK channel (DR7, 868.8 MHz) with NewChannelReq and then move
// the node to DR7 with ADR; LMIC does not end the TX/RX procedure reliably
// with FSK receive windows, so the uplink reaches the gateway but
// EV_TXCOMPLETE never arrives. Removing DR7 from every channel also makes
// LMIC refuse a later LinkADRReq to DR7 (data rate not feasible).
static void restrictToLoRaModulation()
{
#if defined(CFG_eu868)
    const u2_t fskBit = static_cast<u2_t>(1U << DR_FSK);
    for (u1_t channel = 0; channel < MAX_CHANNELS; ++channel)
    {
        if ((LMIC.channelDrMap[channel] & fskBit) == 0U)
            continue;
        LMIC.channelDrMap[channel] &= static_cast<u2_t>(~fskBit);
        if (LMIC.channelDrMap[channel] == 0U)
            LMIC.channelMap &= static_cast<u2_t>(~(1U << channel));
    }
    if (LMIC.datarate == DR_FSK)
    {
        Serial.println("[LORA] FSK data rate refused: back to SF7");
        LMIC_setDrTxpow(DR_SF7, KEEP_TXPOW);
    }
#endif
}

// LMIC accepts a new uplink only when nothing of its own is pending: a
// joining procedure, a TX/RX cycle, queued data, or an empty uplink that
// carries MAC answers (OP_POLL). Same test as LMIC's isTxPathBusy().
static bool txPathBusy()
{
    return (LMIC.opmode & (OP_POLL | OP_TXDATA | OP_JOINING | OP_TXRXPEND)) != 0U;
}

// After LMIC_reset(): replaces the join with the saved session.
static void restoreLoraSession()
{
    const LoraRtcSession &session = loraSession;
    LMIC_setSession(session.netid, session.devaddr,
                    const_cast<xref2u1_t>(session.nwkKey), const_cast<xref2u1_t>(session.artKey));
    // LMIC_setSession() installs the default channels: put back the ones
    // received with the join-accept and the MAC state.
    memcpy(LMIC.channelFreq, session.channelFreq, sizeof(LMIC.channelFreq));
    memcpy(LMIC.channelDrMap, session.channelDrMap, sizeof(LMIC.channelDrMap));
    LMIC.channelMap = session.channelMap;
    LMIC.seqnoUp = session.seqnoUp;
    LMIC.seqnoDn = session.seqnoDn;
    LMIC.dn2Dr = session.dn2Dr;
    LMIC.dn2Freq = session.dn2Freq;
    LMIC.rxDelay = session.rxDelay;
    LMIC.rx1DrOffset = session.rx1DrOffset;
    LMIC_setDrTxpow(session.datarate, session.adrTxPow);
    LMIC.adrAckReq = session.adrAckReq;
    restrictToLoRaModulation();
}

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
    if (txPathBusy())
        return false;
    restrictToLoRaModulation();

    // Nodes without NTP ask the network for the time with this uplink.
    if (!networkTimeRequested && networkTimeWanted())
    {
        networkTimeRequested = true;
        LMIC_requestNetworkTime(onNetworkTime, nullptr);
    }

    uint8_t payload[TelemetryRecord::BINARY_SIZE];
    size_t length = 0U;
    if (!TelemetryRecord::encodeBinary(record, payload, sizeof(payload), length, loraLayout))
        return false;

    const u1_t port = deviceConfig.loraAppPort ? deviceConfig.loraAppPort : 2;
    auto result = LMIC_setTxData2(port, payload, static_cast<u1_t>(length), 0);
    if (result == LMIC_ERROR_TX_NOT_FEASIBLE && loraLayout == TelemetryRecord::Layout::V2)
    {
        // No data rate carries 45 bytes: fall back to the version 1 layout.
        loraLayout = TelemetryRecord::Layout::V1;
        if (TelemetryRecord::encodeBinary(record, payload, sizeof(payload), length, loraLayout))
        {
            Serial.println("[LORA] Record v2 does not fit; sent in the v1 layout (36 B)");
            result = LMIC_setTxData2(port, payload, static_cast<u1_t>(length), 0);
        }
    }
    if (result != LMIC_ERROR_SUCCESS)
    {
        recordQueueError(queueErrors, result, static_cast<uint16_t>(length), LMIC.opmode);
        return false;
    }
    loraTxPending = true;
    loraTxComplete = false;
    loraLengthError = false;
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
    loraTxPending = false;
    loraTxComplete = false;
    loraSessionRestored = loraSessionUsable();
    if (loraSessionRestored)
    {
        restoreLoraSession();
        loraJoined = true;
        Serial.printf("[LORA] Session restored | DevAddr %08lX | uplink counter %lu\n",
                      static_cast<unsigned long>(LMIC.devaddr),
                      static_cast<unsigned long>(LMIC.seqnoUp));
        return true;
    }
    forgetLoraSession();
    loraJoined = false;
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
        // Keep the session (and its frame counters) for the next wake-up,
        // unless LMIC decided to rejoin (link dead).
        if (loraJoined && (LMIC.opmode & (OP_JOINING | OP_UNJOIN | OP_REJOIN)) == 0U &&
            LMIC.devaddr != 0U)
            saveLoraSession();
        else
            forgetLoraSession();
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

    // After a fresh join the network sends MAC commands (NewChannelReq,
    // LinkADRReq). LMIC answers each one with its own uplink, waiting for the
    // 1% duty cycle (about 7 s each), and accepts no data meanwhile. That time
    // is granted on top of the attempt windows, up to this limit per record.
    constexpr uint32_t MAC_ANSWER_GRACE_MS = 40000U;
    uint32_t graceLeftMs = MAC_ANSWER_GRACE_MS;
    loraLayout = TelemetryRecord::Layout::V2;
    loraLengthError = false;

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
        const uint32_t start = millis();
        uint32_t lastMs = start;
        uint32_t windowMs = perAttemptMs;
        bool sent = false;
        while (millis() - start < windowMs)
        {
            os_runloop_once();
            const uint32_t nowMs = millis();
            const uint32_t stepMs = nowMs - lastMs;
            lastMs = nowMs;
            if (joining && loraJoined)
            {
                PHASE_END(LoRaJoin);
                joining = false;
            }
            if (!sent && loraJoined)
            {
                if (txPathBusy())
                {
                    // LMIC is sending its own MAC answers: wait for them
                    // without using up this record's attempt window.
                    const uint32_t extraMs = stepMs < graceLeftMs ? stepMs : graceLeftMs;
                    windowMs += extraMs;
                    graceLeftMs -= extraMs;
                }
                else
                {
                    sent = do_send(record, queueErrors);
                    if (sent)
                        PHASE_BEGIN(LoRaUplink);
                }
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
            // Right after a MAC answer the duty cycle can hold the uplink ~7 s.
            const uint32_t txWaitStart = millis();
            constexpr uint32_t TX_COMPLETE_TIMEOUT_MS = 15000U;
            while (!loraTxComplete && !loraLengthError && millis() - txWaitStart < TX_COMPLETE_TIMEOUT_MS)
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
            if (loraLengthError && loraLayout == TelemetryRecord::Layout::V2)
            {
                // At DR0-DR2 the MAC answers in FOpts left no room for 45 bytes.
                // LMIC keeps the answers for the next uplink; the record goes
                // in the v1 layout, which leaves room for them.
                loraLengthError = false;
                loraLayout = TelemetryRecord::Layout::V1;
                Serial.printf("[LORA] Record v2 too long at DR%u with MAC answers; retrying in the v1 layout (36 B)\n",
                              static_cast<unsigned>(LMIC.datarate));
                continue;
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
        restrictToLoRaModulation();
        saveLoraSession();
        break;
    case EV_JOIN_FAILED:
        Serial.println("[LORA] Join: FAILED");
        LMIC_startJoining();
        break;
    case EV_REJOIN_FAILED:
        Serial.println("[LORA] Rejoin: FAILED");
        LMIC_startJoining();
        break;
    case EV_LINK_DEAD:
        Serial.println("[LORA] No answer from the network for many uplinks (link dead)");
        break;
    case EV_TXCOMPLETE:
        if (LMIC.txrxFlags & TXRX_LENERR)
        {
            // Frame too long for the data rate: nothing was transmitted.
            Serial.printf("[LORA] Uplink dropped by LMIC: frame too long at DR%u\n",
                          static_cast<unsigned>(LMIC.datarate));
            if (loraTxPending)
            {
                loraTxPending = false;
                loraLengthError = true;
            }
            break;
        }
        // Local completion of the unconfirmed TX/RX procedure; not a remote ACK.
        Serial.printf("[LORA] TX complete | DR%u | %lu Hz | uplink counter %lu%s\n",
                      static_cast<unsigned>(LMIC.datarate),
                      static_cast<unsigned long>(LMIC.freq),
                      static_cast<unsigned long>(LMIC.seqnoUp),
                      loraTxPending ? "" : " | network MAC answer");
        // Downlink MAC commands (NewChannelReq, LinkADRReq) were applied in
        // this cycle: drop FSK again before the next uplink.
        restrictToLoRaModulation();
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
