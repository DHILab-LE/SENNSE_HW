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
 * Record schema written by this firmware.
 * Schema 3 adds the brightness and microSD-statistics validity flags.
 * Schema 4 adds the record sequence number.
 * Older readable records are converted when read: schema 2 brightness is
 * recomputed from the per-channel values and its microSD statistics are
 * marked invalid; schemas 2 and 3 have sequence 0 (unknown).
 */
constexpr uint8_t SCHEMA_VERSION = 4U;
constexpr uint8_t OLDEST_READABLE_SCHEMA = 2U;
constexpr size_t JSON_DOCUMENT_CAPACITY = JSON_OBJECT_SIZE(11) + JSON_OBJECT_SIZE(7) +
                                         3U * JSON_OBJECT_SIZE(12) + JSON_OBJECT_SIZE(7) +
                                         JSON_OBJECT_SIZE(4) + 768U;
constexpr size_t JSON_TEXT_CAPACITY = 1728U;

inline bool isReadableSchema(uint8_t version)
{
    return version >= OLDEST_READABLE_SCHEMA && version <= SCHEMA_VERSION;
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

inline bool serialize(const Data &data, char *output, size_t outputCapacity,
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
    document["schema"] = SCHEMA_VERSION;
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
        !isReadableSchema(version))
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

    data = decoded;
    if (reason != nullptr)
        *reason = "OK";
    return true;
}
} // namespace DataBufferRecord

#endif // DATA_BUFFER_RECORD_H
