#ifndef DATA_BUFFER_RECORD_H
#define DATA_BUFFER_RECORD_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <ArduinoJson.h>

#include "Data.h"

namespace DataBufferRecord
{
/**
 * Queue schema written by this firmware (NVS key "schema").
 * Schemas 2-4 are JSON text records in keys "d0".."d4":
 *   schema 3 adds the brightness and microSD-statistics validity flags,
 *   schema 4 adds the record sequence number.
 * Schema 5 (28/11/2026) stores binary records (BINARY_RECORD_SIZE bytes, CRC32)
 * in keys "b0".."b4": about 160 bytes instead of about 1 KB of JSON, so a
 * sample costs a few NVS entries instead of dozens. JSON records of a queue
 * written by older firmware are still read, and replaced slot by slot.
 * Older JSON records are converted when read: schema 2 brightness is
 * recomputed from the per-channel values and its microSD statistics are
 * marked invalid; schemas 2 and 3 have sequence 0 (unknown).
 * Schema 6 (record v2, 06/12/2026) appends to the schema 5 binary record the
 * BSEC2 CO2-equivalent accuracy and stabilization of each channel, the time
 * source and the configuration hash. Schema 5 records are still read: time
 * source NTP when their timestamp is valid, otherwise none; accuracy 0,
 * not stabilized; configuration hash 0 (unknown).
 */
constexpr uint8_t SCHEMA_VERSION = 6U;
constexpr uint8_t BINARY_SCHEMA_VERSION = 6U;
constexpr uint8_t BINARY_SCHEMA_VERSION_V5 = 5U;
constexpr uint8_t JSON_SCHEMA_VERSION = 4U; // newest JSON record schema (legacy)
constexpr uint8_t OLDEST_READABLE_SCHEMA = 2U;
constexpr size_t JSON_DOCUMENT_CAPACITY = JSON_OBJECT_SIZE(11) + JSON_OBJECT_SIZE(7) +
                                         3U * JSON_OBJECT_SIZE(12) + JSON_OBJECT_SIZE(7) +
                                         JSON_OBJECT_SIZE(4) + 768U;
constexpr size_t JSON_TEXT_CAPACITY = 1728U;

inline bool isReadableSchema(uint8_t version)
{
    return version >= OLDEST_READABLE_SCHEMA && version <= SCHEMA_VERSION;
}

inline bool isReadableJsonSchema(uint8_t version)
{
    return version >= OLDEST_READABLE_SCHEMA && version <= JSON_SCHEMA_VERSION;
}

enum class SchemaAction : uint8_t
{
    PRESERVE,
    INITIALIZE_EMPTY,
    INVALIDATE_BACKLOG
};

inline SchemaAction schemaAction(bool hasVersion, uint8_t version,
                                 uint32_t count, bool hasRecordKeys)
{
    if (hasVersion && isReadableSchema(version))
        return SchemaAction::PRESERVE;
    if (!hasVersion && count == 0U && !hasRecordKeys)
        return SchemaAction::INITIALIZE_EMPTY;
    return SchemaAction::INVALIDATE_BACKLOG;
}

inline bool writeFloat(JsonObject object, const char *name, char *text,
                       size_t textCapacity, float value)
{
    if (!isfinite(value))
    {
        object[name] = isnan(value) ? "NaN" : (value < 0.0f ? "-Infinity" : "Infinity");
        return true;
    }
    const int length = snprintf(text, textCapacity, "%.9g", static_cast<double>(value));
    if (length <= 0 || static_cast<size_t>(length) >= textCapacity)
        return false;
    object[name] = serialized(text);
    return true;
}

inline bool writeDouble(JsonObject object, const char *name, char *text,
                        size_t textCapacity, double value)
{
    if (!isfinite(value))
    {
        object[name] = isnan(value) ? "NaN" : (value < 0.0 ? "-Infinity" : "Infinity");
        return true;
    }
    const int length = snprintf(text, textCapacity, "%.17g", value);
    if (length <= 0 || static_cast<size_t>(length) >= textCapacity)
        return false;
    object[name] = serialized(text);
    return true;
}

inline bool writeChannel(JsonObject object, const SensorChannelData &channel,
                         char numberText[6][24])
{
    object["configured"] = channel.configured;
    object["present"] = channel.present;
    object["bmeAvailable"] = channel.bmeAvailable;
    object["bmeValid"] = channel.bmeValid;
    object["lightAvailable"] = channel.lightAvailable;
    object["lightValid"] = channel.lightValid;
    return writeFloat(object, "temperature", numberText[0], sizeof(numberText[0]), channel.temperature) &&
           writeFloat(object, "humidity", numberText[1], sizeof(numberText[1]), channel.humidity) &&
           writeFloat(object, "pressure", numberText[2], sizeof(numberText[2]), channel.pressure) &&
           writeFloat(object, "co2Equivalent", numberText[3], sizeof(numberText[3]), channel.co2Equivalent) &&
           writeFloat(object, "dewPoint", numberText[4], sizeof(numberText[4]), channel.dewPoint) &&
           writeFloat(object, "brightness", numberText[5], sizeof(numberText[5]), channel.brightness);
}

inline bool readSpecialFloat(JsonVariantConst value, float &destination);

inline bool readChannel(JsonObjectConst object, SensorChannelData &channel)
{
    if (object.isNull())
        return false;

#define READ_CHANNEL_FIELD(name)                 \
    do                                            \
    {                                             \
        JsonVariantConst value = object[#name];   \
        if (value.isNull() || !value.is<bool>())  \
            return false;                         \
        channel.name = value.as<bool>();          \
    } while (false)
    READ_CHANNEL_FIELD(configured);
    READ_CHANNEL_FIELD(present);
    READ_CHANNEL_FIELD(bmeAvailable);
    READ_CHANNEL_FIELD(bmeValid);
    READ_CHANNEL_FIELD(lightAvailable);
    READ_CHANNEL_FIELD(lightValid);
#undef READ_CHANNEL_FIELD

#define READ_CHANNEL_MEASURE(name)                    \
    do                                                 \
    {                                                  \
        JsonVariantConst value = object[#name];        \
        if (value.isNull() || !readSpecialFloat(value, channel.name)) \
            return false;                              \
    } while (false)
    READ_CHANNEL_MEASURE(temperature);
    READ_CHANNEL_MEASURE(humidity);
    READ_CHANNEL_MEASURE(pressure);
    READ_CHANNEL_MEASURE(co2Equivalent);
    READ_CHANNEL_MEASURE(dewPoint);
    READ_CHANNEL_MEASURE(brightness);
#undef READ_CHANNEL_MEASURE
    return true;
}

/** @brief Legacy JSON record (schema 4); the firmware no longer writes it, kept for tests. */
inline bool serializeJsonV4(const Data &data, char *output, size_t outputCapacity,
                            size_t &written)
{
    written = 0U;
    if (output == nullptr || outputCapacity == 0U)
        return false;

    char legacyNumbers[6][24] = {};
    char channelNumbers[3][6][24] = {};
    char batteryNumbers[3][24] = {};
    char sdNumbers[3][32] = {};
    StaticJsonDocument<JSON_DOCUMENT_CAPACITY> document;
    document["schema"] = JSON_SCHEMA_VERSION;
    document["sequence"] = data.sequence;
    document["timestampMs"] = data.timestampMs;
    document["timestampValid"] = data.timestampValid;
    document["environmentalValid"] = data.environmentalValid;

    JsonObject legacy = document.createNestedObject("legacy");
    if (!writeFloat(legacy, "temperature", legacyNumbers[0], sizeof(legacyNumbers[0]), data.temperature) ||
        !writeFloat(legacy, "humidity", legacyNumbers[1], sizeof(legacyNumbers[1]), data.humidity) ||
        !writeFloat(legacy, "pressure", legacyNumbers[2], sizeof(legacyNumbers[2]), data.pressure) ||
        !writeFloat(legacy, "co2Equivalent", legacyNumbers[3], sizeof(legacyNumbers[3]), data.co2Equivalent) ||
        !writeFloat(legacy, "brightness", legacyNumbers[4], sizeof(legacyNumbers[4]), data.brightness) ||
        !writeFloat(legacy, "dewPoint", legacyNumbers[5], sizeof(legacyNumbers[5]), data.dewPoint))
        return false;
    legacy["brightnessValid"] = data.brightnessValid;

    if (!writeChannel(document.createNestedObject("internal"), data.internal, channelNumbers[0]) ||
        !writeChannel(document.createNestedObject("e0"), data.e0, channelNumbers[1]) ||
        !writeChannel(document.createNestedObject("e1"), data.e1, channelNumbers[2]))
        return false;

    JsonObject battery = document.createNestedObject("battery");
    battery["batteryPresent"] = data.batteryPresent;
    battery["chargerState"] = data.chargerState;
    battery["externalPowerPresent"] = data.externalPowerPresent;
    battery["chargerFault"] = data.chargerFault;
    if (!writeFloat(battery, "batteryVoltage", batteryNumbers[0], sizeof(batteryNumbers[0]), data.batteryVoltage) ||
        !writeFloat(battery, "batteryStateOfCharge", batteryNumbers[1], sizeof(batteryNumbers[1]), data.batteryStateOfCharge) ||
        !writeFloat(battery, "batteryRatePercentPerHour", batteryNumbers[2], sizeof(batteryNumbers[2]), data.batteryRatePercentPerHour))
        return false;

    JsonObject sd = document.createNestedObject("sd");
    sd["sdStatsValid"] = data.sdStatsValid;
    if (!writeDouble(sd, "sdPercentage", sdNumbers[0], sizeof(sdNumbers[0]), data.sdPercentage) ||
        !writeDouble(sd, "sdUsedKiloBytes", sdNumbers[1], sizeof(sdNumbers[1]), data.sdUsedKiloBytes) ||
        !writeDouble(sd, "sdTotalKiloBytes", sdNumbers[2], sizeof(sdNumbers[2]), data.sdTotalKiloBytes))
        return false;

    if (document.overflowed())
        return false;
    const size_t expected = measureJson(document);
    if (expected == 0U || expected >= outputCapacity)
        return false;
    written = serializeJson(document, output, outputCapacity);
    return written == expected;
}

template <typename T>
inline bool readField(JsonObjectConst object, const char *name, T &destination)
{
    JsonVariantConst value = object[name];
    if (value.isNull() || !value.is<T>())
        return false;
    destination = value.as<T>();
    return true;
}

inline bool readSpecialFloat(JsonVariantConst value, float &destination)
{
    if (value.is<float>())
    {
        destination = value.as<float>();
        return true;
    }
    if (!value.is<const char *>())
        return false;
    const char *text = value.as<const char *>();
    if (strcmp(text, "NaN") == 0) destination = NAN;
    else if (strcmp(text, "Infinity") == 0) destination = INFINITY;
    else if (strcmp(text, "-Infinity") == 0) destination = -INFINITY;
    else return false;
    return true;
}

inline bool readSpecialFloat(JsonVariantConst value, double &destination)
{
    if (value.is<double>())
    {
        destination = value.as<double>();
        return true;
    }
    if (!value.is<const char *>())
        return false;
    const char *text = value.as<const char *>();
    if (strcmp(text, "NaN") == 0) destination = NAN;
    else if (strcmp(text, "Infinity") == 0) destination = INFINITY;
    else if (strcmp(text, "-Infinity") == 0) destination = -INFINITY;
    else return false;
    return true;
}

inline bool readField(JsonObjectConst object, const char *name, float &destination)
{
    return readSpecialFloat(object[name], destination);
}

inline bool readField(JsonObjectConst object, const char *name, double &destination)
{
    return readSpecialFloat(object[name], destination);
}

inline bool readObject(JsonObjectConst parent, const char *name,
                       JsonObjectConst &object)
{
    JsonVariantConst value = parent[name];
    if (value.isNull() || !value.is<JsonObjectConst>())
        return false;
    object = value.as<JsonObjectConst>();
    return true;
}

inline bool deserialize(const char *input, size_t inputLength, Data &data,
                        const char **reason = nullptr)
{
    const auto fail = [reason](const char *message) {
        if (reason != nullptr)
            *reason = message;
        return false;
    };
    if (input == nullptr || inputLength == 0U)
        return fail("EMPTY_RECORD");

    StaticJsonDocument<JSON_DOCUMENT_CAPACITY> document;
    const DeserializationError jsonError = deserializeJson(document, input, inputLength);
    if (jsonError)
        return fail(jsonError.c_str());

    uint8_t version = 0U;
    if (!readField(document.as<JsonObjectConst>(), "schema", version) ||
        !isReadableJsonSchema(version))
        return fail("SCHEMA_MISMATCH");

    Data decoded{};
    if (!readField(document.as<JsonObjectConst>(), "timestampMs", decoded.timestampMs) ||
        !readField(document.as<JsonObjectConst>(), "timestampValid", decoded.timestampValid) ||
        !readField(document.as<JsonObjectConst>(), "environmentalValid", decoded.environmentalValid))
        return fail("MISSING_RECORD_METADATA");

    JsonObjectConst legacy;
    if (!readObject(document.as<JsonObjectConst>(), "legacy", legacy) ||
        !readField(legacy, "temperature", decoded.temperature) ||
        !readField(legacy, "humidity", decoded.humidity) ||
        !readField(legacy, "pressure", decoded.pressure) ||
        !readField(legacy, "co2Equivalent", decoded.co2Equivalent) ||
        !readField(legacy, "brightness", decoded.brightness) ||
        !readField(legacy, "dewPoint", decoded.dewPoint))
        return fail("MISSING_LEGACY_DATA");

    JsonObjectConst internal;
    JsonObjectConst e0;
    JsonObjectConst e1;
    if (!readObject(document.as<JsonObjectConst>(), "internal", internal) ||
        !readObject(document.as<JsonObjectConst>(), "e0", e0) ||
        !readObject(document.as<JsonObjectConst>(), "e1", e1) ||
        !readChannel(internal, decoded.internal) ||
        !readChannel(e0, decoded.e0) ||
        !readChannel(e1, decoded.e1))
        return fail("MISSING_OR_INVALID_SENSOR_SLOT");

    JsonObjectConst battery;
    if (!readObject(document.as<JsonObjectConst>(), "battery", battery) ||
        !readField(battery, "batteryVoltage", decoded.batteryVoltage) ||
        !readField(battery, "batteryPresent", decoded.batteryPresent) ||
        !readField(battery, "batteryStateOfCharge", decoded.batteryStateOfCharge) ||
        !readField(battery, "batteryRatePercentPerHour", decoded.batteryRatePercentPerHour) ||
        !readField(battery, "chargerState", decoded.chargerState) ||
        !readField(battery, "externalPowerPresent", decoded.externalPowerPresent) ||
        !readField(battery, "chargerFault", decoded.chargerFault))
        return fail("MISSING_OR_INVALID_BATTERY_DATA");

    JsonObjectConst sd;
    if (!readObject(document.as<JsonObjectConst>(), "sd", sd) ||
        !readField(sd, "sdPercentage", decoded.sdPercentage) ||
        !readField(sd, "sdUsedKiloBytes", decoded.sdUsedKiloBytes) ||
        !readField(sd, "sdTotalKiloBytes", decoded.sdTotalKiloBytes))
        return fail("MISSING_OR_INVALID_SD_DATA");

    decoded.sequence = 0U;
    if (version >= 4U && !readField(document.as<JsonObjectConst>(), "sequence", decoded.sequence))
        return fail("MISSING_SEQUENCE");

    if (version >= 3U)
    {
        if (!readField(legacy, "brightnessValid", decoded.brightnessValid) ||
            !readField(sd, "sdStatsValid", decoded.sdStatsValid))
            return fail("MISSING_VALIDITY_FLAGS");
    }
    else
    {
        // Schema 2: brightness held the internal sensor only, and the microSD
        // statistics were not measured.
        updateBrightnessAverage(decoded);
        decoded.sdStatsValid = false;
    }

    float normalizedSoc = NAN;
    decoded.batteryStateOfCharge = normalizeBatterySoc(decoded.batteryStateOfCharge, normalizedSoc)
                                       ? normalizedSoc
                                       : NAN;
    // Schemas 2-4 do not encode acquisition validity; retain their values without inferring it.
    // Before record v2 only NTP set the clock.
    decoded.timeSource = decoded.timestampValid ? TIME_SOURCE_NTP : TIME_SOURCE_NONE;

    data = decoded;
    if (reason != nullptr)
        *reason = "OK";
    return true;
}
// ---------------------------------------------------------------------------
// Binary record (schema 5). Little-endian, fields copied one by one (no struct
// padding), CRC32 (IEEE 802.3) over everything before the CRC. Floats and
// doubles are stored as their IEEE bits, so NaN and infinities survive.
// Layout: version u8 | flags u16 | chargerState u8 | sequence u32 |
// timestampMs u64 | 6 aggregated floats | 3 x (channel flags u8 + 6 floats) |
// 3 battery floats | 3 microSD doubles | CRC32 u32.
// Schema 6 inserts before the CRC: 3 x channel BSEC2 byte (bits 0-1 CO2eq
// accuracy, bit 2 stabilized) | time source u8 | configuration hash u16.
// ---------------------------------------------------------------------------
constexpr size_t BINARY_CHANNEL_SIZE = 1U + 6U * sizeof(float);
constexpr size_t BINARY_RECORD_SIZE_V5 = 1U + 2U + 1U + 4U + 8U + 6U * sizeof(float) +
                                         3U * BINARY_CHANNEL_SIZE + 3U * sizeof(float) +
                                         3U * sizeof(double) + 4U;
constexpr size_t BINARY_RECORD_SIZE = BINARY_RECORD_SIZE_V5 + 3U + 1U + 2U;

inline uint32_t crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < length; ++i)
    {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

class BinaryWriter
{
public:
    explicit BinaryWriter(uint8_t *buffer) : buffer_(buffer) {}
    template <typename T> void put(T value)
    {
        uint8_t bytes[sizeof(T)];
        memcpy(bytes, &value, sizeof(T));
        for (size_t i = 0; i < sizeof(T); ++i) // ESP32 and the test host are little-endian
            buffer_[offset_ + i] = bytes[i];
        offset_ += sizeof(T);
    }
    size_t size() const { return offset_; }

private:
    uint8_t *buffer_;
    size_t offset_ = 0U;
};

class BinaryReader
{
public:
    explicit BinaryReader(const uint8_t *buffer) : buffer_(buffer) {}
    template <typename T> T get()
    {
        T value;
        memcpy(&value, buffer_ + offset_, sizeof(T));
        offset_ += sizeof(T);
        return value;
    }

private:
    const uint8_t *buffer_;
    size_t offset_ = 0U;
};

enum RecordFlag : uint16_t
{
    FLAG_TIMESTAMP_VALID = 1U << 0,
    FLAG_ENVIRONMENTAL_VALID = 1U << 1,
    FLAG_BRIGHTNESS_VALID = 1U << 2,
    FLAG_FUEL_GAUGE_VALID = 1U << 3,
    FLAG_BATTERY_PRESENT = 1U << 4,
    FLAG_BATTERY_SOC_VALID = 1U << 5,
    FLAG_CHARGER_VALID = 1U << 6,
    FLAG_EXTERNAL_POWER = 1U << 7,
    FLAG_CHARGER_FAULT = 1U << 8,
    FLAG_SD_STATS_VALID = 1U << 9
};

inline void putChannel(BinaryWriter &writer, const SensorChannelData &channel)
{
    const uint8_t flags = static_cast<uint8_t>(
        (channel.configured ? 1U : 0U) | (channel.present ? 2U : 0U) |
        (channel.bmeAvailable ? 4U : 0U) | (channel.bmeValid ? 8U : 0U) |
        (channel.lightAvailable ? 16U : 0U) | (channel.lightValid ? 32U : 0U));
    writer.put<uint8_t>(flags);
    writer.put<float>(channel.temperature);
    writer.put<float>(channel.humidity);
    writer.put<float>(channel.pressure);
    writer.put<float>(channel.dewPoint);
    writer.put<float>(channel.co2Equivalent);
    writer.put<float>(channel.brightness);
}

inline void getChannel(BinaryReader &reader, SensorChannelData &channel)
{
    const uint8_t flags = reader.get<uint8_t>();
    channel.configured = (flags & 1U) != 0U;
    channel.present = (flags & 2U) != 0U;
    channel.bmeAvailable = (flags & 4U) != 0U;
    channel.bmeValid = (flags & 8U) != 0U;
    channel.lightAvailable = (flags & 16U) != 0U;
    channel.lightValid = (flags & 32U) != 0U;
    channel.temperature = reader.get<float>();
    channel.humidity = reader.get<float>();
    channel.pressure = reader.get<float>();
    channel.dewPoint = reader.get<float>();
    channel.co2Equivalent = reader.get<float>();
    channel.brightness = reader.get<float>();
}

inline void serializeBinary(const Data &data, uint8_t (&output)[BINARY_RECORD_SIZE])
{
    const uint16_t flags = static_cast<uint16_t>(
        (data.timestampValid ? FLAG_TIMESTAMP_VALID : 0U) |
        (data.environmentalValid ? FLAG_ENVIRONMENTAL_VALID : 0U) |
        (data.brightnessValid ? FLAG_BRIGHTNESS_VALID : 0U) |
        (data.fuelGaugeValid ? FLAG_FUEL_GAUGE_VALID : 0U) |
        (data.batteryPresent ? FLAG_BATTERY_PRESENT : 0U) |
        (data.batterySocValid ? FLAG_BATTERY_SOC_VALID : 0U) |
        (data.chargerValid ? FLAG_CHARGER_VALID : 0U) |
        (data.externalPowerPresent ? FLAG_EXTERNAL_POWER : 0U) |
        (data.chargerFault ? FLAG_CHARGER_FAULT : 0U) |
        (data.sdStatsValid ? FLAG_SD_STATS_VALID : 0U));
    BinaryWriter writer(output);
    writer.put<uint8_t>(BINARY_SCHEMA_VERSION);
    writer.put<uint16_t>(flags);
    writer.put<uint8_t>(data.chargerState);
    writer.put<uint32_t>(data.sequence);
    writer.put<uint64_t>(data.timestampMs);
    writer.put<float>(data.temperature);
    writer.put<float>(data.humidity);
    writer.put<float>(data.pressure);
    writer.put<float>(data.co2Equivalent);
    writer.put<float>(data.dewPoint);
    writer.put<float>(data.brightness);
    putChannel(writer, data.internal);
    putChannel(writer, data.e0);
    putChannel(writer, data.e1);
    writer.put<float>(data.batteryVoltage);
    writer.put<float>(data.batteryStateOfCharge);
    writer.put<float>(data.batteryRatePercentPerHour);
    writer.put<double>(data.sdPercentage);
    writer.put<double>(data.sdUsedKiloBytes);
    writer.put<double>(data.sdTotalKiloBytes);
    const SensorChannelData *channels[3] = {&data.internal, &data.e0, &data.e1};
    for (const SensorChannelData *channel : channels)
        writer.put<uint8_t>(static_cast<uint8_t>((channel->co2Accuracy & 0x03U) |
                                                 (channel->bsecStabilized ? 0x04U : 0U)));
    writer.put<uint8_t>(data.timeSource);
    writer.put<uint16_t>(data.cfgHash);
    writer.put<uint32_t>(crc32(output, writer.size()));
}

inline bool deserializeBinary(const uint8_t *input, size_t inputLength, Data &data,
                              const char **reason = nullptr)
{
    const auto fail = [reason](const char *message) {
        if (reason != nullptr)
            *reason = message;
        return false;
    };
    if (input == nullptr || inputLength == 0U)
        return fail("BINARY_SIZE");
    const bool schema6 = input[0] == BINARY_SCHEMA_VERSION;
    if (!schema6 && input[0] != BINARY_SCHEMA_VERSION_V5)
        return fail("SCHEMA_MISMATCH");
    const size_t expectedSize = schema6 ? BINARY_RECORD_SIZE : BINARY_RECORD_SIZE_V5;
    if (inputLength != expectedSize)
        return fail("BINARY_SIZE");
    uint32_t storedCrc = 0U;
    memcpy(&storedCrc, input + expectedSize - 4U, sizeof(storedCrc));
    if (storedCrc != crc32(input, expectedSize - 4U))
        return fail("CRC_MISMATCH");

    Data decoded{};
    BinaryReader reader(input);
    (void)reader.get<uint8_t>();
    const uint16_t flags = reader.get<uint16_t>();
    decoded.chargerState = reader.get<uint8_t>();
    decoded.sequence = reader.get<uint32_t>();
    decoded.timestampMs = reader.get<uint64_t>();
    decoded.temperature = reader.get<float>();
    decoded.humidity = reader.get<float>();
    decoded.pressure = reader.get<float>();
    decoded.co2Equivalent = reader.get<float>();
    decoded.dewPoint = reader.get<float>();
    decoded.brightness = reader.get<float>();
    getChannel(reader, decoded.internal);
    getChannel(reader, decoded.e0);
    getChannel(reader, decoded.e1);
    decoded.batteryVoltage = reader.get<float>();
    decoded.batteryStateOfCharge = reader.get<float>();
    decoded.batteryRatePercentPerHour = reader.get<float>();
    decoded.sdPercentage = reader.get<double>();
    decoded.sdUsedKiloBytes = reader.get<double>();
    decoded.sdTotalKiloBytes = reader.get<double>();
    decoded.timestampValid = (flags & FLAG_TIMESTAMP_VALID) != 0U;
    if (schema6)
    {
        SensorChannelData *channels[3] = {&decoded.internal, &decoded.e0, &decoded.e1};
        for (SensorChannelData *channel : channels)
        {
            const uint8_t bsec = reader.get<uint8_t>();
            channel->co2Accuracy = bsec & 0x03U;
            channel->bsecStabilized = (bsec & 0x04U) != 0U;
        }
        decoded.timeSource = reader.get<uint8_t>();
        decoded.cfgHash = reader.get<uint16_t>();
    }
    else
    {
        // Schema 5: before record v2 only NTP set the clock.
        decoded.timeSource = decoded.timestampValid ? TIME_SOURCE_NTP : TIME_SOURCE_NONE;
    }
    decoded.environmentalValid = (flags & FLAG_ENVIRONMENTAL_VALID) != 0U;
    decoded.brightnessValid = (flags & FLAG_BRIGHTNESS_VALID) != 0U;
    decoded.fuelGaugeValid = (flags & FLAG_FUEL_GAUGE_VALID) != 0U;
    decoded.batteryPresent = (flags & FLAG_BATTERY_PRESENT) != 0U;
    decoded.batterySocValid = (flags & FLAG_BATTERY_SOC_VALID) != 0U;
    decoded.chargerValid = (flags & FLAG_CHARGER_VALID) != 0U;
    decoded.externalPowerPresent = (flags & FLAG_EXTERNAL_POWER) != 0U;
    decoded.chargerFault = (flags & FLAG_CHARGER_FAULT) != 0U;
    decoded.sdStatsValid = (flags & FLAG_SD_STATS_VALID) != 0U;
    data = decoded;
    if (reason != nullptr)
        *reason = "OK";
    return true;
}
} // namespace DataBufferRecord

#endif // DATA_BUFFER_RECORD_H
