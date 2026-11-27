#ifndef DATA_H
#define DATA_H

#include <stdint.h>
#include <math.h>

struct SensorChannelData
{
    bool configured = false;
    bool present = false;
    bool bmeAvailable = false;
    bool bmeValid = false;
    bool lightAvailable = false;
    bool lightValid = false;
    float temperature = 0.0f;
    float humidity = 0.0f;
    float pressure = 0.0f;
    float dewPoint = 0.0f;
    float co2Equivalent = 0.0f;
    float brightness = 0.0f;
};

/**
 * @brief One acquisition.
 *
 * The aggregated fields are the only measurement values transmitted (see
 * telemetry_record.h). Each is the average over the valid channels; a
 * channel that is missing or invalid is excluded, and a single valid
 * channel is used as is. The per-channel values are kept for the serial
 * console and the local buffer only.
 */
struct Data
{
    /// Acquisition counter kept in non-volatile memory; 0 when unknown.
    uint32_t sequence = 0;
    uint64_t timestampMs = 0;
    bool timestampValid = false;

    /// At least one valid BME688: temperature, humidity, pressure, CO2 and dew point are valid.
    bool environmentalValid;
    float temperature;
    float humidity;
    float pressure;
    float co2Equivalent;
    /// Computed from the averaged temperature and humidity.
    float dewPoint;
    /// At least one valid light sensor: brightness is valid.
    bool brightnessValid = false;
    float brightness;

    SensorChannelData internal;
    SensorChannelData e0;
    SensorChannelData e1;

    float batteryVoltage;
    bool fuelGaugeValid = false;
    bool batteryPresent;
    float batteryStateOfCharge;
    bool batterySocValid = false;
    float batteryRatePercentPerHour;
    bool chargerValid = false;
    uint8_t chargerState;
    bool externalPowerPresent;
    bool chargerFault;

    /// microSD usage read right after the sample was logged; false when the card was unavailable.
    bool sdStatsValid = false;
    double sdPercentage;
    double sdUsedKiloBytes;
    double sdTotalKiloBytes;
};

/** @brief Normalize a finite, nonnegative MAX17048 SOC for application consumers. */
inline bool normalizeBatterySoc(float sourcePercent, float &normalizedPercent)
{
    if (!isfinite(sourcePercent) || sourcePercent < 0.0f)
    {
        normalizedPercent = NAN;
        return false;
    }

    normalizedPercent = sourcePercent > 100.0f ? 100.0f : sourcePercent;
    return true;
}

/**
 * @brief Recomputes the aggregated brightness from the per-channel values.
 *
 * Average of the light sensors with lightValid set. When none is valid,
 * brightnessValid is cleared and brightness is set to 0.
 */
inline void updateBrightnessAverage(Data &data)
{
    const SensorChannelData *channels[3] = {&data.internal, &data.e0, &data.e1};
    float sum = 0.0f;
    uint8_t count = 0U;
    for (const SensorChannelData *channel : channels)
    {
        if (!channel->lightValid)
            continue;
        sum += channel->brightness;
        ++count;
    }
    data.brightnessValid = count > 0U;
    data.brightness = count > 0U ? sum / static_cast<float>(count) : 0.0f;
}

#endif // DATA_H
