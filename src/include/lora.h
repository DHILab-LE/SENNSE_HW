#ifndef LORA_H
#define LORA_H

#include <stdint.h>

#include "telemetry_record.h"

bool loraBegin();
void loraBoostJoinWindow(uint32_t maxMs = 4000);
/**
 * @brief Joins if needed and sends one telemetry record (TelemetryRecord::BINARY_SIZE bytes).
 * @return true when the uplink procedure completed locally (unconfirmed uplink).
 */
bool loraJoinAndSend(const TelemetryRecord::Record &record,
                     uint8_t maxAttempts = 3, uint32_t perAttemptMs = 6000);
void loraEnd();
bool loraIsInitialized();

#endif // LORA_H