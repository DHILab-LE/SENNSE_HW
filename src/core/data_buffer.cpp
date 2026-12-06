
#include "data_buffer.h"

#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Arduino_MQTT_Client.h>
#include <ThingsBoard.h>
#include <string.h>
#include "config.h"
#include "logging.h"
#include "preferences_utils.h"
#include "data_buffer_record.h"
#include "telemetry_record.h"
#include "thingsboard_client.h"
#include "sd_log.h"

// Maximum number of readings stored separately in Preferences.
static constexpr uint32_t MAX_BUFFERED_READINGS = 5;

// Preferences namespace for buffered data
static constexpr const char* DATA_BUFFER_NAMESPACE = "data_buffer";
static constexpr const char* DATA_BUFFER_SCHEMA_KEY = "schema";

// The backlog is a circular queue of MAX_BUFFERED_READINGS slots:
// "head" is the slot of the oldest record and "count" the number of records.
// Adding or removing records rewrites one slot and one index, never the whole
// queue (NVS wear). A backlog written before "head" existed has head = 0,
// which is the same linear layout.
// A slot holds a binary record in "bN" (schema 5) or, if written by older
// firmware, a JSON record in "dN". Writing a slot removes its JSON key.
static constexpr const char* BUFFER_HEAD_KEY = "head";
static constexpr const char* BUFFER_COUNT_KEY = "count";

static void slotKey(uint32_t slot, char (&key)[8])
{
    snprintf(key, sizeof(key), "b%u", static_cast<unsigned>(slot % MAX_BUFFERED_READINGS));
}

static void jsonSlotKey(uint32_t slot, char (&key)[8])
{
    snprintf(key, sizeof(key), "d%u", static_cast<unsigned>(slot % MAX_BUFFERED_READINGS));
}

static uint32_t readHead(Preferences &prefs)
{
    return prefs.getUInt(BUFFER_HEAD_KEY, 0U) % MAX_BUFFERED_READINGS;
}

static uint32_t readCount(Preferences &prefs)
{
    const uint32_t count = prefs.getUInt(BUFFER_COUNT_KEY, 0U);
    return count <= MAX_BUFFERED_READINGS ? count : MAX_BUFFERED_READINGS;
}



RTC_DATA_ATTR uint32_t cycleTick = 0;

static constexpr const char* RECORD_SEQUENCE_NAMESPACE = "record_seq";
static constexpr const char* RECORD_SEQUENCE_KEY = "next";
static constexpr const char* RECORD_SEQUENCE_EPOCH_KEY = "epoch";
static uint32_t sequenceEpoch = 0U; // cached after the first read in this boot

// A random epoch identifies one life of the counter: a factory reset erases
// the namespace, so the counter restarts at 1 with a new epoch. Firmware
// before record v2 had no epoch; one is created at the first acquisition.
static uint32_t ensureSequenceEpoch(Preferences &prefs)
{
    uint32_t epoch = prefs.getUInt(RECORD_SEQUENCE_EPOCH_KEY, 0U);
    if (epoch == 0U)
    {
        do
            epoch = esp_random();
        while (epoch == 0U);
        if (prefs.putUInt(RECORD_SEQUENCE_EPOCH_KEY, epoch) != sizeof(uint32_t))
            return 0U;
        Serial.printf("[RECORD] New sequence epoch %08lX\n", static_cast<unsigned long>(epoch));
    }
    sequenceEpoch = epoch;
    return epoch;
}

uint32_t recordSequenceEpoch()
{
    if (sequenceEpoch != 0U)
        return sequenceEpoch;
    Preferences prefs;
    if (!prefs.begin(RECORD_SEQUENCE_NAMESPACE, false))
        return 0U;
    const uint32_t epoch = ensureSequenceEpoch(prefs);
    prefs.end();
    return epoch;
}

uint32_t nextRecordSequence()
{
    Preferences prefs;
    if (!prefs.begin(RECORD_SEQUENCE_NAMESPACE, false))
        return 0U;
    ensureSequenceEpoch(prefs);
    uint32_t sequence = prefs.getUInt(RECORD_SEQUENCE_KEY, 1U);
    if (sequence == 0U)
        sequence = 1U; // 0 is reserved for "unknown".
    const bool stored = prefs.putUInt(RECORD_SEQUENCE_KEY, sequence + 1U) == sizeof(uint32_t);
    prefs.end();
    return stored ? sequence : 0U;
}

static bool removeBinaryRecords(Preferences &prefs)
{
    bool cleared = true;
    for (uint32_t i = 0U; i < MAX_BUFFERED_READINGS; ++i)
    {
        char key[8];
        slotKey(i, key);
        if (prefs.isKey(key) && !prefs.remove(key))
            cleared = false;
    }
    return cleared;
}

static bool clearBufferRecords(Preferences &prefs)
{
    bool cleared = removeBinaryRecords(prefs);
    for (uint32_t i = 0U; i < MAX_BUFFERED_READINGS; ++i)
    {
        char key[8];
        jsonSlotKey(i, key);
        if (prefs.isKey(key) && !prefs.remove(key))
            cleared = false;
    }
    if (prefs.isKey("count") && !prefs.remove("count"))
        cleared = false;
    if (prefs.isKey(BUFFER_HEAD_KEY) && !prefs.remove(BUFFER_HEAD_KEY))
        cleared = false;
    return cleared;
}

static bool ensureBufferSchema()
{
    // Checked once per boot: the schema cannot change while the firmware runs.
    static bool checked = false;
    if (checked)
        return true;

    Preferences prefs;
    if (!prefs.begin(DATA_BUFFER_NAMESPACE, false))
    {
        SENNSE_DEBUG_PRINTLN("[BUFFER][ERROR] Cannot open NVS namespace for schema check");
        return false;
    }

    const bool hasVersion = prefs.isKey(DATA_BUFFER_SCHEMA_KEY);
    const uint8_t storedVersion = prefs.getUChar(DATA_BUFFER_SCHEMA_KEY, 0U);
    const uint32_t count = prefs.getUInt("count", 0U);
    bool hasRecordKeys = false;
    for (uint32_t i = 0U; i < MAX_BUFFERED_READINGS; ++i)
    {
        char key[8];
        jsonSlotKey(i, key);
        hasRecordKeys = hasRecordKeys || prefs.isKey(key);
        slotKey(i, key);
        hasRecordKeys = hasRecordKeys || prefs.isKey(key);
    }

    const DataBufferRecord::SchemaAction action = DataBufferRecord::schemaAction(
        hasVersion, storedVersion, count, hasRecordKeys);
    if (action == DataBufferRecord::SchemaAction::PRESERVE &&
        storedVersion == DataBufferRecord::SCHEMA_VERSION)
    {
        prefs.end();
        checked = true;
        return true;
    }
    if (action == DataBufferRecord::SchemaAction::PRESERVE)
    {
        // Older readable schema: keep the backlog, records are converted when
        // read. Under a JSON schema (2-4), binary records present now were
        // left by a newer firmware before an older one ran (which writes JSON
        // only): they are stale. Schema 5 binary records are read as they are.
        if (storedVersion < DataBufferRecord::BINARY_SCHEMA_VERSION_V5 && !removeBinaryRecords(prefs))
        {
            prefs.end();
            SENNSE_DEBUG_PRINTLN("[BUFFER][ERROR] Could not remove stale binary records");
            return false;
        }
        Serial.printf("[BUFFER] Backlog kept (schema %u -> %u)\n",
                      static_cast<unsigned>(storedVersion),
                      static_cast<unsigned>(DataBufferRecord::SCHEMA_VERSION));
    }

    if (action == DataBufferRecord::SchemaAction::INVALIDATE_BACKLOG)
    {
        if (!clearBufferRecords(prefs))
        {
            prefs.end();
            SENNSE_DEBUG_PRINTLN("[BUFFER][ERROR] Could not invalidate incompatible NVS backlog");
            return false;
        }
        Serial.printf("[BUFFER] Incompatible backlog invalidated (schema %s%u -> %u)\n",
                      hasVersion ? "" : "absent/", static_cast<unsigned>(storedVersion),
                      static_cast<unsigned>(DataBufferRecord::SCHEMA_VERSION));
    }

    const size_t stored = prefs.putUChar(DATA_BUFFER_SCHEMA_KEY,
                                         DataBufferRecord::SCHEMA_VERSION);
    prefs.end();
    if (stored != sizeof(uint8_t))
    {
        SENNSE_DEBUG_PRINTLN("[BUFFER][ERROR] Failed to persist NVS buffer schema version");
        return false;
    }

    SENNSE_DEBUG_PRINTF("[BUFFER] NVS schema initialized to V%u\n",
                        static_cast<unsigned>(DataBufferRecord::SCHEMA_VERSION));
    checked = true;
    return true;
}

/**
 * @brief Get buffered reading count from Preferences
 * @return Number of buffered readings
 */
uint32_t getBufferCount() {
    if (!ensureBufferSchema())
        return 0U;

    Preferences prefs;
    if (!beginPreferencesReadOnlyIfPresent(prefs, DATA_BUFFER_NAMESPACE))
        return 0;
    const uint32_t count = readCount(prefs);
    prefs.end();
    return count;
}

/**
 * @brief Save a complete V2 reading to the Preferences buffer
 * @param data Sensor data to buffer
 * @return true if successfully buffered, false if buffer full or error
 */
static bool bufferReading(const Data& data) {
    if (!ensureBufferSchema())
        return false;

    uint8_t record[DataBufferRecord::BINARY_RECORD_SIZE];
    DataBufferRecord::serializeBinary(data, record);

    // The oldest record leaves the queue when it is full; it remains on the
    // microSD card only.
    if (getBufferCount() >= MAX_BUFFERED_READINGS) {
        Data discarded{};
        int64_t discardedTimestamp = 0;
        if (getBufferedReading(0, discarded, discardedTimestamp))
            SdLog::noteDiscarded(discarded);
    }

    Preferences prefs;
    if (!prefs.begin(DATA_BUFFER_NAMESPACE, false))
        return false;
    const uint32_t head = readHead(prefs);
    const uint32_t count = readCount(prefs);
    const bool overflow = count >= MAX_BUFFERED_READINGS;

    // Full queue: the new record takes the oldest slot and head moves on.
    const uint32_t slot = overflow ? head : head + count;
    char key[8];
    slotKey(slot, key);
    const bool stored = prefs.putBytes(key, record, sizeof(record)) == sizeof(record);
    if (stored) {
        char jsonKey[8];
        jsonSlotKey(slot, jsonKey);
        if (prefs.isKey(jsonKey))
            prefs.remove(jsonKey);
        if (overflow)
            prefs.putUInt(BUFFER_HEAD_KEY, (head + 1U) % MAX_BUFFERED_READINGS);
        else
            prefs.putUInt(BUFFER_COUNT_KEY, count + 1U);
    }
    prefs.end();

    if (stored && overflow)
        Serial.println("[BUFFER] OVERFLOW: oldest sample discarded");
    if (stored)
        SENNSE_DEBUG_PRINTF("[BUFFER] Sample added | pending: %u/%u\n",
                            overflow ? MAX_BUFFERED_READINGS : count + 1U, MAX_BUFFERED_READINGS);
    return stored;
}


bool bufferCurrentReading(const Data& data) {
    if (!data.timestampValid) {
        SENNSE_DEBUG_PRINTLN("[BUFFER] Buffering without an absolute timestamp; timestampValid remains false");
    }
    return bufferReading(data);
}

/**
 * @brief Get a buffered reading by index
 * @param index Index of the reading (0 = oldest)
 * @param data Output: sensor data
 * @param timestamp Output: timestamp in milliseconds
 * @return true if reading found, false otherwise
 */
bool getBufferedReading(uint32_t index, Data& data, int64_t& timestamp) {
    uint32_t count = getBufferCount();
    if (index >= count) {
        return false;
    }
    
    Preferences prefs;
    if (!beginPreferencesReadOnlyIfPresent(prefs, DATA_BUFFER_NAMESPACE))
        return false;

    const uint32_t slot = readHead(prefs) + index;
    char key[8];
    slotKey(slot, key);
    Data decoded{};
    const char *reason = nullptr;
    bool ok = false;
    if (prefs.isKey(key))
    {
        uint8_t record[DataBufferRecord::BINARY_RECORD_SIZE];
        const size_t length = prefs.getBytes(key, record, sizeof(record));
        prefs.end();
        ok = DataBufferRecord::deserializeBinary(record, length, decoded, &reason);
    }
    else
    {
        // Record written by older firmware.
        jsonSlotKey(slot, key);
        String jsonStr = prefs.getString(key, "");
        prefs.end();
        ok = jsonStr.length() > 0 &&
             DataBufferRecord::deserialize(jsonStr.c_str(), jsonStr.length(), decoded, &reason);
    }
    if (!ok)
    {
        Serial.printf("[BUFFER][ERROR] Record %u rejected: %s\n",
                      static_cast<unsigned>(index), reason != nullptr ? reason : "EMPTY");
        return false;
    }

    if (decoded.timestampMs > static_cast<uint64_t>(INT64_MAX) && decoded.timestampValid)
    {
        SENNSE_DEBUG_PRINTLN("[BUFFER][ERROR] Timestamp exceeds legacy signed API range");
        return false;
    }
    timestamp = decoded.timestampMs <= static_cast<uint64_t>(INT64_MAX)
                    ? static_cast<int64_t>(decoded.timestampMs)
                    : 0;
    data = decoded;
    return true;
}

/**
 * @brief Remove the first N readings from buffer (after successful send)
 *
 * Only the queue indexes change; the slots are overwritten by later records.
 * @param removeCount Number of readings to remove from the beginning
 */
void removeBufferedReadings(uint32_t removeCount) {
    const uint32_t totalCount = getBufferCount();
    if (removeCount == 0 || totalCount == 0)
        return;

    Preferences prefs;
    if (!prefs.begin(DATA_BUFFER_NAMESPACE, false))
        return;
    const uint32_t removed = removeCount < totalCount ? removeCount : totalCount;
    const uint32_t remaining = totalCount - removed;
    prefs.putUInt(BUFFER_HEAD_KEY, remaining == 0U ? 0U : (readHead(prefs) + removed) % MAX_BUFFERED_READINGS);
    prefs.putUInt(BUFFER_COUNT_KEY, remaining);
    prefs.end();

    SENNSE_DEBUG_PRINTF("[BUFFER] %u sample(s) dequeued | pending: %u/%u\n", removed, remaining, MAX_BUFFERED_READINGS);
}

/**
 * @brief Send telemetry with a specific timestamp to ThingsBoard
 * Uses the format: {"ts": timestamp, "values": {key-value pairs}}
 * @param data Sensor data to send
 * @param timestamp Unix timestamp in milliseconds
 * @param connectionType String representing current connection type
 * @return true if successfully sent, false otherwise
 */
bool sendTelemetryRecord(const Data& data, TelemetryRecord::Origin origin,
                         const char* transport) {
    if (!tb || !tb->connected()) {
        SENNSE_DEBUG_PRINTLN("[TB] ThingsBoard not connected; telemetry not sent");
        return false;
    }

    const TelemetryRecord::Record record = TelemetryRecord::fromData(data, origin);
    static char jsonBuffer[TelemetryRecord::JSON_TEXT_CAPACITY];
    size_t jsonLength = 0U;
    // MQTT fixed header (up to 5 bytes) + topic length field and topic.
    constexpr size_t TELEMETRY_TOPIC_LENGTH = sizeof("v1/devices/me/telemetry") - 1U;
    constexpr size_t MQTT_OVERHEAD = 5U + 2U + TELEMETRY_TOPIC_LENGTH;
    const size_t sendBufferSize = mqttClient.get_send_buffer_size();

    // Per-channel values are optional: without room in the MQTT buffer the
    // record is sent without them.
    bool serialized = false;
    if (deviceConfig.sendChannelValues)
    {
        serialized = TelemetryRecord::serializeJson(record, transport, true, jsonBuffer,
                                                    sizeof(jsonBuffer), jsonLength) &&
                     jsonLength + MQTT_OVERHEAD <= sendBufferSize;
        if (!serialized)
            Serial.println("[TB] Per-channel values left out: record larger than the MQTT buffer");
    }
    if (!serialized &&
        !TelemetryRecord::serializeJson(record, transport, false, jsonBuffer, sizeof(jsonBuffer), jsonLength))
    {
        SENNSE_DEBUG_PRINTLN("[TB] ERROR: telemetry record serialization failed");
        return false;
    }

    if (jsonLength + MQTT_OVERHEAD > sendBufferSize)
    {
        SENNSE_DEBUG_PRINTF("[TB] ERROR: telemetry needs %u bytes; MQTT buffer is %u bytes\n",
                            static_cast<unsigned>(jsonLength + MQTT_OVERHEAD),
                            static_cast<unsigned>(sendBufferSize));
        return false;
    }

    if (!tb->sendTelemetryString(jsonBuffer))
        return false;
    SdLog::noteSent(data, transport);
    SENNSE_DEBUG_PRINTF("[TB] Telemetry record sent (%u bytes, %s)\n",
                        static_cast<unsigned>(jsonLength),
                        origin == TelemetryRecord::Origin::Buffered ? "buffered" : "live");
    if (origin == TelemetryRecord::Origin::Buffered)
        tb->loop();
    return true;
}

/**
 * @brief Send all buffered readings to ThingsBoard
 * Sends readings one by one with their original timestamps
 * @return Number of readings successfully sent
 */
uint32_t sendBufferedReadings(const char* connectionType) {
    uint32_t count = getBufferCount();
    if (count == 0) {
        SENNSE_DEBUG_PRINTLN("[BUFFER] No buffered readings to send");
        return 0;
    }
    
    if (!tb || !tb->connected()) {
        SENNSE_DEBUG_PRINTLN("[BUFFER] ThingsBoard not connected, cannot send buffered readings");
        return 0;
    }
    
    SENNSE_DEBUG_PRINTF("[BUFFER] Sending %u buffered readings with historical timestamps...\n", count);
    
    uint32_t successCount = 0;
    uint32_t failCount = 0;
    
    for (uint32_t i = 0; i < count; i++) {
        // Service the MQTT client before each publish to keep the session alive.
        tb->loop();
        
        // Re-check connection before each send
        if (!tb->connected()) {
            SENNSE_DEBUG_PRINTLN("[BUFFER] ThingsBoard connection lost during buffer send");
            failCount += (count - i);  // Count remaining as failed
            break;
        }
        
        Data data{};
        int64_t timestamp;
        
        if (!getBufferedReading(i, data, timestamp)) {
            SENNSE_DEBUG_PRINTF("[BUFFER][WARNING] ï¸ Failed to read buffered data at index %u\n", i);
            failCount += (count - i);
            break;
        }
        
        if (sendTelemetryRecord(data, TelemetryRecord::Origin::Buffered, connectionType)) {
            successCount++;
            SENNSE_DEBUG_PRINTF("[BUFFER] Sent buffered reading %u/%u\n", i + 1, count);
            
            // Each publish is written to the TCP socket synchronously: no pause is
            // needed between records (0.0.13 and earlier waited 300 ms per record).
            tb->loop();
        } else {
            SENNSE_DEBUG_PRINTF("[BUFFER] Failed to send buffered reading %u/%u\n", i + 1, count);
            failCount += (count - i);
            break; // Preserve FIFO: later samples must not pass a failed older sample.
        }
    }
    
    // Remove successfully sent readings from buffer
    if (successCount > 0)
        removeBufferedReadings(successCount);
    
    SENNSE_DEBUG_PRINTF("[BUFFER] Buffer send complete: %u sent, %u failed, %u remaining\n",
                  successCount, failCount, getBufferCount());
    
    Serial.printf("[BUFFER] Pending samples: %u/%u\n", getBufferCount(), MAX_BUFFERED_READINGS);
    return successCount;
}

/**
 * @brief Print buffer status for debugging
 */
void printBufferStatus() {
    uint32_t count = getBufferCount();
    Serial.printf("[BUFFER] Pending samples: %u/%u\n", count, MAX_BUFFERED_READINGS);
}

