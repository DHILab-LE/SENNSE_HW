#ifndef DATA_BUFFER_H
#define DATA_BUFFER_H

#include <stdint.h>

#include "Data.h"
#include "telemetry_record.h"

/**
 * @brief Wake cycles since the last transmission attempt.
 *
 * Incremented once per wake and reset after a transmission attempt. Kept in
 * RTC memory, so it survives deep sleep but not a power cycle.
 */
extern uint32_t cycleTick;

/** @brief Appends @p data to the NVS backlog; the oldest record leaves when full. */
bool bufferCurrentReading(const Data& data);

uint32_t getBufferCount();
void printBufferStatus();

uint32_t sendBufferedReadings(const char* connectionType = "BUFFERED");
/**
 * @brief Publishes the telemetry record of @p data on the open ThingsBoard session.
 * @param transport Value of data_currentConnection ("Ethernet" or "WiFi").
 */
bool sendTelemetryRecord(const Data& data, TelemetryRecord::Origin origin,
                         const char* transport);

/**
 * @brief Returns the next record sequence number and stores the counter.
 *
 * The counter is kept in non-volatile memory and survives deep sleep, reset
 * and power loss. Returns 0 when the counter cannot be stored.
 */
uint32_t nextRecordSequence();

/**
 * @brief Random identifier of the current life of the sequence counter (seqEpoch).
 *
 * Created with the counter and again after a factory reset, which erases it;
 * (nodeId, seqEpoch, sequence) identifies a record uniquely. 0 when it
 * cannot be stored.
 */
uint32_t recordSequenceEpoch();

bool getBufferedReading(uint32_t index, Data& data, int64_t& timestamp);
void removeBufferedReadings(uint32_t removeCount);

#endif // DATA_BUFFER_H
