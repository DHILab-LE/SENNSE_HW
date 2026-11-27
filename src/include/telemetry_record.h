#ifndef TELEMETRY_RECORD_H
#define TELEMETRY_RECORD_H

#include <stddef.h>
#include <stdint.h>

#include "Data.h"

/**
 * @file telemetry_record.h
 * @brief The telemetry record: one per acquisition, identical on every transport.
 *
 * A record carries only aggregated values (averages over the valid sensors),
 * battery and power status, microSD usage and metadata. Values are stored
 * already quantized to the transmission resolution, so Ethernet, Wi-Fi and
 * LoRaWAN deliver exactly the same numbers to ThingsBoard.
 *
 * Fields, ThingsBoard keys and resolution:
 *
 * | Field                | Key                     | Unit / resolution          |
 * |----------------------|-------------------------|----------------------------|
 * | timestamp            | ts                      | 1 s (sent as ms)           |
 * | temperature          | data_temperature        | 0.01 degC                  |
 * | relative humidity    | data_humidity           | 0.01 %                     |
 * | dew point            | data_dew_point          | 0.01 degC                  |
 * | pressure             | data_pressure           | 0.1 hPa                    |
 * | CO2 equivalent       | data_co2                | 1 ppm                      |
 * | brightness valid     | data_brightnessValid    | boolean                    |
 * | brightness           | data_brightness         | 0.1 lux (only when valid)  |
 * | battery voltage      | data_batteryVoltage     | 0.001 V                    |
 * | battery present      | data_batteryPresent     | boolean                    |
 * | state of charge      | data_batterySOC         | 0.01 %                     |
 * | charge rate          | data_batteryRate        | 0.01 %/h                   |
 * | charger state        | data_chargerState       | BQ25186 CHARGE_STAT code   |
 * | external power       | data_externalPower      | boolean                    |
 * | charger fault        | data_chargerFault       | boolean                    |
 * | microSD stats valid  | data_sdValid            | boolean                    |
 * | microSD usage        | data_sdPercentage       | 0.01 % (only when valid)   |
 * | microSD used         | data_sdUsedKiloBytes    | 1 KiB (only when valid)    |
 * | microSD capacity     | data_sdTotalKiloBytes   | 1 KiB (only when valid)    |
 * | sample origin        | data_sampleOrigin       | "LIVE" or "BUFFERED"       |
 * | transport            | data_currentConnection  | "Ethernet", "WiFi", "LoRa" |
 * | record format        | data_recordVersion      | FORMAT_VERSION             |
 *
 * Values outside the range of the binary field are clamped to it.
 * The binary layout is documented with encodeBinary().
 */
namespace TelemetryRecord
{
constexpr uint8_t FORMAT_VERSION = 1U;

/** @brief Size of the LoRaWAN application payload (one record). */
constexpr size_t BINARY_SIZE = 36U;

/** @brief Upper bound of the JSON text, including the timestamp wrapper. */
constexpr size_t JSON_TEXT_CAPACITY = 768U;

enum class Origin : uint8_t
{
    Live,    ///< Sent in the cycle in which it was acquired.
    Buffered ///< Sent in a later cycle, from the local buffer.
};

struct Record
{
    bool timestampValid = false;
    uint32_t timestampSeconds = 0U; ///< Unix time, UTC.

    int16_t temperatureCenti = 0;
    uint16_t humidityCenti = 0U;
    int16_t dewPointCenti = 0;
    uint16_t pressureDeci = 0U;
    uint16_t co2Ppm = 0U;

    bool brightnessValid = false;
    uint32_t brightnessDeci = 0U; ///< 24-bit range.

    uint16_t batteryMillivolts = 0U;
    bool batteryPresent = false;
    uint16_t stateOfChargeCenti = 0U;
    int16_t chargeRateCenti = 0;
    uint8_t chargerState = 0U;
    bool externalPower = false;
    bool chargerFault = false;

    bool sdValid = false;
    uint16_t sdPercentCenti = 0U;
    uint32_t sdUsedKiB = 0U;
    uint32_t sdTotalKiB = 0U;

    Origin origin = Origin::Live;
};

/**
 * @brief Builds the record of @p sample.
 *
 * Only the aggregated fields of Data are used; per-channel values are
 * never part of a record.
 */
Record fromData(const Data &sample, Origin origin);

/**
 * @brief Encodes the LoRaWAN application payload (BINARY_SIZE bytes, big-endian).
 *
 * | Offset | Size | Field                                             |
 * |--------|------|---------------------------------------------------|
 * | 0      | 1    | format version (FORMAT_VERSION)                   |
 * | 1      | 1    | flags, see FLAG_*                                 |
 * | 2      | 4    | timestamp, uint32, Unix seconds                   |
 * | 6      | 2    | temperature, int16, 0.01 degC                     |
 * | 8      | 2    | humidity, uint16, 0.01 %                          |
 * | 10     | 2    | dew point, int16, 0.01 degC                       |
 * | 12     | 2    | pressure, uint16, 0.1 hPa                         |
 * | 14     | 2    | CO2 equivalent, uint16, ppm                       |
 * | 16     | 3    | brightness, uint24, 0.1 lux                       |
 * | 19     | 2    | battery voltage, uint16, mV                       |
 * | 21     | 2    | state of charge, uint16, 0.01 %                   |
 * | 23     | 2    | charge rate, int16, 0.01 %/h                      |
 * | 25     | 1    | charger state, uint8                              |
 * | 26     | 2    | microSD usage, uint16, 0.01 %                     |
 * | 28     | 4    | microSD used, uint32, KiB                         |
 * | 32     | 4    | microSD capacity, uint32, KiB                     |
 *
 * 36 bytes fit the smallest EU868 limit (51 bytes at DR0-DR2).
 */
bool encodeBinary(const Record &record, uint8_t *output, size_t capacity, size_t &length);

constexpr uint8_t FLAG_TIMESTAMP_VALID = 0x01U;
constexpr uint8_t FLAG_BRIGHTNESS_VALID = 0x02U;
constexpr uint8_t FLAG_SD_VALID = 0x04U;
constexpr uint8_t FLAG_BATTERY_PRESENT = 0x08U;
constexpr uint8_t FLAG_EXTERNAL_POWER = 0x10U;
constexpr uint8_t FLAG_CHARGER_FAULT = 0x20U;
constexpr uint8_t FLAG_BUFFERED = 0x40U;

/**
 * @brief Writes the ThingsBoard telemetry JSON of @p record.
 *
 * With a valid timestamp the output is {"ts":<ms>,"values":{...}},
 * otherwise a flat object (ThingsBoard then uses the arrival time).
 *
 * @param transport Value of data_currentConnection.
 */
bool serializeJson(const Record &record, const char *transport,
                   char *output, size_t capacity, size_t &written);
} // namespace TelemetryRecord

#endif // TELEMETRY_RECORD_H
