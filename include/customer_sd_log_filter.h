#ifndef CUSTOMER_SD_LOG_FILTER_H
#define CUSTOMER_SD_LOG_FILTER_H

#if !defined(SENNSE_DEBUG_LOGS)
#include <string.h>
#include "esp32-hal-log.h"

// Arduino's legacy log_printf output bypasses esp_log_level_set(). Keep all
// framework errors except the expected no-card SD driver chatter.
#undef log_e
#define log_e(format, ...) do { \
    if (strstr(__FILE__, "sd_diskio.cpp") == NULL) \
        log_printf(ARDUHAL_LOG_FORMAT(E, format), ##__VA_ARGS__); \
} while (0)
#endif

#endif // CUSTOMER_SD_LOG_FILTER_H
