#include "telemetry_record.h"

#include <ArduinoJson.h>
#include <math.h>

namespace TelemetryRecord
{
namespace
{
constexpr uint32_t UINT24_MAX_VALUE = 0xFFFFFFU;

/**
 * @brief Rounds value * scale to the nearest integer, clamped to [minimum, maximum].
 *
 * @param saturated Set when the value was clamped (left untouched otherwise).
 */
int64_t quantize(double value, double scale, int64_t minimum, int64_t maximum,
                 bool *saturated = nullptr)
{
    if (!isfinite(value))
        return 0;
    const double scaled = round(value * scale);
    if (scaled < static_cast<double>(minimum))
    {
        if (saturated != nullptr)
            *saturated = true;
        return minimum;
    }
    if (scaled > static_cast<double>(maximum))
    {
        if (saturated != nullptr)
            *saturated = true;
        return maximum;
    }
    return static_cast<int64_t>(scaled);
}

int16_t toInt16(double value, double scale, bool *saturated = nullptr)
{
    return static_cast<int16_t>(quantize(value, scale, INT16_MIN, INT16_MAX, saturated));
}

uint16_t toUint16(double value, double scale, bool *saturated = nullptr)
{
    return static_cast<uint16_t>(quantize(value, scale, 0, UINT16_MAX, saturated));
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

ChannelValues channelValues(const SensorChannelData &channel)
{
    ChannelValues v;
    v.bmeValid = channel.bmeValid && isfinite(channel.temperature) &&
                 isfinite(channel.humidity) && isfinite(channel.pressure) &&
                 isfinite(channel.co2Equivalent);
    if (v.bmeValid)
    {
        v.temperatureCenti = toInt16(channel.temperature, 100.0);
        v.humidityCenti = toUint16(channel.humidity, 100.0);
        v.pressureDeci = toUint16(channel.pressure, 10.0);
        v.co2Ppm = toUint16(channel.co2Equivalent, 1.0);
        v.co2Accuracy = channel.co2Accuracy > 3U ? 3U : channel.co2Accuracy;
    }
    v.lightValid = channel.lightValid && isfinite(channel.brightness);
    if (v.lightValid)
        v.brightnessDeci = toUint(channel.brightness, 10.0, UINT24_MAX_VALUE);
    return v;
}

const char *const CHANNEL_KEYS[3] = {"int", "e0", "e1"};
} // namespace

const char *timeSourceText(uint8_t timeSource)
{
    switch (timeSource)
    {
    case TIME_SOURCE_NTP: return "ntp";
    case TIME_SOURCE_NETWORK: return "network";
    default: return "none";
    }
}

Record fromData(const Data &sample, Origin origin)
{
    Record r;
    r.origin = origin;
    r.sequence = sample.sequence;
    r.cfgHash = sample.cfgHash;

    const uint64_t seconds = sample.timestampMs / 1000ULL;
    r.timestampValid = sample.timestampValid && seconds > 0U && seconds <= UINT32_MAX;
    r.timestampSeconds = r.timestampValid ? static_cast<uint32_t>(seconds) : 0U;
    // A record without a usable timestamp has no time source, whatever the clock said.
    r.timeSource = r.timestampValid && sample.timeSource != TIME_SOURCE_NONE
                       ? sample.timeSource
                       : TIME_SOURCE_NONE;
    if (r.timeSource == TIME_SOURCE_NONE)
        r.timestampValid = false;

    // Channels that entered the averages, with their BSEC2 calibration state.
    const SensorChannelData *channels[3] = {&sample.internal, &sample.e0, &sample.e1};
    const uint8_t channelBits[3] = {CHANNEL_INTERNAL, CHANNEL_E0, CHANNEL_E1};
    uint8_t minimumAccuracy = 3U;
    bool allStabilized = true;
    for (uint8_t i = 0U; i < 3U; ++i)
    {
        r.channel[i] = channelValues(*channels[i]);
        if (!channels[i]->bmeValid)
            continue;
        r.channels |= channelBits[i];
        const uint8_t accuracy = channels[i]->co2Accuracy > 3U ? 3U : channels[i]->co2Accuracy;
        if (accuracy < minimumAccuracy)
            minimumAccuracy = accuracy;
        allStabilized = allStabilized && channels[i]->bsecStabilized;
    }

    // Environmental values: a channel is in the averages only with a complete
    // BSEC2 output (temperature, humidity, pressure and CO2-equivalent).
    if (sample.environmentalValid && r.channels != 0U)
    {
        bool saturated = false;
        if (isfinite(sample.temperature))
        {
            r.temperatureCenti = toInt16(sample.temperature, 100.0, &saturated);
            r.validity |= VALID_TEMPERATURE | (saturated ? SATURATED_TEMPERATURE : 0U);
        }
        saturated = false;
        if (isfinite(sample.humidity))
        {
            r.humidityCenti = toUint16(sample.humidity, 100.0, &saturated);
            r.validity |= VALID_HUMIDITY | (saturated ? SATURATED_HUMIDITY : 0U);
        }
        saturated = false;
        if (isfinite(sample.pressure))
        {
            r.pressureDeci = toUint16(sample.pressure, 10.0, &saturated);
            r.validity |= VALID_PRESSURE | (saturated ? SATURATED_PRESSURE : 0U);
        }
        saturated = false;
        if (isfinite(sample.co2Equivalent))
        {
            r.co2Ppm = toUint16(sample.co2Equivalent, 1.0, &saturated);
            r.validity |= VALID_CO2 | (saturated ? SATURATED_CO2 : 0U);
            r.co2Accuracy = minimumAccuracy;
            r.bsecStabilized = allStabilized;
        }
        if ((r.validity & (VALID_TEMPERATURE | VALID_HUMIDITY)) == (VALID_TEMPERATURE | VALID_HUMIDITY))
            r.dewPointCenti = toInt16(sample.dewPoint, 100.0);
    }
    else
    {
        r.channels = 0U;
    }

    r.brightnessValid = sample.brightnessValid && isfinite(sample.brightness);
    r.brightnessDeci = r.brightnessValid ? toUint(sample.brightness, 10.0, UINT24_MAX_VALUE) : 0U;

    // Battery: without a cell the gauge measures the charger output, so
    // voltage, state of charge and rate describe no battery.
    if (sample.fuelGaugeValid)
    {
        r.validity |= VALID_FUEL_GAUGE;
        r.batteryPresent = sample.batteryPresent;
        if (sample.batteryPresent && isfinite(sample.batteryVoltage))
        {
            r.validity |= VALID_BATTERY_VOLTAGE;
            r.batteryMillivolts = toUint16(sample.batteryVoltage, 1000.0);
        }
        if (sample.batteryPresent && sample.batterySocValid &&
            isfinite(sample.batteryStateOfCharge) && isfinite(sample.batteryRatePercentPerHour))
        {
            r.validity |= VALID_BATTERY_SOC;
            r.stateOfChargeCenti = toUint16(sample.batteryStateOfCharge, 100.0);
            r.chargeRateCenti = toInt16(sample.batteryRatePercentPerHour, 100.0);
        }
    }
    if (sample.chargerValid)
    {
        r.validity |= VALID_CHARGER;
        r.chargerState = sample.chargerState;
        r.externalPower = sample.externalPowerPresent;
        r.chargerFault = sample.chargerFault;
    }

    r.sdValid = sample.sdStatsValid && sample.sdTotalKiloBytes > 0.0;
    if (r.sdValid)
    {
        r.sdPercentCenti = toUint16(sample.sdPercentage, 100.0);
        r.sdUsedKiB = toUint(sample.sdUsedKiloBytes, 1.0, UINT32_MAX);
        r.sdTotalKiB = toUint(sample.sdTotalKiloBytes, 1.0, UINT32_MAX);
    }
    return r;
}

bool encodeBinary(const Record &r, uint8_t *out, size_t capacity, size_t &length, Layout layout)
{
    length = 0U;
    const size_t size = layout == Layout::V1 ? BINARY_SIZE_V1 : BINARY_SIZE;
    if (out == nullptr || capacity < size)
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

    out[0] = layout == Layout::V1 ? FORMAT_VERSION_V1 : FORMAT_VERSION;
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
    if (layout == Layout::V2)
    {
        const uint8_t status = static_cast<uint8_t>(
            (r.timeSource & STATUS_TIME_SOURCE_MASK) |
            ((r.co2Accuracy & 0x03U) << STATUS_CO2_ACCURACY_SHIFT) |
            (r.bsecStabilized ? STATUS_BSEC_STABILIZED : 0U) |
            ((r.channels & 0x07U) << STATUS_CHANNELS_SHIFT));
        put32(out + 36, r.sequence);
        put16(out + 40, r.validity);
        out[42] = status;
        put16(out + 43, r.cfgHash);
    }
    length = size;
    return true;
}

bool serializeJson(const Record &r, const char *transport, bool includeChannels,
                   char *output, size_t capacity, size_t &written)
{
    written = 0U;
    if (output == nullptr || capacity == 0U)
        return false;

    // Static storage keeps the document off the task stack; serialization is synchronous.
    static StaticJsonDocument<2048> document;
    document.clear();
    JsonObject values;
    if (r.timeSource != TIME_SOURCE_NONE)
    {
        document["ts"] = static_cast<uint64_t>(r.timestampSeconds) * 1000ULL;
        values = document.createNestedObject("values");
    }
    else
    {
        values = document.to<JsonObject>();
    }

    // Each value is integer / scale: the codec of the LoRaWAN path performs the same division.
    if (r.validity & VALID_TEMPERATURE)
        values["data_temperature"] = r.temperatureCenti / 100.0;
    if (r.validity & VALID_HUMIDITY)
        values["data_humidity"] = r.humidityCenti / 100.0;
    if ((r.validity & (VALID_TEMPERATURE | VALID_HUMIDITY)) == (VALID_TEMPERATURE | VALID_HUMIDITY))
        values["data_dew_point"] = r.dewPointCenti / 100.0;
    if (r.validity & VALID_PRESSURE)
        values["data_pressure"] = r.pressureDeci / 10.0;
    if (r.validity & VALID_CO2)
    {
        values["data_co2"] = r.co2Ppm;
        values["data_co2Accuracy"] = r.co2Accuracy;
        values["data_bsecStabilized"] = r.bsecStabilized;
    }
    values["data_brightnessValid"] = r.brightnessValid;
    if (r.brightnessValid)
        values["data_brightness"] = r.brightnessDeci / 10.0;
    if (r.validity & VALID_BATTERY_VOLTAGE)
        values["data_batteryVoltage"] = r.batteryMillivolts / 1000.0;
    if (r.validity & VALID_FUEL_GAUGE)
        values["data_batteryPresent"] = r.batteryPresent;
    if (r.validity & VALID_BATTERY_SOC)
    {
        values["data_batterySOC"] = r.stateOfChargeCenti / 100.0;
        values["data_batteryRate"] = r.chargeRateCenti / 100.0;
    }
    if (r.validity & VALID_CHARGER)
    {
        values["data_chargerState"] = r.chargerState;
        values["data_externalPower"] = r.externalPower;
        values["data_chargerFault"] = r.chargerFault;
    }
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
    values["data_seq"] = r.sequence;
    values["data_tsSource"] = timeSourceText(r.timeSource);
    values["data_validity"] = r.validity;
    values["data_channels"] = r.channels;
    values["data_cfgHash"] = r.cfgHash;

    if (includeChannels)
    {
        char key[40];
        for (uint8_t i = 0U; i < 3U; ++i)
        {
            const ChannelValues &c = r.channel[i];
            if (c.bmeValid)
            {
                snprintf(key, sizeof(key), "data_ch_%s_temperature", CHANNEL_KEYS[i]);
                values[key] = c.temperatureCenti / 100.0;
                snprintf(key, sizeof(key), "data_ch_%s_humidity", CHANNEL_KEYS[i]);
                values[key] = c.humidityCenti / 100.0;
                snprintf(key, sizeof(key), "data_ch_%s_pressure", CHANNEL_KEYS[i]);
                values[key] = c.pressureDeci / 10.0;
                snprintf(key, sizeof(key), "data_ch_%s_co2", CHANNEL_KEYS[i]);
                values[key] = c.co2Ppm;
                snprintf(key, sizeof(key), "data_ch_%s_co2Accuracy", CHANNEL_KEYS[i]);
                values[key] = c.co2Accuracy;
            }
            if (c.lightValid)
            {
                snprintf(key, sizeof(key), "data_ch_%s_brightness", CHANNEL_KEYS[i]);
                values[key] = c.brightnessDeci / 10.0;
            }
        }
    }

    if (document.overflowed())
        return false;
    const size_t expected = measureJson(document);
    if (expected == 0U || expected >= capacity)
        return false;
    written = ::serializeJson(document, output, capacity);
    return written == expected;
}
} // namespace TelemetryRecord
