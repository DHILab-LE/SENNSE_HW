#include "sd_log.h"

#include <Arduino.h>
#include <SD.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "logging.h"
#include "phase_timing.h"
#include "sd_card.h"
#include "config.h"
#include "data_buffer.h"
#include "telemetry_record.h"

namespace SdLog
{
namespace
{
constexpr const char *LOG_DIRECTORY = "/sennse";
// Record v2 goes to new monthly files, so a file never mixes headers.
// records_*.csv (v1, written up to 0.0.19) are kept and pruned like the others.
constexpr const char *RECORDS_PREFIX = "records2_";
constexpr const char *RECORDS_V1_PREFIX = "records_";
constexpr const char *DELIVERY_PREFIX = "delivery_";
constexpr const char *UNDATED = "undated";

constexpr uint8_t PRUNE_START_PERCENT = 90U;
constexpr uint8_t PRUNE_TARGET_PERCENT = 85U;
constexpr uint8_t PRUNE_MAX_MONTHS_PER_SESSION = 24U;

// Earliest clock value accepted as a real date (2020-01-01).
constexpr time_t MIN_VALID_TIME = 1577836800;

constexpr const char RECORDS_HEADER[] =
    "sequence,timestamp_utc,ts,data_environmentalValid,"
    "data_temperature,data_humidity,data_dew_point,data_pressure,data_co2,"
    "data_brightnessValid,data_brightness,"
    "data_batteryVoltage,data_batteryPresent,data_batterySOC,data_batteryRate,"
    "data_chargerState,data_externalPower,data_chargerFault,"
    "data_sdValid,data_sdPercentage,data_sdUsedKiloBytes,data_sdTotalKiloBytes,"
    "data_recordVersion,ts_source,validity,co2_accuracy,bsec_stabilized,channels,cfg_hash,seq_epoch,"
    "ch_int_temperature,ch_int_humidity,ch_int_pressure,ch_int_co2,ch_int_co2_accuracy,ch_int_brightness,"
    "ch_e0_temperature,ch_e0_humidity,ch_e0_pressure,ch_e0_co2,ch_e0_co2_accuracy,ch_e0_brightness,"
    "ch_e1_temperature,ch_e1_humidity,ch_e1_pressure,ch_e1_co2,ch_e1_co2_accuracy,ch_e1_brightness\r\n";

constexpr const char DELIVERY_HEADER[] =
    "sequence,record_timestamp_utc,record_ts,event,transport,event_timestamp_utc,event_ts\r\n";

enum class Event : uint8_t
{
    Sent,
    Discarded
};

struct DeliveryEvent
{
    uint32_t sequence;
    bool recordTimeValid;
    uint32_t recordTime;
    bool eventTimeValid;
    uint32_t eventTime;
    Event event;
    char transport[10];
};

// A cycle produces at most one event per queued record plus the current one.
constexpr size_t MAX_EVENTS_PER_CYCLE = 16U;
DeliveryEvent pendingEvents[MAX_EVENTS_PER_CYCLE];
size_t pendingCount = 0U;
uint32_t droppedEvents = 0U;

const char *boolText(bool value)
{
    return value ? "true" : "false";
}

/** @brief Writes a scaled integer as a decimal number (e.g. 2153, 2 -> "21.53"). */
void formatScaled(char *out, size_t size, int32_t value, uint8_t decimals)
{
    static const double SCALE[] = {1.0, 10.0, 100.0, 1000.0};
    snprintf(out, size, "%.*f", decimals, static_cast<double>(value) / SCALE[decimals]);
}

/** @brief ISO 8601 UTC time and milliseconds since the epoch; empty fields when invalid. */
void formatTime(bool valid, uint32_t seconds, char *iso, size_t isoSize, char *ms, size_t msSize)
{
    iso[0] = '\0';
    ms[0] = '\0';
    if (!valid)
        return;
    const time_t t = static_cast<time_t>(seconds);
    struct tm utc{};
    gmtime_r(&t, &utc);
    strftime(iso, isoSize, "%Y-%m-%dT%H:%M:%SZ", &utc);
    snprintf(ms, msSize, "%llu", static_cast<unsigned long long>(seconds) * 1000ULL);
}

/** @brief "YYYY-MM" for a valid time, "undated" otherwise. */
void formatMonth(bool valid, uint32_t seconds, char *out, size_t size)
{
    if (!valid)
    {
        snprintf(out, size, "%s", UNDATED);
        return;
    }
    const time_t t = static_cast<time_t>(seconds);
    struct tm utc{};
    gmtime_r(&t, &utc);
    strftime(out, size, "%Y-%m", &utc);
}

void filePath(const char *prefix, const char *month, char *out, size_t size)
{
    snprintf(out, size, "%s/%s%s.csv", LOG_DIRECTORY, prefix, month);
}

bool clockNow(uint32_t &seconds)
{
    const time_t now = time(nullptr);
    if (now < MIN_VALID_TIME)
        return false;
    seconds = static_cast<uint32_t>(now);
    return true;
}

uint8_t usagePercent()
{
    uint64_t total = 0U;
    uint64_t used = 0U;
    if (!sdReadUsage(total, used))
        return 0U;
    return static_cast<uint8_t>((used * 100U) / total);
}

/** @brief Extracts "YYYY-MM" from a log file name; false for other files. */
bool monthOfFile(const char *name, char *month)
{
    const char *base = strrchr(name, '/');
    base = base != nullptr ? base + 1 : name;
    const char *prefixes[] = {RECORDS_PREFIX, RECORDS_V1_PREFIX, DELIVERY_PREFIX};
    for (const char *prefix : prefixes)
    {
        const size_t prefixLength = strlen(prefix);
        if (strncmp(base, prefix, prefixLength) != 0)
            continue;
        const char *m = base + prefixLength;
        // Expect "YYYY-MM.csv".
        if (strlen(m) == 11U && m[4] == '-' && strcmp(m + 7, ".csv") == 0)
        {
            memcpy(month, m, 7U);
            month[7] = '\0';
            return true;
        }
    }
    return false;
}

/**
 * @brief Deletes the oldest month of logs while the card is too full.
 *
 * The most recent month on the card and @p currentMonth are never deleted.
 * Files other than the dated logs (for example records_undated.csv) are kept.
 */
void pruneIfNeeded(const char *currentMonth)
{
    if (usagePercent() < PRUNE_START_PERCENT)
        return;

    for (uint8_t round = 0U; round < PRUNE_MAX_MONTHS_PER_SESSION; ++round)
    {
        if (usagePercent() < PRUNE_TARGET_PERCENT)
            return;

        char oldest[8] = "";
        char newest[8] = "";
        File directory = SD.open(LOG_DIRECTORY);
        if (!directory || !directory.isDirectory())
            return;
        for (File entry = directory.openNextFile(); entry; entry = directory.openNextFile())
        {
            char month[8];
            if (!entry.isDirectory() && monthOfFile(entry.name(), month))
            {
                if (oldest[0] == '\0' || strcmp(month, oldest) < 0)
                    strcpy(oldest, month);
                if (strcmp(month, newest) > 0)
                    strcpy(newest, month);
            }
            entry.close();
        }
        directory.close();

        if (oldest[0] == '\0' || strcmp(oldest, newest) == 0 || strcmp(oldest, currentMonth) == 0)
        {
            Serial.println("[SD][WARNING] Card almost full; no older month left to delete");
            return;
        }

        char path[48];
        filePath(RECORDS_PREFIX, oldest, path, sizeof(path));
        if (SD.exists(path))
            SD.remove(path);
        filePath(RECORDS_V1_PREFIX, oldest, path, sizeof(path));
        if (SD.exists(path))
            SD.remove(path);
        filePath(DELIVERY_PREFIX, oldest, path, sizeof(path));
        if (SD.exists(path))
            SD.remove(path);
        Serial.printf("[SD] Card %u%% full: logs of %s deleted\n",
                      static_cast<unsigned>(usagePercent()), oldest);
    }
}

void addEvent(const Data &data, Event event, const char *transport)
{
    if (!deviceConfig.sdLogEnabled)
        return;
    if (pendingCount >= MAX_EVENTS_PER_CYCLE)
    {
        ++droppedEvents;
        return;
    }
    DeliveryEvent &e = pendingEvents[pendingCount++];
    e.sequence = data.sequence;
    e.recordTimeValid = data.timestampValid;
    e.recordTime = static_cast<uint32_t>(data.timestampMs / 1000ULL);
    e.eventTimeValid = clockNow(e.eventTime);
    e.event = event;
    snprintf(e.transport, sizeof(e.transport), "%s", transport != nullptr ? transport : "");
}
} // namespace

// The board has no card-detect line: a failed mount costs about 0.64 s.
// When the record could not be logged, the delivery log of the same cycle does
// not try the card again (the card is checked again at the next wake-up).
static bool cardMissingThisCycle = false;

bool logRecord(Data &data)
{
    PHASE_SCOPE(SdLog);
    data.sdStatsValid = false;
    data.sdPercentage = 0.0;
    data.sdUsedKiloBytes = 0.0;
    data.sdTotalKiloBytes = 0.0;

    if (!deviceConfig.sdLogEnabled)
    {
        // Disabled in the settings: the card is never powered.
        cardMissingThisCycle = true;
        return false;
    }

    PHASE_BEGIN(SdMount);
    const bool mounted = sdInitOnDemand();
    PHASE_END(SdMount);
    cardMissingThisCycle = !mounted;
    if (!mounted)
    {
#if !defined(SENNSE_BOARD_GEN2) // No microSD slot on the second-generation boards.
        Serial.println("[SD] Card unavailable; record not logged");
#endif
        return false;
    }

    PHASE_BEGIN(SdWrite);

    const uint32_t recordSeconds = static_cast<uint32_t>(data.timestampMs / 1000ULL);
    char month[8];
    formatMonth(data.timestampValid, recordSeconds, month, sizeof(month));

    bool written = sdEnsureDirectory(LOG_DIRECTORY);
    if (written)
    {
        pruneIfNeeded(month);

        // Card usage logged and transmitted with this record.
        uint64_t totalBytes = 0U;
        uint64_t usedBytes = 0U;
        if (sdReadUsage(totalBytes, usedBytes))
        {
            data.sdStatsValid = true;
            data.sdTotalKiloBytes = static_cast<double>(totalBytes) / 1024.0;
            data.sdUsedKiloBytes = static_cast<double>(usedBytes) / 1024.0;
            data.sdPercentage = data.sdUsedKiloBytes * 100.0 / data.sdTotalKiloBytes;
        }

        const TelemetryRecord::Record r =
            TelemetryRecord::fromData(data, TelemetryRecord::Origin::Live);

        using namespace TelemetryRecord;
        const bool hasT = (r.validity & VALID_TEMPERATURE) != 0U;
        const bool hasRh = (r.validity & VALID_HUMIDITY) != 0U;
        const bool hasCo2 = (r.validity & VALID_CO2) != 0U;

        // A field whose validity bit is clear stays empty (never written as 0).
        char iso[24], ts[24];
        char temperature[16] = "", humidity[16] = "", dewPoint[16] = "", pressure[16] = "";
        char co2[8] = "", brightness[16] = "";
        char batteryVoltage[16] = "", soc[16] = "", rate[16] = "", sdPercent[16] = "";
        formatTime(r.timestampValid, r.timestampSeconds, iso, sizeof(iso), ts, sizeof(ts));
        if (hasT)
            formatScaled(temperature, sizeof(temperature), r.temperatureCenti, 2U);
        if (hasRh)
            formatScaled(humidity, sizeof(humidity), r.humidityCenti, 2U);
        if (hasT && hasRh)
            formatScaled(dewPoint, sizeof(dewPoint), r.dewPointCenti, 2U);
        if (r.validity & VALID_PRESSURE)
            formatScaled(pressure, sizeof(pressure), r.pressureDeci, 1U);
        if (hasCo2)
            snprintf(co2, sizeof(co2), "%u", static_cast<unsigned>(r.co2Ppm));
        if (r.brightnessValid)
            formatScaled(brightness, sizeof(brightness), static_cast<int32_t>(r.brightnessDeci), 1U);
        if (r.validity & VALID_BATTERY_VOLTAGE)
            formatScaled(batteryVoltage, sizeof(batteryVoltage), r.batteryMillivolts, 3U);
        if (r.validity & VALID_BATTERY_SOC)
        {
            formatScaled(soc, sizeof(soc), r.stateOfChargeCenti, 2U);
            formatScaled(rate, sizeof(rate), r.chargeRateCenti, 2U);
        }

        char chargerState[8] = "", externalPower[6] = "", chargerFault[6] = "";
        if (r.validity & VALID_CHARGER)
        {
            snprintf(chargerState, sizeof(chargerState), "%u", static_cast<unsigned>(r.chargerState));
            snprintf(externalPower, sizeof(externalPower), "%s", boolText(r.externalPower));
            snprintf(chargerFault, sizeof(chargerFault), "%s", boolText(r.chargerFault));
        }

        const char *batteryPresent = (r.validity & VALID_FUEL_GAUGE) ? boolText(r.batteryPresent) : "";

        char sdUsed[16] = "", sdTotal[16] = "";
        if (r.sdValid)
        {
            formatScaled(sdPercent, sizeof(sdPercent), r.sdPercentCenti, 2U);
            snprintf(sdUsed, sizeof(sdUsed), "%lu", static_cast<unsigned long>(r.sdUsedKiB));
            snprintf(sdTotal, sizeof(sdTotal), "%lu", static_cast<unsigned long>(r.sdTotalKiB));
        }

        char co2Accuracy[4] = "", bsecStabilized[6] = "";
        if (hasCo2)
        {
            snprintf(co2Accuracy, sizeof(co2Accuracy), "%u", static_cast<unsigned>(r.co2Accuracy));
            snprintf(bsecStabilized, sizeof(bsecStabilized), "%s", boolText(r.bsecStabilized));
        }

        // Raw inputs of every average: empty when the channel is absent or invalid.
        char channels[3][160];
        for (uint8_t i = 0U; i < 3U; ++i)
        {
            const ChannelValues &c = r.channel[i];
            char t[16] = "", h[16] = "", p[16] = "", c2[8] = "", acc[4] = "", lux[16] = "";
            if (c.bmeValid)
            {
                formatScaled(t, sizeof(t), c.temperatureCenti, 2U);
                formatScaled(h, sizeof(h), c.humidityCenti, 2U);
                formatScaled(p, sizeof(p), c.pressureDeci, 1U);
                snprintf(c2, sizeof(c2), "%u", static_cast<unsigned>(c.co2Ppm));
                snprintf(acc, sizeof(acc), "%u", static_cast<unsigned>(c.co2Accuracy));
            }
            if (c.lightValid)
                formatScaled(lux, sizeof(lux), static_cast<int32_t>(c.brightnessDeci), 1U);
            snprintf(channels[i], sizeof(channels[i]), "%s,%s,%s,%s,%s,%s", t, h, p, c2, acc, lux);
        }

        // data_environmentalValid is kept for sd_report.py: any of validity bits 0-3.
        const bool environmentalValid =
            (r.validity & (VALID_TEMPERATURE | VALID_HUMIDITY | VALID_PRESSURE | VALID_CO2)) != 0U;

        char line[768];
        const int length = snprintf(
            line, sizeof(line),
            "%lu,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%u,"
            "%s,%u,%s,%s,%u,%04x,%08lx,%s,%s,%s\r\n",
            static_cast<unsigned long>(data.sequence), iso, ts, boolText(environmentalValid),
            temperature, humidity, dewPoint, pressure, co2,
            boolText(r.brightnessValid), brightness,
            batteryVoltage, batteryPresent, soc, rate,
            chargerState, externalPower, chargerFault,
            boolText(r.sdValid), sdPercent, sdUsed, sdTotal,
            static_cast<unsigned>(FORMAT_VERSION),
            timeSourceText(r.timeSource), static_cast<unsigned>(r.validity),
            co2Accuracy, bsecStabilized, static_cast<unsigned>(r.channels),
            static_cast<unsigned>(r.cfgHash), static_cast<unsigned long>(recordSequenceEpoch()),
            channels[0], channels[1], channels[2]);

        char path[48];
        filePath(RECORDS_PREFIX, month, path, sizeof(path));
        written = length > 0 && static_cast<size_t>(length) < sizeof(line) &&
                  sdAppendLine(path, RECORDS_HEADER, line);
        if (written)
            SENNSE_DEBUG_PRINTF("[SD] Record %lu logged to %s\n",
                                static_cast<unsigned long>(data.sequence), path);
    }

    PHASE_END(SdWrite);
    if (!written)
        Serial.printf("[SD][ERROR] Record %lu not logged\n", static_cast<unsigned long>(data.sequence));

    // Unmount: the SPI bus is shared with the LoRa radio.
    PHASE_BEGIN(SdUnmount);
    sdDeinit();
    PHASE_END(SdUnmount);
    return written;
}

void noteSent(const Data &data, const char *transport)
{
    addEvent(data, Event::Sent, transport);
}

void noteDiscarded(const Data &data)
{
    addEvent(data, Event::Discarded, "");
}

void flushDeliveryEvents()
{
    if (pendingCount == 0U && droppedEvents == 0U)
        return;
    PHASE_SCOPE(DeliveryLog);

    if (droppedEvents > 0U)
        Serial.printf("[SD][WARNING] %lu delivery event(s) not logged (cycle limit)\n",
                      static_cast<unsigned long>(droppedEvents));

    if (cardMissingThisCycle)
    {
        SENNSE_DEBUG_PRINTF("[SD] Card unavailable; %u delivery event(s) not logged\n",
                            static_cast<unsigned>(pendingCount));
        pendingCount = 0U;
        droppedEvents = 0U;
        return;
    }

    PHASE_BEGIN(SdMount);
    const bool mounted = sdInitOnDemand() && sdEnsureDirectory(LOG_DIRECTORY);
    PHASE_END(SdMount);
    PHASE_BEGIN(SdWrite);
    size_t written = 0U;
    for (size_t i = 0U; mounted && i < pendingCount; ++i)
    {
        const DeliveryEvent &e = pendingEvents[i];
        char recordIso[24], recordTs[24], eventIso[24], eventTs[24];
        formatTime(e.recordTimeValid, e.recordTime, recordIso, sizeof(recordIso), recordTs, sizeof(recordTs));
        formatTime(e.eventTimeValid, e.eventTime, eventIso, sizeof(eventIso), eventTs, sizeof(eventTs));

        // Filed under the month of the event.
        char month[8];
        if (e.eventTimeValid)
            formatMonth(true, e.eventTime, month, sizeof(month));
        else
            formatMonth(e.recordTimeValid, e.recordTime, month, sizeof(month));

        char line[160];
        const int length = snprintf(line, sizeof(line), "%lu,%s,%s,%s,%s,%s,%s\r\n",
                                    static_cast<unsigned long>(e.sequence), recordIso, recordTs,
                                    e.event == Event::Sent ? "SENT" : "DISCARDED",
                                    e.transport, eventIso, eventTs);
        char path[48];
        filePath(DELIVERY_PREFIX, month, path, sizeof(path));
        if (length > 0 && static_cast<size_t>(length) < sizeof(line) &&
            sdAppendLine(path, DELIVERY_HEADER, line))
            ++written;
    }
    PHASE_END(SdWrite);
    if (written != pendingCount)
        Serial.printf("[SD][ERROR] %u of %u delivery event(s) not logged\n",
                      static_cast<unsigned>(pendingCount - written),
                      static_cast<unsigned>(pendingCount));
    else
        SENNSE_DEBUG_PRINTF("[SD] %u delivery event(s) logged\n", static_cast<unsigned>(written));

    PHASE_BEGIN(SdUnmount);
    if (sdIsMounted())
        sdDeinit();
    PHASE_END(SdUnmount);
    pendingCount = 0U;
    droppedEvents = 0U;
}
} // namespace SdLog
