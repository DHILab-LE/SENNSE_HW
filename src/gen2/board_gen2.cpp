// Board support of the second-generation SENNSE board (build flag SENNSE_BOARD_GEN2).
//
// AZ-Delivery ESP32-WROOM-32 DevKit on a perfboard, mains powered, Wi-Fi only:
// no power domains, charger, fuel gauge, Ethernet, LoRa radio or microSD card.
// This file replaces board_support.cpp, led_controller.cpp, lora.cpp and
// sd_card.cpp, which drive third-generation hardware.
#include <Arduino.h>
#include <Wire.h>

#include "board_support.h"
#include "led_controller.h"
#include "lora.h"
#include "pins.h"
#include "sd_card.h"
#if defined(SENNSE_BOARD_GEN25)
#include "display_st7735.h"
#endif

// ------------------------------------------------------------------ BoardSupport

namespace BoardSupport
{
void chargerIsr() {}

bool takeChargerInterruptPending()
{
    return false;
}

void restoreChargerInterruptPending() {}

bool begin(bool verbose)
{
    pinMode(PIN_LED_GREEN, OUTPUT);
    pinMode(PIN_LED_BLUE, OUTPUT);
    digitalWrite(PIN_LED_GREEN, LOW);
    digitalWrite(PIN_LED_BLUE, LOW);
#if defined(SENNSE_BOARD_GEN25)
    pinMode(PIN_LED_AMBER, OUTPUT);
    digitalWrite(PIN_LED_AMBER, LOW);
    const bool ok = Display::begin(); // No I2C on this board: GPIO22 drives the TFT.
    if (verbose)
        Serial.printf("[BOARD] Board 2.5 | ST7735 TFT: %s\n", ok ? "OK" : "FAILED");
#else
    const bool ok = Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000U);
    if (verbose)
        Serial.printf("[BOARD] Second-generation board | I2C SDA=%u SCL=%u: %s\n", PIN_I2C_SDA, PIN_I2C_SCL,
                      ok ? "OK" : "FAILED");
#endif
    return ok;
}

bool enableInternalSensors()
{
    return true; // Sensors are always powered.
}

void showPowerState(bool, bool, bool, uint8_t) {}

void stopPoeMps() {}

void startPoeMps(uint32_t, uint8_t) {}

bool prepareForDeepSleep()
{
    StatusLed::set(StatusLed::Color::OFF);
#if defined(SENNSE_BOARD_GEN25)
    Display::holdForSleep();
#endif
    return true;
}
} // namespace BoardSupport

// --------------------------------------------------------------------- StatusLed

// The lid LED has a green (GPIO26) and a blue (GPIO27) channel driven high;
// its red channel is the power indicator, always on and not controllable.
// A colour made only of red is shown as cyan so that it remains visible.
// On the 2.5 board the red channel drives the amber LED (GPIO25).
namespace StatusLed
{
namespace
{
portMUX_TYPE ledMux = portMUX_INITIALIZER_UNLOCKED;
bool overrideActive = false;
Color requested = Color::OFF;

void apply(Color color)
{
    uint8_t bits = static_cast<uint8_t>(color);
#if defined(SENNSE_BOARD_GEN25)
    digitalWrite(PIN_LED_AMBER, (bits & RED) ? HIGH : LOW);
#else
    if (bits == RED)
        bits = GREEN | BLUE;
#endif
    digitalWrite(PIN_LED_GREEN, (bits & GREEN) ? HIGH : LOW);
    digitalWrite(PIN_LED_BLUE, (bits & BLUE) ? HIGH : LOW);
}
} // namespace

bool set(Color color)
{
    bool show = false;
    portENTER_CRITICAL(&ledMux);
    requested = color;
    if (color == Color::OFF)
        overrideActive = false;
    show = !overrideActive;
    portEXIT_CRITICAL(&ledMux);
    if (show)
        apply(color);
    return true;
}

bool setOverride(Color color)
{
    portENTER_CRITICAL(&ledMux);
    overrideActive = true;
    portEXIT_CRITICAL(&ledMux);
    apply(color);
    return true;
}

void clearOverride()
{
    Color color = Color::OFF;
    portENTER_CRITICAL(&ledMux);
    overrideActive = false;
    color = requested;
    portEXIT_CRITICAL(&ledMux);
    apply(color);
}
} // namespace StatusLed

// -------------------------------------------------------------------------- LoRa

bool loraBegin()
{
    return false; // No LoRa radio on this board.
}

void loraBoostJoinWindow(uint32_t) {}

bool loraJoinAndSend(const TelemetryRecord::Record &, uint8_t, uint32_t)
{
    return false;
}

void loraEnd() {}

bool loraIsInitialized()
{
    return false;
}

// ----------------------------------------------------------------------- microSD

bool sdInitOnDemand()
{
    return false; // No microSD slot on this board.
}

void sdDeinit() {}

void sdCardSetup() {}

bool sdIsMounted()
{
    return false;
}

bool sdReadUsage(uint64_t &, uint64_t &)
{
    return false;
}

bool sdEnsureDirectory(const char *)
{
    return false;
}

bool sdAppendLine(const char *, const char *, const char *)
{
    return false;
}
