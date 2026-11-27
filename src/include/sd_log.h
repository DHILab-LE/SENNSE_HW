#ifndef SD_LOG_H
#define SD_LOG_H

#include <stdint.h>

#include "Data.h"

/**
 * @file sd_log.h
 * @brief Local history on the microSD card.
 *
 * Every acquisition is written to the card, whether or not it is later
 * transmitted. Two append-only CSV files per month are kept in /sennse:
 *
 * - records_YYYY-MM.csv: one line per acquisition, written before any
 *   transmission attempt. The values are those of the telemetry record
 *   (same keys and resolution as ThingsBoard and LoRaWAN). Samples whose
 *   environmental reading is invalid are logged too, with
 *   data_environmentalValid = 0.
 * - delivery_YYYY-MM.csv: one line per delivery event:
 *     SENT       record handed to ThingsBoard (MQTT publish) or to the
 *                LoRaWAN stack (uplink transmitted);
 *     DISCARDED  record removed from the transmission queue because the
 *                queue was full; it is available on the card only.
 *
 * Both files carry the record sequence number, a counter kept in non-volatile
 * memory that increases by one per acquisition. A record that has no SENT
 * line in the delivery files has not reached the server.
 *
 * Records without a valid clock go to records_undated.csv.
 * When the card is at least 90% full, the oldest months are deleted (whole
 * files, never the current month) until usage falls below 85%.
 *
 * See tools/sd/sd_report.py to list delivered and undelivered records.
 */
namespace SdLog
{
/**
 * @brief Logs one acquisition and updates the microSD statistics in @p data.
 *
 * The card usage is read before the line is written, so the statistics
 * logged on the card and transmitted in the telemetry record are the same.
 * When the card is unavailable, data.sdStatsValid is false.
 *
 * @return true when the record was written to the card.
 */
bool logRecord(Data &data);

/** @brief Notes that @p data was delivered over @p transport ("Ethernet", "WiFi", "LoRa"). */
void noteSent(const Data &data, const char *transport);

/** @brief Notes that @p data was removed from the full transmission queue. */
void noteDiscarded(const Data &data);

/**
 * @brief Writes the delivery events noted in this cycle to the card.
 *
 * Call once per cycle, after the transmission attempt. Does nothing when no
 * event was noted.
 */
void flushDeliveryEvents();
} // namespace SdLog

#endif // SD_LOG_H
