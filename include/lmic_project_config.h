// LMIC project configuration
// This file is included when ARDUINO_LMIC_PROJECT_CONFIG_H is defined.
// Keep it minimal; most parameters are set from platformio.ini build flags.

#ifndef LMIC_PROJECT_CONFIG_H
#define LMIC_PROJECT_CONFIG_H

// Region and radio
#ifndef CFG_eu868
#define CFG_eu868 1
#endif
#ifndef CFG_sx1276_radio
#define CFG_sx1276_radio 1
#endif

// Optional features
#ifndef DISABLE_PING
#define DISABLE_PING 1
#endif
#ifndef DISABLE_BEACONS
#define DISABLE_BEACONS 1
#endif
#ifndef LMIC_DEBUG_LEVEL
#define LMIC_DEBUG_LEVEL 1
#endif

// Ensure hal_init symbol is mapped if needed
#ifndef hal_init
#define hal_init lmic_hal_init
#endif

#endif // LMIC_PROJECT_CONFIG_H
