#ifndef SENNSE_LOGGING_H
#define SENNSE_LOGGING_H

#include <Arduino.h>

#if defined(SENNSE_DEBUG_LOGS)
#define SENNSE_DEBUG_PRINT(...) Serial.print(__VA_ARGS__)
#define SENNSE_DEBUG_PRINTF(...) Serial.printf(__VA_ARGS__)
#define SENNSE_DEBUG_PRINTLN(...) Serial.println(__VA_ARGS__)
#else
#define SENNSE_DEBUG_PRINT(...) do { } while (0)
#define SENNSE_DEBUG_PRINTF(...) do { } while (0)
#define SENNSE_DEBUG_PRINTLN(...) do { } while (0)
#endif

#endif // SENNSE_LOGGING_H
