#include "sensors.h"
#include "phase_timing.h"

#include <Arduino.h>
#include <math.h>
#include <new>
#include <string.h>
#include "bsec2.h"
#include <Preferences.h>
#include <Wire.h>
#include "config.h"
#include "pins.h"
#include "board_support.h"
#include "board_power.h"
#include "external_sensor_ports.h"
#include "led_controller.h"
#include "i2c_bus.h"
#include "bq25186_registers.h"
#include "opt3004_driver.h"
#include "max17048_driver.h"
#include "bq25186_driver.h"
#include "logging.h"
#include "preferences_utils.h"
#include "esp_sleep.h"
#include "esp32/rtc.h"

static Bsec2 bme;  // Primary BME688 on 0x76 (BSEC2 instance #1)
static Bsec2 *bme0 = nullptr;
static Bsec2 *bme2 = nullptr; // E1 uses the legacy BSEC2 state namespace.
struct BsecInstanceMemory
{
    uint8_t bytes[BSEC_INSTANCE_SIZE];
};
static BsecInstanceMemory *bsecMemory0 = nullptr;
static BsecInstanceMemory *bsecMemory2 = nullptr;
static uint8_t bsecMemory1[BSEC_INSTANCE_SIZE] = {};
static bool bme1Initialized = false;
static bool bme0Initialized = false;
static bool bme2Initialized = false;
static bool bsecStateDirty1 = false;
static bool bsecStateDirty0 = false;
static bool bsecStateDirty2 = false;

// Bosch BSEC2 package configuration: BME688, 3.3 V, ULP (300 s), 4-day calibration.
// ULP matches the deep-sleep cycle (SAMPLE_INTERVAL_SECONDS); the previous LP
// configuration (3 s) needed a measurement every 3 s and never calibrated.
static const uint8_t bsecConfigBme688Lp33v4d[] = {
#include "config/bme688/bme688_sel_33v_300s_4d/bsec_selectivity.txt"
};
static_assert(sizeof(bsecConfigBme688Lp33v4d) == BSEC_MAX_PROPERTY_BLOB_SIZE,
              "Unexpected size for Bosch BME688 33V/3s/4d BSEC2 configuration");

static constexpr uint32_t BSEC_NVS_STATE_MAGIC = UINT32_C(0x534E4D32); // "SNM2"
static constexpr uint16_t BSEC_NVS_STATE_SCHEMA = 1U;
static constexpr char BSEC_NVS_INTERNAL_NAMESPACE[] = "bsec2m2_i";
static constexpr char BSEC_NVS_E0_NAMESPACE[] = "bsec2m2_e0";
static constexpr char BSEC_NVS_E1_NAMESPACE[] = "bsec2m2_e";
static constexpr uint8_t OPT3004_E0_ADDRESS = 0x44U;
static constexpr uint8_t OPT3004_E1_ADDRESS = 0x45U;
static constexpr char BSEC_NVS_STATE_KEY[] = "record";

struct BsecNvsStateRecord
{
    uint32_t magic;
    uint16_t schema;
    uint8_t address;
    uint8_t algorithmMajor;
    uint8_t algorithmMinor;
    uint8_t algorithmMajorBugfix;
    uint8_t algorithmMinorBugfix;
    uint16_t stateSize;
    uint16_t reserved;
    uint32_t configurationCrc;
    uint32_t stateCrc;
    uint8_t state[BSEC_MAX_STATE_BLOB_SIZE];
};

static uint32_t bsecCrc32(const uint8_t *bytes, size_t size)
{
    uint32_t crc = UINT32_C(0xFFFFFFFF);
    for (size_t i = 0; i < size; ++i)
    {
        crc ^= bytes[i];
        for (uint8_t bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1U) ^ ((crc & 1U) ? UINT32_C(0xEDB88320) : 0U);
    }
    return ~crc;
}

static bool bsecStateHasData(const uint8_t *state)
{
    for (size_t i = 0; i < BSEC_MAX_STATE_BLOB_SIZE; ++i)
        if (state[i] != 0U)
            return true;
    return false;
}

static bool bsecStateRecordMatches(const BsecNvsStateRecord &record,
                                   const Bsec2 &sensor, uint8_t address,
                                   const char **reason)
{
    if (record.magic != BSEC_NVS_STATE_MAGIC) *reason = "MAGIC_MISMATCH";
    else if (record.schema != BSEC_NVS_STATE_SCHEMA) *reason = "SCHEMA_MISMATCH";
    else if (record.address != address) *reason = "SENSOR_ADDRESS_MISMATCH";
    else if (record.algorithmMajor != sensor.version.major ||
             record.algorithmMinor != sensor.version.minor ||
             record.algorithmMajorBugfix != sensor.version.major_bugfix ||
             record.algorithmMinorBugfix != sensor.version.minor_bugfix) *reason = "BSEC_VERSION_MISMATCH";
    else if (record.stateSize != BSEC_MAX_STATE_BLOB_SIZE) *reason = "STATE_SIZE_MISMATCH";
    else if (record.configurationCrc != bsecCrc32(bsecConfigBme688Lp33v4d,
                                                   sizeof(bsecConfigBme688Lp33v4d))) *reason = "CONFIG_MISMATCH";
    else if (!bsecStateHasData(record.state)) *reason = "EMPTY_STATE";
    else if (record.stateCrc != bsecCrc32(record.state, BSEC_MAX_STATE_BLOB_SIZE)) *reason = "STATE_CRC_MISMATCH";
    else
    {
        *reason = "OK";
        return true;
    }
    return false;
}

// The BSEC state changes at every acquisition. A copy is kept in RTC memory,
// which survives deep sleep, and is restored at every timer or button wake-up;
// NVS is written only every BSEC_NVS_SAVE_PERIOD_S (and the first time), as
// in the Bosch BSEC2 examples, to limit flash wear. After a power loss or a
// restart the state is restored from NVS and may be up to that period old.
static constexpr uint32_t BSEC_NVS_SAVE_PERIOD_S = 6U * 3600U;

struct BsecRtcSlot
{
    BsecNvsStateRecord record;     // last exported state (validated like an NVS record)
    uint32_t secondsSinceNvsSave;  // acquisition time accumulated since the last NVS write
    bool nvsUpToDateOnce;          // NVS holds a record written or restored since power-up
    uint32_t sensorId;             // BME688 unique ID of the sensor that produced the state
};

// One slot per BSEC instance: INTERNAL, E0, E1.
RTC_DATA_ATTR static BsecRtcSlot bsecRtcSlots[3];

// The state stays bound to the port, and records the BME688 that produced it
// (record v2): a state saved by another sensor is discarded at load, so one
// sensor's calibration is never applied to another. Kept under its own key,
// next to the state record, so that states saved by earlier firmware (no key)
// are still restored once and then tagged.
static constexpr char BSEC_NVS_SENSOR_ID_KEY[] = "bmeId";

// Unique ID read from each port's BME688 in this cycle (0 = not read).
static uint32_t bmeUniqueIds[3] = {0U, 0U, 0U};
// Kept across deep sleep, cleared at every restart (sensorSetup()).
RTC_DATA_ATTR static SensorModuleInfo moduleInfo[3];

static int8_t bsecPortIndex(const char *nameSpace)
{
    if (strcmp(nameSpace, BSEC_NVS_INTERNAL_NAMESPACE) == 0)
        return 0;
    if (strcmp(nameSpace, BSEC_NVS_E0_NAMESPACE) == 0)
        return 1;
    if (strcmp(nameSpace, BSEC_NVS_E1_NAMESPACE) == 0)
        return 2;
    return -1;
}

static BsecRtcSlot *bsecRtcSlotFor(const char *nameSpace)
{
    const int8_t index = bsecPortIndex(nameSpace);
    return index >= 0 ? &bsecRtcSlots[index] : nullptr;
}

// RTC memory holds this power-up's data only after a deep-sleep wake-up.
// After a restart (factory reset, OTA, portal) the NVS copy is used instead.
static bool bsecRtcCacheUsable()
{
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    return cause == ESP_SLEEP_WAKEUP_TIMER || cause == ESP_SLEEP_WAKEUP_EXT0;
}

static Opt3004Driver ambientLight;
static Opt3004Driver externalAmbientLight;
static bool ambientLightInitialized = false;
static bool externalAmbientLightInitialized = false;
static Max17048Driver fuelGauge;
static Bq25186Driver charger;
bool sensorsInitializationOk = true;


static uint8_t bsecState[BSEC_MAX_STATE_BLOB_SIZE] = {0};  // State for primary BME
static uint8_t bsecState0[BSEC_MAX_STATE_BLOB_SIZE] = {0};
static uint8_t bsecState2[BSEC_MAX_STATE_BLOB_SIZE] = {0}; // State for secondary BME

struct BmeOutputSample
{
    float temperature = NAN;
    float humidity = NAN;
    float pressureHpa = NAN;
    float co2Equivalent = NAN;
    float stabilization = NAN;
    uint8_t temperatureAccuracy = 0;
    uint8_t humidityAccuracy = 0;
    uint8_t pressureAccuracy = 0;
    uint8_t co2Accuracy = 0;
    uint8_t stabilizationAccuracy = 0;
    int64_t timestampNs = 0;
    bool hasTemperature = false;
    bool hasHumidity = false;
    bool hasPressure = false;
    bool hasCo2Equivalent = false;
    bool hasStabilization = false;
    bool seenTemperature = false;
    bool seenHumidity = false;
    bool seenPressure = false;
    bool seenCo2Equivalent = false;
    bool seenStabilization = false;
};

static BmeOutputSample bmeOutput1;
static BmeOutputSample bmeOutput0;
static BmeOutputSample bmeOutput2;
static int64_t outputWindowStartNs = 0;
static bool outputCollectionActive = false;

static void recordBsecOutputs(BmeOutputSample &sample, const bsecOutputs &outputs, const char *label)
{
    if (!outputs.nOutputs)
        return;

    for (uint8_t i = 0; i < outputs.nOutputs; ++i)
    {
        const bsecData &output = outputs.output[i];
        const bool fresh = !outputCollectionActive || output.time_stamp >= outputWindowStartNs;
#ifdef SENNSE_DEBUG_LOGS
        Serial.printf("[%s] output id=%u value=%.3f accuracy=%u timestamp=%lld ns fresh=%s\n",
                      label, output.sensor_id, output.signal, output.accuracy,
                      static_cast<long long>(output.time_stamp), fresh ? "yes" : "no");
#else
        (void)label;
#endif

        switch (output.sensor_id)
        {
        case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE: sample.seenTemperature = true; break;
        case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY: sample.seenHumidity = true; break;
        case BSEC_OUTPUT_RAW_PRESSURE: sample.seenPressure = true; break;
        case BSEC_OUTPUT_CO2_EQUIVALENT: sample.seenCo2Equivalent = true; break;
        case BSEC_OUTPUT_STABILIZATION_STATUS: sample.seenStabilization = true; break;
        default: break;
        }
        if (!fresh)
            continue;

        if ((output.sensor_id == BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE ||
             output.sensor_id == BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY ||
             output.sensor_id == BSEC_OUTPUT_RAW_PRESSURE ||
             output.sensor_id == BSEC_OUTPUT_CO2_EQUIVALENT) &&
            output.time_stamp > sample.timestampNs)
            sample.timestampNs = output.time_stamp;
        switch (output.sensor_id)
        {
        case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE:
            sample.temperature = output.signal;
            sample.temperatureAccuracy = output.accuracy;
            sample.hasTemperature = true;
            break;
        case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY:
            sample.humidity = output.signal;
            sample.humidityAccuracy = output.accuracy;
            sample.hasHumidity = true;
            break;
        case BSEC_OUTPUT_RAW_PRESSURE:
            sample.pressureHpa = output.signal; // Runtime BSEC2 output is already in hPa.
            sample.pressureAccuracy = output.accuracy;
            sample.hasPressure = true;
            break;
        case BSEC_OUTPUT_CO2_EQUIVALENT:
            sample.co2Equivalent = output.signal;
            sample.co2Accuracy = output.accuracy;
            sample.hasCo2Equivalent = true;
            break;
        case BSEC_OUTPUT_STABILIZATION_STATUS:
            sample.stabilization = output.signal;
            sample.stabilizationAccuracy = output.accuracy;
            sample.hasStabilization = true;
            break;
        default:
            break;
        }
    }
}

static void bsecCallback1(const bme68xData, const bsecOutputs outputs, const Bsec2)
{
    recordBsecOutputs(bmeOutput1, outputs, "BSEC-INTERNAL");
}

static void bsecCallback0(const bme68xData, const bsecOutputs outputs, const Bsec2)
{
    recordBsecOutputs(bmeOutput0, outputs, "BSEC-E0");
}

static void bsecCallback2(const bme68xData, const bsecOutputs outputs, const Bsec2)
{
    recordBsecOutputs(bmeOutput2, outputs, "BSEC-E1");
}

// BSEC requires timestamps that keep increasing. Bsec2 uses millis() by
// default, which restarts at 0 at every wake-up from deep sleep. The RTC timer
// counts through deep sleep but restarts at power-on, while a state restored
// from NVS remembers the time of its last measurement and BSEC would not
// measure again until the clock passes it. The clock value at each NVS save is
// therefore stored next to the state, and after a power-on the clock resumes
// from it (offset kept in RTC memory).
//
// After any boot that is not a deep-sleep wake-up the absolute RTC time is not
// trusted either: ESP-IDF keeps the RTC time bookkeeping in RTC no-init memory,
// and an OTA image with a different RTC memory layout reads it from the wrong
// address (seen on 28/11/2026: 1.7e15 ms). The clock is then rebased to 0 at
// boot (offset = -RTC time, modulo 2^64) and moved forward to the NVS value.
// Saved clocks above BSEC_CLOCK_MAX_MS are rejected with their state: in
// nanoseconds they would overflow BSEC's int64 timestamps.
//
// Bsec2 takes a 32-bit millis function and adds 0xFFFFFFFF ms for each
// overflow it sees, but its overflow counter restarts at 0 with every boot.
// The clock is therefore kept in 64 bits, handed to Bsec2 modulo 0xFFFFFFFF,
// and after each begin() the counter is brought to the right value through
// the public getTimeMs() (bsecPrimeOverflowCounter()). Without this, BSEC
// would see time go back after 49.7 days and stop measuring.
static constexpr char BSEC_NVS_CLOCK_KEY[] = "clock";
static constexpr uint64_t BSEC_MILLIS_SPAN = 0xFFFFFFFFULL; // Bsec2's step per overflow
static constexpr uint64_t BSEC_CLOCK_MAX_MS = 20ULL * 366ULL * 24ULL * 3600ULL * 1000ULL; // 20 years
RTC_DATA_ATTR static uint64_t bsecClockOffsetMs = 0U;
static bool bsecClockPriming = false;

static uint64_t bsecRtcMs()
{
    return esp_rtc_get_time_us() / 1000ULL;
}

static uint64_t bsecClock64Ms()
{
    return bsecRtcMs() + bsecClockOffsetMs;
}

static unsigned long bsecClockMs()
{
    if (bsecClockPriming)
        return static_cast<unsigned long>(BSEC_MILLIS_SPAN);
    return static_cast<unsigned long>(bsecClock64Ms() % BSEC_MILLIS_SPAN);
}

// Each maximum-then-current pair makes Bsec2 count one overflow, so that its
// getTimeMs() equals bsecClock64Ms().
static void bsecPrimeOverflowCounter(Bsec2 &sensor)
{
    const uint64_t overflows = bsecClock64Ms() / BSEC_MILLIS_SPAN;
    for (uint64_t i = 0; i < overflows; ++i)
    {
        bsecClockPriming = true;
        (void)sensor.getTimeMs();
        bsecClockPriming = false;
        (void)sensor.getTimeMs();
    }
}

// After a state restored from NVS: continue one sample interval after the
// clock value of that save, so the next measurement is due now.
static void bsecResumeClockAfter(uint64_t savedClockMs)
{
    const uint64_t resumeMs = savedClockMs + static_cast<uint64_t>(SAMPLE_INTERVAL_SECONDS) * 1000ULL;
    const uint64_t nowMs = bsecClock64Ms();
    if (resumeMs > nowMs)
        bsecClockOffsetMs += resumeMs - nowMs;
}

// I2C descriptors for the BME68x library (address only; same bus for all ports).
static bme68xScommT bsecCommLow{};
static bme68xScommT bsecCommHigh{};

static bool beginBsec(Bsec2 &sensor, uint8_t address)
{
    bme68xScommT &comm = address == BME68X_I2C_ADDR_HIGH ? bsecCommHigh : bsecCommLow;
    comm.i2c.wireobj = &Wire;
    comm.i2c.i2cAddr = address;
    if (!sensor.begin(BME68X_I2C_INTF, bme68xI2cRead, bme68xI2cWrite, bme68xDelayUs,
                      &comm, bsecClockMs))
        return false;
    bsecPrimeOverflowCounter(sensor);
    return true;
}

static int64_t bsecTimeNs(Bsec2 &sensor)
{
    return sensor.getTimeMs() * INT64_C(1000000);
}

#ifdef SENNSE_DEBUG_LOGS
static float dewPointC(float temperature, float humidity)
{
    if (!isfinite(temperature) || !isfinite(humidity) || humidity <= 0.0f)
        return NAN;

    constexpr double a = 17.62;
    constexpr double b = 243.12;
    const double alpha = log(humidity / 100.0) + (a * temperature) / (b + temperature);
    return static_cast<float>((b * alpha) / (a - alpha));
}

static void printBsecSample(const char *sensorLabel, const BmeOutputSample &sample)
{
    const float dewPoint = dewPointC(sample.temperature, sample.humidity);
    char stabilizationAccuracy[4];
    if (sample.hasStabilization)
        snprintf(stabilizationAccuracy, sizeof(stabilizationAccuracy), "%u",
                 static_cast<unsigned>(sample.stabilizationAccuracy));
    else
        strcpy(stabilizationAccuracy, "N/A");
    Serial.printf("[BME %s] Temperature: %.2f C | Humidity: %.2f %% | Pressure: %.2f hPa | Dew point: %.2f C | CO2 equivalent: %.1f ppm | Timestamp: %lld ms | BSEC accuracy (T/RH/P/CO2/stab): %u/%u/%u/%u/%s\n",
                  sensorLabel, sample.temperature, sample.humidity, sample.pressureHpa, dewPoint,
                  sample.co2Equivalent,
                  static_cast<long long>(sample.timestampNs / INT64_C(1000000)),
                  sample.temperatureAccuracy, sample.humidityAccuracy, sample.pressureAccuracy,
                  sample.co2Accuracy, stabilizationAccuracy);
}

static void logBsecSampleRejection(const char *label, const BmeOutputSample &sample,
                                   int64_t nowNs, uint32_t currentMillis)
{
    const int64_t ageMs = sample.timestampNs > 0
                              ? (nowNs - sample.timestampNs) / INT64_C(1000000)
                              : INT64_MIN;
    const bool tempFinite = isfinite(sample.temperature);
    const bool humidityFinite = isfinite(sample.humidity);
    const bool pressureFinite = isfinite(sample.pressureHpa);
    const bool co2Finite = isfinite(sample.co2Equivalent);
    const bool stabilizationFinite = isfinite(sample.stabilization);
    const bool tempPlausible = tempFinite && sample.temperature >= -40.0f && sample.temperature <= 85.0f;
    const bool humidityPlausible = humidityFinite && sample.humidity >= 0.0f && sample.humidity <= 100.0f;
    const bool pressurePlausible = pressureFinite && sample.pressureHpa >= 300.0f && sample.pressureHpa <= 1100.0f;
    const bool co2Plausible = co2Finite && sample.co2Equivalent >= 0.0f;
    const bool stabilizationPlausible = stabilizationFinite && sample.stabilization >= 0.0f && sample.stabilization <= 1.0f;
    const bool timestampNotFuture = sample.timestampNs <= nowNs;
    const bool timestampInWindow = sample.timestampNs >= outputWindowStartNs;

    Serial.printf("[%s][REJECT] received T/H/P/CO2/stab=%u/%u/%u/%u/%u accepted=%u/%u/%u/%u/%u values T=%.3f RH=%.3f P=%.3f hPa CO2eq=%.3f ppm stab=%.3f accuracyCO2=%u timestamp=%lld ns (%lld ms) windowStart=%lld ms now=%lld ms millis=%lu age=%lld ms\n",
                  label, sample.seenTemperature, sample.seenHumidity, sample.seenPressure,
                  sample.seenCo2Equivalent, sample.seenStabilization,
                  sample.hasTemperature, sample.hasHumidity, sample.hasPressure,
                  sample.hasCo2Equivalent, sample.hasStabilization,
                  sample.temperature, sample.humidity, sample.pressureHpa,
                  sample.co2Equivalent, sample.stabilization, sample.co2Accuracy,
                  static_cast<long long>(sample.timestampNs),
                  static_cast<long long>(sample.timestampNs / INT64_C(1000000)),
                  static_cast<long long>(outputWindowStartNs / INT64_C(1000000)),
                  static_cast<long long>(nowNs / INT64_C(1000000)),
                  static_cast<unsigned long>(currentMillis), static_cast<long long>(ageMs));
    Serial.printf("[%s][REJECT] finite T/RH/P/CO2/stab=%u/%u/%u/%u/%u plausible T/RH/P/CO2/stab=%u/%u/%u/%u/%u timestampFresh=%u timestampNotFuture=%u CO2accuracy=informational-only stabilization=informational reasons=",
                  label, tempFinite, humidityFinite, pressureFinite, co2Finite, stabilizationFinite,
                  tempPlausible, humidityPlausible, pressurePlausible, co2Plausible,
                  stabilizationPlausible, timestampInWindow, timestampNotFuture);
    bool hasReason = false;
    const auto reason = [&hasReason](const char *text)
    {
        Serial.printf("%s%s", hasReason ? "," : "", text);
        hasReason = true;
    };
    if (!sample.hasTemperature) reason(sample.seenTemperature ? "T_STALE" : "T_MISSING");
    if (!sample.hasHumidity) reason(sample.seenHumidity ? "RH_STALE" : "RH_MISSING");
    if (!sample.hasPressure) reason(sample.seenPressure ? "P_STALE" : "P_MISSING");
    if (!sample.hasCo2Equivalent) reason(sample.seenCo2Equivalent ? "CO2_STALE" : "CO2_MISSING");
    if (sample.timestampNs <= 0) reason("TIMESTAMP_UNSET");
    else
    {
        if (!timestampInWindow) reason("TIMESTAMP_BEFORE_WINDOW");
        if (!timestampNotFuture) reason("TIMESTAMP_AFTER_NOW");
    }
    if (!tempPlausible) reason(tempFinite ? "T_OUT_OF_RANGE" : "T_NONFINITE");
    if (!humidityPlausible) reason(humidityFinite ? "RH_OUT_OF_RANGE" : "RH_NONFINITE");
    if (!pressurePlausible) reason(pressureFinite ? "P_OUT_OF_RANGE" : "P_NONFINITE");
    if (!co2Plausible) reason(co2Finite ? "CO2_NEGATIVE" : "CO2_NONFINITE");
    if (!hasReason) reason("VALIDATION_FAILED_UNCLASSIFIED");
    Serial.println();
}
#endif

static FuelGaugeReading latestFuelGauge;
static ChargerReading latestCharger;
static bool latestBatteryPresent = false;

static float calculateDewPoint(float temperature, float humidity)
{
    if (!(humidity > 0.0f))
        return 0.0f;
    constexpr double a = 17.62;
    constexpr double b = 243.12;
    const double alpha = log(humidity / 100.0) + (a * temperature) / (b + temperature);
    return static_cast<float>((b * alpha) / (a - alpha));
}

static bool initializeExternalAmbientLight(const char *slotLabel, uint8_t address)
{
    BoardI2C::ExternalOpt3004Access access;
    if (!access.begin(true, address))
        return false;

    uint8_t probeResult = BoardI2C::ADDRESS_BLOCKED_RESULT;
    uint16_t manufacturer = 0U;
    uint16_t device = 0U;
    const bool probeOk = access.probe(probeResult);
    Serial.printf("[SENSORS][%s] OPT3004 probe: %s rc=%u\n", slotLabel,
                  probeOk ? "ACK" : (probeResult == BoardI2C::ADDRESS_BLOCKED_RESULT ? "BLOCKED" : "NACK"),
                  static_cast<unsigned>(probeResult));
    const bool idsRead = probeOk && externalAmbientLight.readExternalIds(access, manufacturer, device);
    const bool idsMatch = idsRead &&
                          manufacturer == OPT3004::MANUFACTURER_ID &&
                          device == OPT3004::DEVICE_ID;
    access.revoke();
    if (idsRead)
    {
        Serial.printf("[SENSORS][%s] OPT3004 ID manufacturer=0x%04X device=0x%04X | %s\n",
                      slotLabel, manufacturer, device, idsMatch ? "OK" : "MISMATCH");
    }
    else
    {
        Serial.printf("[SENSORS][%s] OPT3004 identification: FAILED\n", slotLabel);
    }
    return idsMatch;
}

// Two 2900 mAh cells in parallel need about 20 h at 300 mA, longer than the
// BQ25186 safety timer allows (6 h factory default, 12 h maximum). When the
// timer stops the charge, the charger reports "not charging" with input power
// present, and stays there until charging is toggled: the automatic recharge
// (100 mV below 4.20 V) does not resume it. Restart it in that case, at most
// once an hour. The limit is just below the 4.20 V regulation voltage, because
// the 12 h timer can expire in the constant-voltage phase (seen at 4.185 V,
// resting at 4.17 V): a cell that finished normally reports "charge done", not
// "not charging", and a restart of a full cell terminates again within minutes.
static constexpr float CHARGE_RESTART_BELOW_VOLTS = 4.18f;
static constexpr float CHARGE_RESTART_MIN_VOLTS = 2.5f; // below: no cell or dead cell
static constexpr uint64_t CHARGE_RESTART_MIN_INTERVAL_MS = 3600ULL * 1000ULL;
RTC_DATA_ATTR static bool chargeRestartDone = false;
RTC_DATA_ATTR static uint64_t lastChargeRestartMs = 0U;

static void restartStalledCharge(const ChargerReading &chargerReading,
                                 const FuelGaugeReading &fuelGaugeReading)
{
    if ((chargerReading.status1 & BQ25186::STAT1_SAFETY_TMR_FAULT_MASK) != 0U)
        Serial.println("[POWER] Charger: safety timer expired");

    const bool thermistorNormal =
        (chargerReading.status0 & BQ25186::STAT0_TS_OPEN_MASK) == 0U &&
        (chargerReading.status1 & BQ25186::STAT1_TS_STAT_MASK) == 0U;
    const bool stalled =
        chargerReading.inputPowerGood && thermistorNormal &&
        chargerReading.chargeState == static_cast<uint8_t>(BQ25186::ChargeStatus::NotCharging) &&
        fuelGaugeReading.valid &&
        fuelGaugeReading.voltage > CHARGE_RESTART_MIN_VOLTS &&
        fuelGaugeReading.voltage < CHARGE_RESTART_BELOW_VOLTS;
    if (!stalled)
        return;

    const uint64_t nowMs = bsecRtcMs();
    if (chargeRestartDone && nowMs - lastChargeRestartMs < CHARGE_RESTART_MIN_INTERVAL_MS)
        return;

    const bool restarted = charger.setChargingEnabled(false) && charger.setChargingEnabled(true);
    chargeRestartDone = true;
    lastChargeRestartMs = nowMs;
    Serial.printf("[POWER] Charger: not charging at %.3f V with external power "
                  "(STAT0 0x%02X, STAT1 0x%02X); restart %s\n",
                  fuelGaugeReading.voltage, static_cast<unsigned>(chargerReading.status0),
                  static_cast<unsigned>(chargerReading.status1), restarted ? "sent" : "FAILED");
}

// Battery presence. Without a cell, the BQ25186 holds BAT at the 4.20 V
// regulation voltage while external power is present, and the MAX17048 (powered
// from BAT) reads it as a full battery. A cell is told apart by disabling
// charging for a moment: with a cell the gauge keeps reading the cell voltage;
// without one BAT collapses in about 0.5 s and the gauge stops answering
// (measured on four boards, tools/battery_probe/). The test runs only when the
// reading is ambiguous (external power and a voltage at the top of the charge
// curve) and at most once an hour, because toggling CHG_DIS also restarts the
// charger safety timer. Below that voltage, or on battery power, a gauge
// reading means a cell is there.
static constexpr float BATTERY_AMBIGUOUS_FROM_VOLTS = 4.10f;
static constexpr uint32_t BATTERY_TEST_WINDOW_MS = 1500U;
static constexpr uint32_t BATTERY_TEST_POLL_MS = 50U;
static constexpr uint32_t BATTERY_TEST_GAUGE_RECOVERY_MS = 600U;
static constexpr uint64_t BATTERY_TEST_MIN_INTERVAL_MS = 3600ULL * 1000ULL;
RTC_DATA_ATTR static bool batteryTestDone = false;
RTC_DATA_ATTR static bool batteryTestFoundCell = false;
RTC_DATA_ATTR static uint64_t lastBatteryTestMs = 0U;

/** @return true when a cell keeps the gauge powered with charging disabled. */
static bool runBatteryPresenceTest()
{
    if (!charger.setChargingEnabled(false))
    {
        Serial.println("[POWER] Battery presence test: charger I2C FAILED; cell assumed present");
        return true;
    }
    bool cell = true;
    float minVolts = 9.0f;
    const uint32_t startMs = millis();
    while (millis() - startMs < BATTERY_TEST_WINDOW_MS)
    {
        delay(BATTERY_TEST_POLL_MS);
        float volts = 0.0f;
        if (!fuelGauge.readVoltageVolts(volts) || volts < CHARGE_RESTART_MIN_VOLTS)
        {
            cell = false;
            break;
        }
        if (volts < minVolts)
            minVolts = volts;
    }
    const uint32_t elapsedMs = millis() - startMs;
    const bool enabled = charger.setChargingEnabled(true);
    // Without a cell the gauge restarts from power-on: let it answer again.
    if (!cell)
        delay(BATTERY_TEST_GAUGE_RECOVERY_MS);
    if (cell)
        Serial.printf("[POWER] Battery presence test: cell present (%.3f V with charging disabled)",
                      minVolts);
    else
        Serial.printf("[POWER] Battery presence test: NO cell (gauge lost BAT after %lu ms)",
                      static_cast<unsigned long>(elapsedMs));
    Serial.printf(" | charging re-enabled: %s\n", enabled ? "OK" : "FAILED");
    return cell;
}

static bool batteryPresent(const ChargerReading &chargerReading, const FuelGaugeReading &fuelGaugeReading)
{
    if (!fuelGaugeReading.valid || fuelGaugeReading.voltage < CHARGE_RESTART_MIN_VOLTS)
        return false;
    const bool ambiguous = chargerReading.valid && chargerReading.inputPowerGood &&
                           fuelGaugeReading.voltage >= BATTERY_AMBIGUOUS_FROM_VOLTS;
    if (!ambiguous)
        return true;
    const uint64_t nowMs = bsecRtcMs();
    if (!batteryTestDone || nowMs - lastBatteryTestMs >= BATTERY_TEST_MIN_INTERVAL_MS)
    {
        batteryTestFoundCell = runBatteryPresenceTest();
        batteryTestDone = true;
        lastBatteryTestMs = nowMs;
    }
    return batteryTestFoundCell;
}

// The factory safety timer is 6 h; use the 12 h maximum. Written only when it
// differs, so a timer already running is not touched at every wake-up.
static void configureChargerSafetyTimer()
{
    Bq25186Configuration configuration;
    if (!charger.readConfiguration(configuration))
        return;
    if (configuration.safetyTimer == BQ25186::SafetyTimer::Hours12)
        return;
    const bool ok = charger.setSafetyTimer(BQ25186::SafetyTimer::Hours12);
    Serial.printf("[POWER] Charger safety timer set to 12 h: %s\n", ok ? "OK" : "FAILED");
}

// MAX17048 model temperature compensation (datasheet formula, values of the
// generic model): RCOMP = RCOMP0 + (T - 20) * TempCoUp above 20 C, or
// RCOMP0 + (T - 20) * TempCoDown below. The board temperature (BME688) stands
// in for the cell temperature. Applied to the readings of the next cycles.
static constexpr float GAUGE_RCOMP0 = 151.0f; // 0x97, chip default
static constexpr float GAUGE_TEMPCO_UP = -0.5f;
static constexpr float GAUGE_TEMPCO_DOWN = -5.0f;

static void compensateFuelGaugeTemperature(float temperatureC)
{
    if (!isfinite(temperatureC) || temperatureC < -40.0f || temperatureC > 85.0f)
        return;
    const float delta = temperatureC - 20.0f;
    float rcomp = GAUGE_RCOMP0 + delta * (delta > 0.0f ? GAUGE_TEMPCO_UP : GAUGE_TEMPCO_DOWN);
    rcomp = constrain(rcomp, 0.0f, 255.0f);
    const uint8_t value = static_cast<uint8_t>(lroundf(rcomp));
    bool changed = false;
    const bool ok = fuelGauge.setRcomp(value, changed);
    if (!ok)
        Serial.println("[POWER] Fuel gauge RCOMP update: FAILED");
    else if (changed)
        Serial.printf("[POWER] Fuel gauge RCOMP set to 0x%02X for %.1f C\n",
                      static_cast<unsigned>(value), temperatureC);
}

static void updatePowerReadings()
{
    FuelGaugeReading fuelGaugeReading;
    ChargerReading chargerReading;
    fuelGaugeReading.valid = false;
    chargerReading.valid = false;
    const bool fuelGaugeRead = fuelGauge.read(fuelGaugeReading);
    if (!fuelGaugeRead)
        fuelGaugeReading.valid = false;

    const bool clearChargerFlags = BoardSupport::takeChargerInterruptPending();
    const bool chargerRead = charger.read(chargerReading, clearChargerFlags);
    if (!chargerRead && clearChargerFlags)
        BoardSupport::restoreChargerInterruptPending();
    if (chargerRead && chargerReading.deferredFlags != 0U)
        Serial.printf("[POWER] Deferred BQ25186 read-to-clear flags: 0x%02X\n",
                      static_cast<unsigned>(chargerReading.deferredFlags));
    if (chargerRead)
        restartStalledCharge(chargerReading, fuelGaugeReading);
    latestBatteryPresent = batteryPresent(chargerReading, fuelGaugeReading);

    latestFuelGauge = fuelGaugeReading;
    latestCharger = chargerReading;
    BoardSupport::showPowerState(latestCharger.valid, latestCharger.fault,
                                 latestCharger.inputPowerGood, latestCharger.chargeState);
}

void checkBmeStatus()
{
    if (bme.status != BSEC_OK)
    {
        SENNSE_DEBUG_PRINT("BSEC error: ");
        SENNSE_DEBUG_PRINTLN(bme.status);
    }

    if (bme.sensor.checkStatus() == BME68X_ERROR)
    {
        SENNSE_DEBUG_PRINT("BME68X error: ");
        SENNSE_DEBUG_PRINTLN(bme.sensor.status);
    }
}


void saveBsecConfig()
{
    const auto saveInstance = [](Bsec2 &sensor, uint8_t *exportBuffer, bool stateDirty,
                                 uint8_t address, const char *nameSpace, const char *label)
    {
        const bool apiOk = sensor.getState(exportBuffer);
        const int8_t apiStatus = sensor.status;
        if (!apiOk || apiStatus != BSEC_OK)
        {
            Serial.printf("[%s][NVS] SAVE failed BSEC=getState FAILED BSEC=%d NVS=NOT_WRITTEN bytes=%u\n",
                          label, apiStatus, static_cast<unsigned int>(BSEC_MAX_STATE_BLOB_SIZE));
            return;
        }

        if (!bsecStateHasData(exportBuffer))
        {
            Serial.printf("[%s][NVS] SAVE rejected BSEC=getState OK BSEC=%d NVS=NOT_WRITTEN reason=EMPTY_STATE bytes=%u; previous record preserved\n",
                          label, apiStatus, static_cast<unsigned int>(BSEC_MAX_STATE_BLOB_SIZE));
            return;
        }

        if (!stateDirty)
        {
            SENNSE_DEBUG_PRINTF("[%s][NVS] State save skipped; no new valid output, BSEC=%d bytes=%u\n",
                                label, apiStatus, static_cast<unsigned int>(BSEC_MAX_STATE_BLOB_SIZE));
            return;
        }

        BsecNvsStateRecord record{};
        record.magic = BSEC_NVS_STATE_MAGIC;
        record.schema = BSEC_NVS_STATE_SCHEMA;
        record.address = address;
        record.algorithmMajor = sensor.version.major;
        record.algorithmMinor = sensor.version.minor;
        record.algorithmMajorBugfix = sensor.version.major_bugfix;
        record.algorithmMinorBugfix = sensor.version.minor_bugfix;
        record.stateSize = BSEC_MAX_STATE_BLOB_SIZE;
        record.configurationCrc = bsecCrc32(bsecConfigBme688Lp33v4d,
                                             sizeof(bsecConfigBme688Lp33v4d));
        memcpy(record.state, exportBuffer, BSEC_MAX_STATE_BLOB_SIZE);
        record.stateCrc = bsecCrc32(record.state, BSEC_MAX_STATE_BLOB_SIZE);

        const int8_t portIndex = bsecPortIndex(nameSpace);
        const uint32_t sensorId = portIndex >= 0 ? bmeUniqueIds[portIndex] : 0U;
        BsecRtcSlot *const rtcSlot = bsecRtcSlotFor(nameSpace);
        if (rtcSlot != nullptr)
        {
            rtcSlot->record = record;
            rtcSlot->sensorId = sensorId;
            rtcSlot->secondsSinceNvsSave += SAMPLE_INTERVAL_SECONDS;
            if (rtcSlot->nvsUpToDateOnce && rtcSlot->secondsSinceNvsSave < BSEC_NVS_SAVE_PERIOD_S)
            {
                SENNSE_DEBUG_PRINTF("[%s][RTC] State kept in RTC; NVS write in %lu s\n", label,
                                    static_cast<unsigned long>(BSEC_NVS_SAVE_PERIOD_S - rtcSlot->secondsSinceNvsSave));
                return;
            }
        }

        Preferences statePrefs;
        if (!statePrefs.begin(nameSpace, false))
        {
            Serial.printf("[%s][NVS] SAVE failed BSEC=getState OK BSEC=%d NVS=OPEN_FAILED namespace=%s bytes=%u; previous record preserved\n",
                          label, apiStatus, nameSpace,
                          static_cast<unsigned int>(BSEC_MAX_STATE_BLOB_SIZE));
            return;
        }
        const size_t written = statePrefs.putBytes(BSEC_NVS_STATE_KEY, &record, sizeof(record));
        statePrefs.putULong64(BSEC_NVS_CLOCK_KEY, bsecClock64Ms());
        if (sensorId != 0U)
            statePrefs.putUInt(BSEC_NVS_SENSOR_ID_KEY, sensorId);
        else if (statePrefs.isKey(BSEC_NVS_SENSOR_ID_KEY))
            statePrefs.remove(BSEC_NVS_SENSOR_ID_KEY);
        statePrefs.end();
        if (written != sizeof(record))
        {
            Serial.printf("[%s][NVS] SAVE failed BSEC=getState OK BSEC=%d NVS=WRITE_FAILED bytes=%u/%u; previous record preserved when NVS write is atomic\n",
                          label, apiStatus, static_cast<unsigned int>(written),
                          static_cast<unsigned int>(sizeof(record)));
            return;
        }
        if (rtcSlot != nullptr)
        {
            rtcSlot->secondsSinceNvsSave = 0U;
            rtcSlot->nvsUpToDateOnce = true;
        }
        Serial.printf("[%s][NVS] State saved to NVS (next write in about %lu h)\n", label,
                      static_cast<unsigned long>(BSEC_NVS_SAVE_PERIOD_S / 3600U));

        SENNSE_DEBUG_PRINTF("[%s][NVS] State saved bytes=%u record=%u addr=0x%02X BSEC=%u.%u.%u.%u configCRC=%08lX stateCRC=%08lX\n",
                            label, static_cast<unsigned int>(BSEC_MAX_STATE_BLOB_SIZE),
                            static_cast<unsigned int>(sizeof(record)), address,
                            record.algorithmMajor, record.algorithmMinor,
                            record.algorithmMajorBugfix, record.algorithmMinorBugfix,
                            static_cast<unsigned long>(record.configurationCrc),
                            static_cast<unsigned long>(record.stateCrc));
    };

    if (bme1Initialized)
        saveInstance(bme, bsecState, bsecStateDirty1, BME68X_I2C_ADDR_LOW,
                     BSEC_NVS_INTERNAL_NAMESPACE, "BSEC-INTERNAL");

    if (bme0Initialized && bme0 != nullptr)
        saveInstance(*bme0, bsecState0, bsecStateDirty0, BME68X_I2C_ADDR_LOW,
                     BSEC_NVS_E0_NAMESPACE, "BSEC-E0");

    if (bme2Initialized && bme2 != nullptr)
        saveInstance(*bme2, bsecState2, bsecStateDirty2, BME68X_I2C_ADDR_HIGH,
                     BSEC_NVS_E1_NAMESPACE, "BSEC-E1");
}

enum class BsecStateLoadResult : uint8_t
{
    NO_STATE,
    INVALID_RECORD,
    RESTORED,
    BSEC_REJECTED
};

/** @brief True when a stored sensor ID (0 = not recorded) allows the state for @p sensorId. */
static bool bsecSensorIdMatches(uint32_t storedId, uint32_t sensorId)
{
    return storedId == 0U || sensorId == 0U || storedId == sensorId;
}

static BsecStateLoadResult loadBsecState(Bsec2 &sensor, uint8_t address,
                                         const char *nameSpace, const char *label,
                                         uint32_t sensorId)
{
    BsecRtcSlot *const rtcSlot = bsecRtcSlotFor(nameSpace);
    if (rtcSlot != nullptr && bsecRtcCacheUsable())
    {
        const char *rtcReason = nullptr;
        if (bsecStateRecordMatches(rtcSlot->record, sensor, address, &rtcReason) &&
            bsecSensorIdMatches(rtcSlot->sensorId, sensorId))
        {
            if (sensor.setState(rtcSlot->record.state) && sensor.status == BSEC_OK)
            {
                Serial.printf("[%s] State restored from RTC\n", label);
                return BsecStateLoadResult::RESTORED;
            }
            Serial.printf("[%s][RTC] setState FAILED BSEC=%d; trying the NVS copy\n", label, sensor.status);
        }
    }
    if (rtcSlot != nullptr)
    {
        // The NVS copy is the reference from here on.
        rtcSlot->secondsSinceNvsSave = 0U;
        rtcSlot->nvsUpToDateOnce = false;
    }

    Preferences statePrefs;
    nvs_handle_t nvsHandle;
    const esp_err_t openStatus = nvs_open(nameSpace, NVS_READONLY, &nvsHandle);
    if (openStatus == ESP_ERR_NVS_NOT_FOUND)
    {
        SENNSE_DEBUG_PRINTF("[%s][NVS] No saved state in namespace %s; using fresh BSEC2 state\n",
                            label, nameSpace);
        return BsecStateLoadResult::NO_STATE;
    }
    if (openStatus != ESP_OK)
    {
        Serial.printf("[%s][NVS] LOAD failed BSEC=NOT_CALLED NVS=OPEN_FAILED namespace=%s error=%s(0x%X); using fresh BSEC2 state\n",
                      label, nameSpace, esp_err_to_name(openStatus),
                      static_cast<unsigned int>(openStatus));
        return BsecStateLoadResult::NO_STATE;
    }
    nvs_close(nvsHandle);
    if (!statePrefs.begin(nameSpace, true))
    {
        Serial.printf("[%s][NVS] LOAD failed BSEC=NOT_CALLED NVS=PREFERENCES_OPEN_FAILED namespace=%s; using fresh BSEC2 state\n",
                      label, nameSpace);
        return BsecStateLoadResult::NO_STATE;
    }

    const size_t storedSize = statePrefs.getBytesLength(BSEC_NVS_STATE_KEY);
    if (storedSize == 0U)
    {
        statePrefs.end();
        SENNSE_DEBUG_PRINTF("[%s][NVS] No saved state key in namespace %s; using fresh BSEC2 state\n",
                            label, nameSpace);
        return BsecStateLoadResult::NO_STATE;
    }
    if (storedSize != sizeof(BsecNvsStateRecord))
    {
        statePrefs.end();
        Serial.printf("[%s][NVS] LOAD rejected BSEC=NOT_CALLED NVS=INVALID reason=RECORD_SIZE stored=%u expected=%u; using fresh BSEC2 state\n",
                      label, static_cast<unsigned int>(storedSize),
                      static_cast<unsigned int>(sizeof(BsecNvsStateRecord)));
        return BsecStateLoadResult::INVALID_RECORD;
    }

    BsecNvsStateRecord record{};
    const size_t readSize = statePrefs.getBytes(BSEC_NVS_STATE_KEY, &record, sizeof(record));
    // 0 for records saved before the clock was stored (27/11/2026).
    const uint64_t savedClockMs = statePrefs.getULong64(BSEC_NVS_CLOCK_KEY, 0U);
    // 0 for records saved before record v2 (no sensor ID).
    const uint32_t storedSensorId = statePrefs.getUInt(BSEC_NVS_SENSOR_ID_KEY, 0U);
    statePrefs.end();
    if (!bsecSensorIdMatches(storedSensorId, sensorId))
    {
        Serial.printf("[%s][NVS] LOAD rejected: state saved by BME688 %08lX, sensor on the port is %08lX; using fresh BSEC2 state\n",
                      label, static_cast<unsigned long>(storedSensorId),
                      static_cast<unsigned long>(sensorId));
        return BsecStateLoadResult::INVALID_RECORD;
    }
    if (savedClockMs > BSEC_CLOCK_MAX_MS)
    {
        Serial.printf("[%s][NVS] LOAD rejected: saved BSEC clock %llu s is not plausible; using fresh BSEC2 state\n",
                      label, static_cast<unsigned long long>(savedClockMs / 1000ULL));
        return BsecStateLoadResult::INVALID_RECORD;
    }
    if (readSize != sizeof(record))
    {
        Serial.printf("[%s][NVS] LOAD rejected BSEC=NOT_CALLED NVS=ERROR reason=READ_SIZE bytes=%u expected=%u; using fresh BSEC2 state\n",
                      label, static_cast<unsigned int>(readSize),
                      static_cast<unsigned int>(sizeof(record)));
        return BsecStateLoadResult::INVALID_RECORD;
    }

    const char *validationReason = nullptr;
    if (!bsecStateRecordMatches(record, sensor, address, &validationReason))
    {
        Serial.printf("[%s][NVS] LOAD rejected BSEC=NOT_CALLED NVS=INVALID reason=%s addr=0x%02X version=%u.%u.%u.%u state=%u/%u configCRC=%08lX stateCRC=%s; using fresh BSEC2 state\n",
                      label, validationReason, record.address,
                      record.algorithmMajor, record.algorithmMinor,
                      record.algorithmMajorBugfix, record.algorithmMinorBugfix,
                      record.stateSize, BSEC_MAX_STATE_BLOB_SIZE,
                      static_cast<unsigned long>(record.configurationCrc),
                      record.stateCrc == bsecCrc32(record.state, BSEC_MAX_STATE_BLOB_SIZE) ? "OK" : "BAD");
        return BsecStateLoadResult::INVALID_RECORD;
    }

    const bool apiOk = sensor.setState(record.state);
    const int8_t apiStatus = sensor.status;
    if (!apiOk || apiStatus != BSEC_OK)
    {
        Serial.printf("[%s][NVS] LOAD failed BSEC=setState FAILED BSEC=%d NVS=VALID bytes=%u reason=STATE_REJECTED; instance reset required\n",
                      label, apiStatus, static_cast<unsigned int>(record.stateSize));
        return BsecStateLoadResult::BSEC_REJECTED;
    }

    if (rtcSlot != nullptr)
        rtcSlot->nvsUpToDateOnce = true;
    bsecResumeClockAfter(savedClockMs);
    Serial.printf("[%s] State restored from NVS (BSEC time resumes at %lu s)\n", label,
                  static_cast<unsigned long>(bsecClock64Ms() / 1000ULL));
    SENNSE_DEBUG_PRINTF("[%s][NVS] State restored bytes=%u addr=0x%02X configCRC=%08lX\n",
                        label, static_cast<unsigned int>(record.stateSize), address,
                        static_cast<unsigned long>(record.configurationCrc));
    return BsecStateLoadResult::RESTORED;
}

static bool initializeFreshBsecState(Bsec2 &sensor, uint8_t address, const char *label)
{
    const bool beginOk = beginBsec(sensor, address);
    const int8_t beginStatus = sensor.status;
    if (!beginOk)
    {
        Serial.printf("[%s][SENSORS] BSEC2 initialization failed status=%d\n", label, beginStatus);
        return false;
    }
    SENNSE_DEBUG_PRINTF("[%s][SENSORS] BSEC2 initialized with fresh state\n", label);

    const bool configOk = sensor.setConfig(bsecConfigBme688Lp33v4d);
    if (!configOk || sensor.status != BSEC_OK)
        Serial.printf("[%s][SENSORS] BSEC2 configuration failed status=%d\n", label, sensor.status);
    else
        SENNSE_DEBUG_PRINTF("[%s][SENSORS] BSEC2 configuration applied\n", label);
    return configOk && sensor.status == BSEC_OK;
}

static bool initializeBsecInstance(Bsec2 &sensor, uint8_t address,
                                   bsecCallback callback, const char *label,
                                   const char *stateNamespace,
                                   bool *sensorAvailable = nullptr)
{
    const bool beginOk = beginBsec(sensor, address);
    if (sensorAvailable != nullptr)
        *sensorAvailable = beginOk;
    const int8_t bmeStatus = sensor.sensor.status;
    const int8_t portIndex = bsecPortIndex(stateNamespace);
    if (portIndex >= 0)
        bmeUniqueIds[portIndex] = 0U;
    if (!beginOk)
    {
        Serial.printf("[SENSORS][%s] BME688 initialization failed addr=0x%02X BME68x=%d BSEC=%d\n",
                      label, address, bmeStatus, sensor.status);
        return false;
    }
    // Unique ID (register 0x83, not in the public datasheet). Logged after a
    // cold boot and whenever it differs from the sensor seen before on the port.
    const uint32_t sensorId = sensor.sensor.getUniqueId();
    if (portIndex >= 0)
    {
        const uint32_t previousId = bsecRtcCacheUsable() ? bsecRtcSlots[portIndex].sensorId : 0U;
        bmeUniqueIds[portIndex] = sensorId;
        if (previousId != sensorId)
            Serial.printf("[SENSORS][%s] BME688 unique ID %08lX\n", label,
                          static_cast<unsigned long>(sensorId));
    }
    SENNSE_DEBUG_PRINTF("[SENSORS][%s] BME688 initialized addr=0x%02X BSEC=%d version=%u.%u.%u.%u\n",
                        label, address, sensor.status, sensor.version.major, sensor.version.minor,
                        sensor.version.major_bugfix, sensor.version.minor_bugfix);

    const bool configOk = sensor.setConfig(bsecConfigBme688Lp33v4d);
    if (!configOk || sensor.status != BSEC_OK)
    {
        Serial.printf("[SENSORS][%s] BSEC2 configuration failed status=%d\n", label, sensor.status);
        return false;
    }
    SENNSE_DEBUG_PRINTF("[SENSORS][%s] BSEC2 configuration applied\n", label);

    const BsecStateLoadResult stateLoad = loadBsecState(sensor, address, stateNamespace, label, sensorId);
    if (stateLoad == BsecStateLoadResult::BSEC_REJECTED &&
        !initializeFreshBsecState(sensor, address, label))
    {
        Serial.printf("[%s][NVS] LOAD fallback failed; this BSEC2 instance is unavailable\n", label);
        return false;
    }

    sensor.attachCallback(callback);
    bsecSensor outputs[] = {
        BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE,
        BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY,
        BSEC_OUTPUT_RAW_PRESSURE,
        BSEC_OUTPUT_CO2_EQUIVALENT,
        BSEC_OUTPUT_STABILIZATION_STATUS,
    };
    const bool subscriptionCallOk = sensor.updateSubscription(
        outputs, static_cast<uint8_t>(sizeof(outputs) / sizeof(outputs[0])), BSEC_SAMPLE_RATE_ULP);
    const bool subscriptionOk = subscriptionCallOk && sensor.status == BSEC_OK;
    if (!subscriptionOk)
        Serial.printf("[SENSORS][%s] BSEC2 low-power subscription failed call=%s status=%d\n",
                      label, subscriptionCallOk ? "OK" : "FAILED", sensor.status);
    else
        SENNSE_DEBUG_PRINTF("[SENSORS][%s] BSEC2 low-power subscription active\n", label);
    return subscriptionOk;
}

static bool ensureExternalBsecInstance(bool isE0)
{
    Bsec2 *&sensor = isE0 ? bme0 : bme2;
    BsecInstanceMemory *&memory = isE0 ? bsecMemory0 : bsecMemory2;
    if (sensor != nullptr && memory != nullptr)
        return true;

    memory = new (std::nothrow) BsecInstanceMemory{};
    if (memory == nullptr)
    {
        Serial.printf("[BSEC][%s] Instance memory allocation failed\n", isE0 ? "E0" : "E1");
        return false;
    }
    sensor = new (std::nothrow) Bsec2();
    if (sensor == nullptr)
    {
        delete memory;
        memory = nullptr;
        Serial.printf("[BSEC][%s] Bsec2 object allocation failed\n", isE0 ? "E0" : "E1");
        return false;
    }
    sensor->allocateMemory(memory->bytes);
    return true;
}

static bool isValidBsecSample(const BmeOutputSample &sample, int64_t windowStartNs,
                              int64_t nowNs)
{
    const bool allMeasurementOutputsFresh = sample.hasTemperature && sample.hasHumidity &&
                                            sample.hasPressure && sample.hasCo2Equivalent &&
                                            sample.timestampNs >= windowStartNs &&
                                            sample.timestampNs <= nowNs;
    const bool measurementsPlausible =
        isfinite(sample.temperature) && sample.temperature >= -40.0f && sample.temperature <= 85.0f &&
        isfinite(sample.humidity) && sample.humidity >= 0.0f && sample.humidity <= 100.0f &&
        isfinite(sample.pressureHpa) && sample.pressureHpa >= 300.0f && sample.pressureHpa <= 1100.0f &&
        isfinite(sample.co2Equivalent) && sample.co2Equivalent >= 0.0f;
    return allMeasurementOutputsFresh && measurementsPlausible;
}

static bool acquireBsecSample(Bsec2 &sensor, BmeOutputSample &sample,
                              const char *slotLabel)
{
    // A ULP measurement is requested at the first run() after wake-up; the
    // heater profile takes a few seconds.
    constexpr uint32_t ACQUISITION_TIMEOUT_MS = 15000U;
    sample = {};
    outputWindowStartNs = bsecTimeNs(sensor);
    outputCollectionActive = true;
    const uint32_t start = millis();
    bool valid = false;
    bool runErrorLogged = false;

    while (!valid && millis() - start < ACQUISITION_TIMEOUT_MS)
    {
        if (!sensor.run() && !runErrorLogged)
        {
            Serial.printf("[SENSORS][%s] BSEC run failed status=%d\n", slotLabel, sensor.status);
            runErrorLogged = true;
        }
        valid = isValidBsecSample(sample, outputWindowStartNs, bsecTimeNs(sensor));
        if (!valid)
        {
            const uint32_t elapsed = millis() - start;
            const uint32_t remaining = elapsed < ACQUISITION_TIMEOUT_MS
                                           ? ACQUISITION_TIMEOUT_MS - elapsed
                                           : 0U;
            if (remaining > 0U)
                delay(remaining < 25U ? remaining : 25U);
        }
    }
    outputCollectionActive = false;
    // Calibration progress: CO2eq accuracy goes from 0 (uncalibrated) to 3.
    Serial.printf("[SENSORS][%s] BSEC: CO2eq accuracy %u/3 | stabilization %.0f | status %d | time %lu s\n",
                  slotLabel, sample.co2Accuracy, sample.stabilization, sensor.status,
                  static_cast<unsigned long>(bsecTimeNs(sensor) / INT64_C(1000000000)));

    if (!valid)
    {
        Serial.printf("[SENSORS][%s] No complete valid BSEC output within %lu ms\n",
                      slotLabel, static_cast<unsigned long>(ACQUISITION_TIMEOUT_MS));
#ifdef SENNSE_DEBUG_LOGS
        logBsecSampleRejection(slotLabel, sample, bsecTimeNs(sensor), millis());
#endif
    }
    else
    {
#ifdef SENNSE_DEBUG_LOGS
        printBsecSample(slotLabel, sample);
#endif
    }
    return valid;
}

static void copyBsecSampleToChannel(const BmeOutputSample &sample,
                                   SensorChannelData &channel)
{
    channel.temperature = sample.temperature;
    channel.humidity = sample.humidity;
    channel.pressure = sample.pressureHpa;
    channel.co2Equivalent = sample.co2Equivalent;
    channel.dewPoint = calculateDewPoint(channel.temperature, channel.humidity);
    channel.co2Accuracy = sample.co2Accuracy > 3U ? 3U : sample.co2Accuracy;
    // Stabilization status output: 1 when the sensor has stabilized.
    channel.bsecStabilized = sample.hasStabilization && isfinite(sample.stabilization) &&
                             sample.stabilization >= 0.5f;
}

static bool readExternalBrightness(const char *slotLabel, uint8_t address, float &brightness)
{
    BoardI2C::ExternalOpt3004Access access;
    if (!access.begin(true, address))
        return false;
    uint8_t probeResult = BoardI2C::ADDRESS_BLOCKED_RESULT;
    const bool ok = access.probe(probeResult) &&
                    externalAmbientLight.readLuxExternal(access, brightness, 1500U) &&
                    isfinite(brightness);
    if (!ok)
        access.revoke();
    if (!ok)
        Serial.printf("[SENSORS][%s] OPT3004 measurement failed or power state unconfirmed\n", slotLabel);
    return ok;
}

static bool acquireExternalSlot(bool enabled, ExternalSensorPorts::Port port,
                                SensorChannelData &channel, bool isE0)
{
    channel.configured = enabled;
    if (!enabled)
        return true;

    const char *slotLabel = isE0 ? "E0" : "E1";
    const uint8_t bmeAddress = isE0 ? BME68X_I2C_ADDR_LOW : BME68X_I2C_ADDR_HIGH;
    const uint8_t optAddress = isE0 ? OPT3004_E0_ADDRESS : OPT3004_E1_ADDRESS;
    Bsec2 *sensor = nullptr;
    BmeOutputSample *sample = isE0 ? &bmeOutput0 : &bmeOutput2;
    bool &initialized = isE0 ? bme0Initialized : bme2Initialized;
    bool &stateDirty = isE0 ? bsecStateDirty0 : bsecStateDirty2;
    const bsecCallback callback = isE0 ? bsecCallback0 : bsecCallback2;
    const char *stateNamespace = isE0 ? BSEC_NVS_E0_NAMESPACE : BSEC_NVS_E1_NAMESPACE;

    if (!ExternalSensorPorts::select(port))
    {
        Serial.printf("[SENSORS][%s] Power selection failed; see power-domain error details\n",
                      slotLabel);
        const bool cleanupOk = ExternalSensorPorts::off(isE0 ? "E0 cleanup" : "E1 cleanup");
        if (!cleanupOk)
            Serial.printf("[SENSORS][%s] Sensor power-down could not be confirmed\n", slotLabel);
        return cleanupOk;
    }
    Serial.printf("[SENSORS][%s] Starting isolated acquisition BME=0x%02X OPT=0x%02X\n",
                  slotLabel, bmeAddress, optAddress);

    bool bmePresent = false;
    bool bmeReady = false;
    if (ensureExternalBsecInstance(isE0))
    {
        sensor = isE0 ? bme0 : bme2;
        initialized = initializeBsecInstance(*sensor, bmeAddress, callback,
                                             isE0 ? "BSEC-E0" : "BSEC-E1",
                                             stateNamespace, &bmePresent);
        bmeReady = initialized;
        channel.bmeAvailable = bmePresent;
        if (bmeReady)
        {
            channel.bmeValid = acquireBsecSample(*sensor, *sample, slotLabel);
            if (channel.bmeValid)
            {
                stateDirty = true;
                copyBsecSampleToChannel(*sample, channel);
            }
        }
        else
        {
            Serial.printf("[SENSORS][%s] BME688 BSEC initialization unavailable\n", slotLabel);
        }
    }
    else
    {
        initialized = false;
    }

    externalAmbientLightInitialized = initializeExternalAmbientLight(slotLabel, optAddress);
    channel.lightAvailable = externalAmbientLightInitialized;
    if (channel.lightAvailable)
        channel.lightValid = readExternalBrightness(slotLabel, optAddress, channel.brightness);

    if (isE0)
        Serial.printf("[SENSORS][E0] Probe summary: BME688=%s OPT3004=%s\n",
                      channel.bmeAvailable ? "OK" : "KO",
                      channel.lightAvailable ? "OK" : "KO");

    channel.present = bmePresent || channel.lightAvailable;
    SENNSE_DEBUG_PRINTF("[SENSORS][%s] configured=1 present=%u bmeAvailable=%u bmeValid=%u lightAvailable=%u lightValid=%u\n",
                        slotLabel, channel.present ? 1U : 0U, channel.bmeAvailable ? 1U : 0U,
                        channel.bmeValid ? 1U : 0U, channel.lightAvailable ? 1U : 0U,
                        channel.lightValid ? 1U : 0U);
    const bool cleanupOk = ExternalSensorPorts::off(isE0 ? "E0 cleanup" : "E1 cleanup");
    if (!cleanupOk)
        Serial.printf("[SENSORS][%s] Sensor power-down could not be confirmed\n", slotLabel);
    return cleanupOk;
}

PortalPowerStatus readPortalPowerStatus()
{
    // Read-only: neither driver needs begin() for these registers.
    PortalPowerStatus status;
    FuelGaugeReading gauge;
    if (fuelGauge.read(gauge) && gauge.valid && gauge.voltage > 2.0f)
    {
        float soc = NAN;
        status.batteryValid = normalizeBatterySoc(gauge.stateOfCharge, soc);
        status.stateOfChargePercent = soc;
        status.voltage = gauge.voltage;
    }
    ChargerReading charger_;
    if (charger.read(charger_, false) && charger_.valid)
    {
        status.chargerValid = true;
        status.externalPower = charger_.inputPowerGood;
        status.charging = charger_.chargeState == static_cast<uint8_t>(BQ25186::ChargeStatus::ConstantCurrent) ||
                          charger_.chargeState == static_cast<uint8_t>(BQ25186::ChargeStatus::ConstantVoltage);
    }
    return status;
}

void sensorSetup()
{
    // RTC memory survives a software restart (OTA, portal, crash), but a new
    // image may place its variables elsewhere: trust it only after a
    // deep-sleep wake-up. (The BSEC state slots have their own check.)
    if (!bsecRtcCacheUsable())
    {
        bsecClockOffsetMs = 0ULL - bsecRtcMs(); // BSEC clock restarts at 0 (see bsecClockMs())
        chargeRestartDone = false;
        lastChargeRestartMs = 0U;
        for (SensorModuleInfo &info : moduleInfo)
            info = SensorModuleInfo{};
    }
    sensorsInitializationOk = true;
    ambientLightInitialized = false;
    externalAmbientLightInitialized = false;
    bme1Initialized = false;
    bme0Initialized = false;
    bme2Initialized = false;
    bsecStateDirty1 = false;
    bsecStateDirty0 = false;
    bsecStateDirty2 = false;

    bme.allocateMemory(bsecMemory1);
    if (!fuelGauge.begin())
    {
        sensorsInitializationOk = false;
        Serial.println("[POWER] Fuel gauge: FAILED");
    }
    // 4.20 V, 300 mA fast charge for two MOTOMA LCR18650 cells (2900 mAh each)
    // in parallel: about 0.05C per cell. 100 mA could not keep up with the
    // board's load. The BQ25186 input limit (500 mA, chip default) is shared
    // with the load.
    if (!charger.begin(4200U, 300U))
    {
        sensorsInitializationOk = false;
        Serial.println("[POWER] Charger: FAILED");
    }
    else
    {
        configureChargerSafetyTimer();
    }
    updatePowerReadings();
    Serial.printf("[SENSORS] External sensors: %s\n",
                  deviceConfig.externalSensorsEnabled ? "enabled; probing E0 then E1 sequentially" : "disabled");
}

Data sensorRead()
{
    Data data{};
    data.internal.configured = true;
    data.e0.configured = deviceConfig.externalSensorsEnabled;
    data.e1.configured = deviceConfig.externalSensorsEnabled;
    bsecStateDirty1 = false;
    bsecStateDirty0 = false;
    bsecStateDirty2 = false;

    // INTERNAL is always acquired first. Its rail must be explicitly confirmed
    // OFF before an external slot can be selected.
    bool internalOffConfirmed = false;
    PHASE_BEGIN(SensorInternal);
    if (!ExternalSensorPorts::select(ExternalSensorPorts::Port::INTERNAL))
    {
        Serial.println("[SENSORS][INTERNAL] Power selection failed");
    }
    else
    {
        bool internalBmePresent = false;
        bme1Initialized = initializeBsecInstance(bme, BME68X_I2C_ADDR_LOW,
                                                 bsecCallback1, "BSEC-INTERNAL",
                                                 BSEC_NVS_INTERNAL_NAMESPACE,
                                                 &internalBmePresent);
        data.internal.bmeAvailable = internalBmePresent;
        if (bme1Initialized)
        {
            data.internal.bmeValid = acquireBsecSample(bme, bmeOutput1, "INTERNAL");
            if (data.internal.bmeValid)
            {
                bsecStateDirty1 = true;
                copyBsecSampleToChannel(bmeOutput1, data.internal);
            }
        }

        ambientLightInitialized = ambientLight.begin();
        data.internal.lightAvailable = ambientLightInitialized;
        if (ambientLightInitialized)
        {
            float internalLux = 0.0f;
            if (ambientLight.readLux(internalLux) && isfinite(internalLux))
            {
                data.internal.brightness = internalLux;
                data.internal.lightValid = true;
            }
            else
            {
                Serial.println("[SENSORS][INTERNAL] OPT3004 measurement failed");
            }
        }
        data.internal.present = internalBmePresent || data.internal.lightAvailable;
        SENNSE_DEBUG_PRINTF("[SENSORS][INTERNAL] configured=1 present=%u bmeAvailable=%u bmeValid=%u lightAvailable=%u lightValid=%u\n",
                            data.internal.present ? 1U : 0U, data.internal.bmeAvailable ? 1U : 0U,
                            data.internal.bmeValid ? 1U : 0U, data.internal.lightAvailable ? 1U : 0U,
                            data.internal.lightValid ? 1U : 0U);
    }

    Serial.println("[SENSORS][INTERNAL] Acquisition complete; powering INTERNAL OFF");
    internalOffConfirmed = BoardPower::set(BoardPower::Domain::SENSOR_INTERNAL, false) &&
                           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_INTERNAL);
    PHASE_END(SensorInternal);
    if (!internalOffConfirmed)
        Serial.println("[SENSORS][INTERNAL] Sensor power-down could not be confirmed");

    if (deviceConfig.externalSensorsEnabled)
    {
        if (!internalOffConfirmed)
        {
            Serial.println("[SENSORS][EXTERNAL] Acquisition skipped: INTERNAL power-off failed");
        }
        else
        {
            const bool railsOffBeforeLed = ExternalSensorPorts::off() &&
                                           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_INTERNAL) &&
                                           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_0) &&
                                           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_1);
            bool ledOffConfirmed = false;
            if (railsOffBeforeLed)
            {
                ledOffConfirmed = !BoardPower::isEnabled(BoardPower::Domain::LED) ||
                                  (StatusLed::set(StatusLed::Color::OFF) &&
                                   !BoardPower::isEnabled(BoardPower::Domain::LED));
            }

            if (!railsOffBeforeLed)
            {
                Serial.println("[SENSORS][EXTERNAL] Acquisition skipped: sensor rails OFF could not be confirmed");
            }
            else if (!ledOffConfirmed)
            {
                Serial.println("[SENSORS][EXTERNAL] Acquisition skipped: LED domain OFF failed");
            }
            else
            {
                Serial.println("[SENSORS][EXTERNAL] LED domain OFF");
                PHASE_BEGIN(SensorExternal0);
                const bool e0CleanupOk = acquireExternalSlot(
                    true, ExternalSensorPorts::Port::E0, data.e0, true);
                PHASE_END(SensorExternal0);
                const bool e0OffConfirmed = e0CleanupOk &&
                                            !BoardPower::isEnabled(BoardPower::Domain::SENSOR_INTERNAL) &&
                                            !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_0) &&
                                            !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_1) &&
                                            !BoardPower::isEnabled(BoardPower::Domain::LED);
                if (!e0OffConfirmed)
                {
                    Serial.println("[SENSORS][E1] Acquisition skipped: E0 power-off failed");
                }
                else
                {
                    PHASE_BEGIN(SensorExternal1);
                    acquireExternalSlot(true, ExternalSensorPorts::Port::E1, data.e1, false);
                    PHASE_END(SensorExternal1);
                }
            }
        }
    }

    // Make a final best-effort shutdown for every return/error path. The
    // helper never enables more than one sensor domain at a time.
    if (!ExternalSensorPorts::off())
        Serial.println("[SENSORS] Final sensor power-down could not be confirmed");

    const SensorChannelData *validChannels[3] = {
        &data.internal, &data.e0, &data.e1
    };
    float temperatureSum = 0.0f;
    float humiditySum = 0.0f;
    float pressureSum = 0.0f;
    float co2Sum = 0.0f;
    uint8_t validBmeCount = 0U;
    const char *validSlotNames[3] = {"INTERNAL", "E0", "E1"};
    Serial.print("[SENSORS] Valid BME slots:");
    for (uint8_t i = 0U; i < 3U; ++i)
    {
        if (!validChannels[i]->bmeValid)
            continue;
        temperatureSum += validChannels[i]->temperature;
        humiditySum += validChannels[i]->humidity;
        pressureSum += validChannels[i]->pressure;
        co2Sum += validChannels[i]->co2Equivalent;
        ++validBmeCount;
        Serial.printf(" %s", validSlotNames[i]);
    }
    if (validBmeCount == 0U)
        Serial.print(" NONE");
    Serial.println();

    data.environmentalValid = validBmeCount > 0U;
    if (data.environmentalValid)
    {
        const float count = static_cast<float>(validBmeCount);
        data.temperature = temperatureSum / count;
        data.humidity = humiditySum / count;
        data.pressure = pressureSum / count;
        data.co2Equivalent = co2Sum / count;
        data.dewPoint = calculateDewPoint(data.temperature, data.humidity);
    }
    else
    {
        Serial.println("[SENSORS] Measurement: FAILED (no valid BME slot)");
        checkBmeStatus();
    }
    updateBrightnessAverage(data);
    if (data.brightnessValid)
        Serial.printf("[SENSORS] Brightness: %.1f lux (average of valid light sensors)\n", data.brightness);
    else
        Serial.println("[SENSORS] Brightness: no valid light sensor");

    // Modules for the sensorModules attribute: a sensor that answered once
    // since the restart stays listed, marked not responding when it stops.
    const SensorChannelData *portChannels[3] = {&data.internal, &data.e0, &data.e1};
    for (uint8_t i = 0U; i < 3U; ++i)
    {
        SensorModuleInfo &info = moduleInfo[i];
        info.bme688Responding = portChannels[i]->bmeAvailable;
        info.opt3004Responding = portChannels[i]->lightAvailable;
        if (info.bme688Responding)
        {
            info.bme688Seen = true;
            if (bmeUniqueIds[i] != 0U)
                info.bme688Id = bmeUniqueIds[i];
        }
        if (info.opt3004Responding)
            info.opt3004Seen = true;
    }

    if (data.environmentalValid)
        compensateFuelGaugeTemperature(data.temperature);
    updatePowerReadings();
    float normalizedSoc = NAN;
    data.fuelGaugeValid = latestFuelGauge.valid;
    data.batteryPresent = latestBatteryPresent;
    // Without a cell the gauge measures the charger output: voltage, SOC and
    // rate describe no battery and are sent as 0.
    const bool cellReading = data.fuelGaugeValid && data.batteryPresent;
    data.batterySocValid = cellReading &&
                           normalizeBatterySoc(latestFuelGauge.stateOfCharge, normalizedSoc);
    data.batteryVoltage = cellReading ? latestFuelGauge.voltage : NAN;
    data.batteryStateOfCharge = data.batterySocValid ? normalizedSoc : NAN;
    data.batteryRatePercentPerHour = cellReading ? latestFuelGauge.ratePercentPerHour : NAN;
    data.chargerValid = latestCharger.valid;
    if (data.chargerValid)
    {
        data.chargerState = latestCharger.chargeState;
        data.externalPowerPresent = latestCharger.inputPowerGood;
        data.chargerFault = latestCharger.fault;
    }
    return data;
}

SensorModuleInfo sensorModuleInfo(uint8_t port)
{
    return port < 3U ? moduleInfo[port] : SensorModuleInfo{};
}

uint32_t bsecConfigCrc32()
{
    return bsecCrc32(bsecConfigBme688Lp33v4d, sizeof(bsecConfigBme688Lp33v4d));
}

const char *bsecVersionText()
{
    // The library version is read by begin(), which runs every cycle on the
    // internal sensor before any attribute is published.
    static char text[48];
    snprintf(text, sizeof(text), "%u.%u.%u.%u/bme688_sel_33v_300s_4d",
             bme.version.major, bme.version.minor,
             bme.version.major_bugfix, bme.version.minor_bugfix);
    return text;
}
