#include "telemetry_record.h"

#include <ArduinoJson.h>
#include <math.h>

namespace TelemetryRecord
{
namespace
{
constexpr uint32_t UINT24_MAX_VALUE = 0xFFFFFFU;

/** @brief Rounds value * scale to the nearest integer, clamped to [minimum, maximum]. */
int64_t quantize(double value, double scale, int64_t minimum, int64_t maximum)
{
    if (!isfinite(value))
        return 0;
    const double scaled = round(value * scale);
    if (scaled <= static_cast<double>(minimum))
        return minimum;
    if (scaled >= static_cast<double>(maximum))
        return maximum;
    return static_cast<int64_t>(scaled);
}

int16_t toInt16(double value, double scale)
{
    return static_cast<int16_t>(quantize(value, scale, INT16_MIN, INT16_MAX));
}

uint16_t toUint16(double value, double scale)
{
    return static_cast<uint16_t>(quantize(value, scale, 0, UINT16_MAX));
}

uint32_t toUint(double value, double scale, uint32_t maximum)
{
    return static_cast<uint32_t>(quantize(value, scale, 0, maximum));
}

void put16(uint8_t *p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

void put24(uint8_t *p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v >> 16);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v);
}

void put32(uint8_t *p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}
} // namespace

Record fromData(const Data &sample, Origin origin)
{
    Record r;
    r.origin = origin;

    const uint64_t seconds = sample.timestampMs / 1000ULL;
    r.timestampValid = sample.timestampValid && seconds > 0U && seconds <= UINT32_MAX;
    r.timestampSeconds = r.timestampValid ? static_cast<uint32_t>(seconds) : 0U;

    r.temperatureCenti = toInt16(sample.temperature, 100.0);
    r.humidityCenti = toUint16(sample.humidity, 100.0);
    r.dewPointCenti = toInt16(sample.dewPoint, 100.0);
    r.pressureDeci = toUint16(sample.pressure, 10.0);
    r.co2Ppm = toUint16(sample.co2Equivalent, 1.0);

    r.brightnessValid = sample.brightnessValid && isfinite(sample.brightness);
    r.brightnessDeci = r.brightnessValid ? toUint(sample.brightness, 10.0, UINT24_MAX_VALUE) : 0U;

    r.batteryMillivolts = toUint16(sample.batteryVoltage, 1000.0);
    r.batteryPresent = sample.batteryPresent;
    r.stateOfChargeCenti = toUint16(sample.batteryStateOfCharge, 100.0);
    r.chargeRateCenti = toInt16(sample.batteryRatePercentPerHour, 100.0);
    r.chargerState = sample.chargerState;
    r.externalPower = sample.externalPowerPresent;
    r.chargerFault = sample.chargerFault;

    r.sdValid = sample.sdStatsValid && sample.sdTotalKiloBytes > 0.0;
    if (r.sdValid)
    {
        r.sdPercentCenti = toUint16(sample.sdPercentage, 100.0);
        r.sdUsedKiB = toUint(sample.sdUsedKiloBytes, 1.0, UINT32_MAX);
        r.sdTotalKiB = toUint(sample.sdTotalKiloBytes, 1.0, UINT32_MAX);
    }
    return r;
}

bool encodeBinary(const Record &r, uint8_t *out, size_t capacity, size_t &length)
{
    length = 0U;
    if (out == nullptr || capacity < BINARY_SIZE)
        return false;

    uint8_t flags = 0U;
    if (r.timestampValid)
        flags |= FLAG_TIMESTAMP_VALID;
    if (r.brightnessValid)
        flags |= FLAG_BRIGHTNESS_VALID;
    if (r.sdValid)
        flags |= FLAG_SD_VALID;
    if (r.batteryPresent)
        flags |= FLAG_BATTERY_PRESENT;
    if (r.externalPower)
        flags |= FLAG_EXTERNAL_POWER;
    if (r.chargerFault)
        flags |= FLAG_CHARGER_FAULT;
    if (r.origin == Origin::Buffered)
        flags |= FLAG_BUFFERED;

    out[0] = FORMAT_VERSION;
    out[1] = flags;
    put32(out + 2, r.timestampSeconds);
    put16(out + 6, static_cast<uint16_t>(r.temperatureCenti));
    put16(out + 8, r.humidityCenti);
    put16(out + 10, static_cast<uint16_t>(r.dewPointCenti));
    put16(out + 12, r.pressureDeci);
    put16(out + 14, r.co2Ppm);
    put24(out + 16, r.brightnessDeci);
    put16(out + 19, r.batteryMillivolts);
    put16(out + 21, r.stateOfChargeCenti);
    put16(out + 23, static_cast<uint16_t>(r.chargeRateCenti));
    out[25] = r.chargerState;
    put16(out + 26, r.sdPercentCenti);
    put32(out + 28, r.sdUsedKiB);
    put32(out + 32, r.sdTotalKiB);
    length = BINARY_SIZE;
    return true;
}

bool serializeJson(const Record &r, const char *transport,
                   char *output, size_t capacity, size_t &written)
{
    written = 0U;
    if (output == nullptr || capacity == 0U)
        return false;

    // Static storage keeps the document off the task stack; serialization is synchronous.
    static StaticJsonDocument<1024> document;
    document.clear();
    JsonObject values;
    if (r.timestampValid)
    {
        document["ts"] = static_cast<uint64_t>(r.timestampSeconds) * 1000ULL;
        values = document.createNestedObject("values");
    }
    else
    {
        values = document.to<JsonObject>();
    }

    // Each value is integer / scale: the codec of the LoRaWAN path performs the same division.
    values["data_temperature"] = r.temperatureCenti / 100.0;
    values["data_humidity"] = r.humidityCenti / 100.0;
    values["data_dew_point"] = r.dewPointCenti / 100.0;
    values["data_pressure"] = r.pressureDeci / 10.0;
    values["data_co2"] = r.co2Ppm;
    values["data_brightnessValid"] = r.brightnessValid;
    if (r.brightnessValid)
        values["data_brightness"] = r.brightnessDeci / 10.0;
    values["data_batteryVoltage"] = r.batteryMillivolts / 1000.0;
    values["data_batteryPresent"] = r.batteryPresent;
    values["data_batterySOC"] = r.stateOfChargeCenti / 100.0;
    values["data_batteryRate"] = r.chargeRateCenti / 100.0;
    values["data_chargerState"] = r.chargerState;
    values["data_externalPower"] = r.externalPower;
    values["data_chargerFault"] = r.chargerFault;
    values["data_sdValid"] = r.sdValid;
    if (r.sdValid)
    {
        values["data_sdPercentage"] = r.sdPercentCenti / 100.0;
        values["data_sdUsedKiloBytes"] = r.sdUsedKiB;
        values["data_sdTotalKiloBytes"] = r.sdTotalKiB;
    }
    values["data_sampleOrigin"] = r.origin == Origin::Buffered ? "BUFFERED" : "LIVE";
    values["data_currentConnection"] = transport != nullptr ? transport : "";
    values["data_recordVersion"] = FORMAT_VERSION;

    if (document.overflowed())
        return false;
    const size_t expected = measureJson(document);
    if (expected == 0U || expected >= capacity)
        return false;
    written = ::serializeJson(document, output, capacity);
    return written == expected;
}
} // namespace TelemetryRecord
