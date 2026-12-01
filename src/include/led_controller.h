#ifndef LED_CONTROLLER_H
#define LED_CONTROLLER_H

#include <Arduino.h>

/**
 * @brief Status RGB LED of the SENNSE mainboard.
 *
 * The common-anode RGB LED is driven by the TCA6507 outputs P0 (blue),
 * P1 (green) and P2 (red). The TCA6507 EN pin is the LED power domain of
 * BoardPower: turning the LED off also puts the TCA6507 in shutdown, which
 * releases address 0x45 for the external E1 light sensor.
 */
namespace StatusLed
{
constexpr uint8_t BLUE = 1U << 0;  ///< TCA6507 P0.
constexpr uint8_t GREEN = 1U << 1; ///< TCA6507 P1.
constexpr uint8_t RED = 1U << 2;   ///< TCA6507 P2.

enum class Color : uint8_t
{
    OFF = 0,
    BLUE_ONLY = BLUE,
    GREEN_ONLY = GREEN,
    RED_ONLY = RED,
    CYAN = BLUE | GREEN,
    YELLOW = GREEN | RED,
    MAGENTA = BLUE | RED,
    WHITE = BLUE | GREEN | RED
};

/**
 * @brief Shows @p color at full intensity, or turns the LED off.
 *
 * Returns false without bus activity while an external sensor port is
 * powered, because 0x45 then belongs to the external light sensor.
 */
bool set(Color color);

/**
 * @brief Shows @p color with priority over set() (setup portal, button
 * feedback) until clearOverride().
 *
 * While an override is active, set() only records the colour it is asked
 * for; set(Color::OFF) still switches the LED off (deep sleep) and ends the
 * override. Safe from any task.
 */
bool setOverride(Color color);

/** @brief Ends the override and shows the colour last requested with set(). */
void clearOverride();
} // namespace StatusLed

#endif // LED_CONTROLLER_H
