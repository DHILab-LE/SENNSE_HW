#ifndef TELEMETRY_RECORD_H
#define TELEMETRY_RECORD_H

#include <stddef.h>
#include <stdint.h>

#include "Data.h"

/**
 * @file telemetry_record.h
 * @brief The telemetry record (version 2): one per acquisition, identical on every transport.
 *
 * A record carries the aggregated values (averages over the valid sensors),
 * battery and power status, microSD usage and provenance metadata. Values are
 * stored already quantized to the transmission resolution, so Ethernet, Wi-Fi
 * and LoRaWAN deliver exactly the same numbers to ThingsBoard.
 *
 * Fields, ThingsBoard keys and resolution:
 *
 * | Field                | Key                     | Unit / resolution              | Present when            |
 * |----------------------|-------------------------|--------------------------------|-------------------------|
 * | timestamp            | ts                      | 1 s (sent as ms)               | time source not none    |
 * | temperature          | data_temperature        | 0.01 degC                      | VALID_TEMPERATURE       |
 * | relative humidity    | data_humidity           | 0.01 %                         | VALID_HUMIDITY          |
 * | dew point            | data_dew_point          | 0.01 degC                      | temperature and humidity|
 * | pressure             | data_pressure           | 0.1 hPa                        | VALID_PRESSURE          |
 * | CO2 equivalent       | data_co2                | 1 ppm                          | VALID_CO2               |
 * | brightness valid     | data_brightnessValid    | boolean                        | always                  |
 * | brightness           | data_brightness         | 0.1 lux                        | brightness valid        |
 * | battery voltage      | data_batteryVoltage     | 0.001 V                        | VALID_BATTERY_VOLTAGE   |
 * | battery present      | data_batteryPresent     | boolean                        | VALID_FUEL_GAUGE        |
 * | state of charge      | data_batterySOC         | 0.01 %                         | VALID_BATTERY_SOC       |
 * | charge rate          | data_batteryRate        | 0.01 %/h                       | VALID_BATTERY_SOC       |
 * | charger state        | data_chargerState       | BQ25186 CHARGE_STAT code       | VALID_CHARGER           |
 * | external power       | data_externalPower      | boolean                        | VALID_CHARGER           |
 * | charger fault        | data_chargerFault       | boolean                        | VALID_CHARGER           |
 * | microSD stats valid  | data_sdValid            | boolean                        | always                  |
 * | microSD usage        | data_sdPercentage       | 0.01 %                         | microSD valid           |
 * | microSD used         | data_sdUsedKiloBytes    | 1 KiB                          | microSD valid           |
 * | microSD capacity     | data_sdTotalKiloBytes   | 1 KiB                          | microSD valid           |
 * | sample origin        | data_sampleOrigin       | "LIVE" or "BUFFERED"           | always                  |
 * | transport            | data_currentConnection  | "Ethernet", "WiFi", "LoRa"     | always                  |
 * | record format        | data_recordVersion      | FORMAT_VERSION                 | always                  |
 * | sequence number      | data_seq                | uint32, 0 = unknown            | always                  |
 * | time source          | data_tsSource           | "ntp", "network", "none"       | always                  |
 * | validity bitmask     | data_validity           | VALID_* and SATURATED_* bits   | always                  |
 * | CO2eq accuracy       | data_co2Accuracy        | BSEC2 accuracy 0-3 (minimum)   | VALID_CO2               |
 * | BSEC2 stabilized     | data_bsecStabilized     | boolean                        | VALID_CO2               |
 * | contributing channels| data_channels           | CHANNEL_* bitmask              | always                  |
 * | configuration hash   | data_cfgHash            | low 16 bits of cfgCrc32        | always                  |
 *
 * A value whose validity bit is clear is omitted from the JSON, never sent
 * as 0. In the LoRaWAN payload it is sent as 0 and the validity bitmask says
 * it is not a reading. A value outside the range of its field is clamped to
 * it and its SATURATED_* bit is set.
 *
 * With per-channel values enabled (Wi-Fi and Ethernet only), the JSON also
 * carries data_ch_<int|e0|e1>_<temperature|humidity|pressure|co2|co2Accuracy|brightness>
 * for each channel with a valid reading.
 *
 * The binary layout is documented with encodeBinary().
 */
namespace TelemetryRecord
{
constexpr uint8_t FORMAT_VERSION = 2U;
constexpr uint8_t FORMAT_VERSION_V1 = 1U;

/** @brief Size of the LoRaWAN application payload, version 2. */
constexpr size_t BINARY_SIZE = 45U;
/** @brief Size of the version 1 payload, used when version 2 does not fit the frame. */
constexpr size_t BINARY_SIZE_V1 = 36U;

/** @brief Upper bound of the JSON text, including the timestamp wrapper and per-channel values. */
constexpr size_t JSON_TEXT_CAPACITY = 1536U;

/** @name data_validity bits (specification section 3.1) */
///@{
constexpr uint16_t VALID_TEMPERATURE = 0x0001U;
constexpr uint16_t VALID_HUMIDITY = 0x0002U;
constexpr uint16_t VALID_PRESSURE = 0x0004U;
constexpr uint16_t VALID_CO2 = 0x0008U;
constexpr uint16_t VALID_BATTERY_VOLTAGE = 0x0010U; ///< fuel gauge read and a cell present
constexpr uint16_t VALID_BATTERY_SOC = 0x0020U;     ///< state of charge and charge rate
constexpr uint16_t VALID_CHARGER = 0x0040U;         ///< charger state, fault and external power
constexpr uint16_t SATURATED_TEMPERATURE = 0x0080U;
constexpr uint16_t SATURATED_HUMIDITY = 0x0100U;
constexpr uint16_t SATURATED_PRESSURE = 0x0200U;
constexpr uint16_t SATURATED_CO2 = 0x0400U;
constexpr uint16_t VALID_FUEL_GAUGE = 0x0800U;      ///< fuel gauge read: batteryPresent is meaningful
///@}

/** @name data_channels bits */
///@{
constexpr uint8_t CHANNEL_INTERNAL = 0x01U;
constexpr uint8_t CHANNEL_E0 = 0x02U;
constexpr uint8_t CHANNEL_E1 = 0x04U;
///@}

enum class Origin : uint8_t
{
    Live,    ///< Sent in the cycle in which it was acquired.
    Buffered ///< Sent in a later cycle, from the local buffer.
};

/** @brief Binary layout of the LoRaWAN payload. */
enum class Layout : uint8_t
{
    V2, ///< BINARY_SIZE bytes (default).
    V1  ///< BINARY_SIZE_V1 bytes: the first 36 bytes of V2 with format version 1.
};

/** @brief Quantized values of one sensor channel (JSON only, never in the LoRaWAN payload). */
struct ChannelValues
{
    bool bmeValid = false;
    bool lightValid = false;
    int16_t temperatureCenti = 0;
    uint16_t humidityCenti = 0U;
    uint16_t pressureDeci = 0U;
    uint16_t co2Ppm = 0U;
    uint8_t co2Accuracy = 0U;
    uint32_t brightnessDeci = 0U;
};

struct Record
{
    uint32_t sequence = 0U;
    uint8_t timeSource = TIME_SOURCE_NONE;
    bool timestampValid = false;
    uint32_t timestampSeconds = 0U; ///< Unix time, UTC.

    uint16_t validity = 0U;   ///< VALID_* and SATURATED_* bits.
    uint8_t co2Accuracy = 0U; ///< Minimum over the contributing channels.
    bool bsecStabilized = false;
    uint8_t channels = 0U;    ///< CHANNEL_* bits of the channels in the averages.
    uint16_t cfgHash = 0U;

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

    ChannelValues channel[3]; ///< INTERNAL, E0, E1.

    Origin origin = Origin::Live;
};

/** @brief Builds the record of @p sample. Fields whose validity bit is clear are 0. */
Record fromData(const Data &sample, Origin origin);

/** @brief Text of data_tsSource: "ntp", "network" or "none". */
const char *timeSourceText(uint8_t timeSource);

/**
 * @brief Encodes the LoRaWAN application payload (big-endian).
 *
 * | Offset | Size | Field                                             |
 * |--------|------|---------------------------------------------------|
 * | 0      | 1    | format version (2; 1 with Layout::V1)             |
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
 * | 36     | 4    | sequence number, uint32 (V2 only)                 |
 * | 40     | 2    | validity, uint16 (V2 only)                        |
 * | 42     | 1    | status, see STATUS_* (V2 only)                    |
 * | 43     | 2    | configuration hash, uint16 (V2 only)              |
 *
 * 45 bytes leave 6 bytes under the smallest EU868 limit (51 bytes at
 * DR0-DR2) for MAC answers piggybacked in FOpts; when they do not fit, the
 * caller retries with Layout::V1.
 */
bool encodeBinary(const Record &record, uint8_t *output, size_t capacity, size_t &length,
                  Layout layout = Layout::V2);

constexpr uint8_t FLAG_TIMESTAMP_VALID = 0x01U;
constexpr uint8_t FLAG_BRIGHTNESS_VALID = 0x02U;
constexpr uint8_t FLAG_SD_VALID = 0x04U;
constexpr uint8_t FLAG_BATTERY_PRESENT = 0x08U;
constexpr uint8_t FLAG_EXTERNAL_POWER = 0x10U;
constexpr uint8_t FLAG_CHARGER_FAULT = 0x20U;
constexpr uint8_t FLAG_BUFFERED = 0x40U;

/** @name Status byte (offset 42): bits 0-1 time source, 2-3 CO2eq accuracy, 4 stabilized, 5-7 channels */
///@{
constexpr uint8_t STATUS_TIME_SOURCE_MASK = 0x03U;
constexpr uint8_t STATUS_CO2_ACCURACY_SHIFT = 2U;
constexpr uint8_t STATUS_BSEC_STABILIZED = 0x10U;
constexpr uint8_t STATUS_CHANNELS_SHIFT = 5U;
///@}

/**
 * @brief Writes the ThingsBoard telemetry JSON of @p record.
 *
 * With a time source other than none the output is {"ts":<ms>,"values":{...}},
 * otherwise a flat object (ThingsBoard then uses the arrival time).
 *
 * @param transport Value of data_currentConnection.
 * @param includeChannels Adds the per-channel values (data_ch_*).
 */
bool serializeJson(const Record &record, const char *transport, bool includeChannels,
                   char *output, size_t capacity, size_t &written);
} // namespace TelemetryRecord

#endif // TELEMETRY_RECORD_H
