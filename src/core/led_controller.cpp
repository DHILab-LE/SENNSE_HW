#include "led_controller.h"

#include "board_power.h"
#include "i2c_bus.h"
#include "tca6507_driver.h"

namespace StatusLed
{
namespace
{
// Time for the TCA6507 to leave shutdown after EN rises.
constexpr uint32_t ENABLE_SETTLE_MS = 2U;
Tca6507Driver driver;
bool overrideActive = false;
Color requested = Color::OFF;

bool apply(Color color)
{
    if (!BoardI2C::isAddressAllowed(TCA6507::I2C_ADDRESS_7BIT))
    {
        static bool blockedMessageLogged = false;
        if (!blockedMessageLogged)
        {
            Serial.println("[LED] updates paused while E1 is active or unconfirmed");
            blockedMessageLogged = true;
        }
        return false;
    }

    if (color == Color::OFF)
    {
        // Clear the outputs first, then put the driver in shutdown.
        const bool outputsOff = driver.allOff();
        const bool powerOff = BoardPower::set(BoardPower::Domain::LED, false);
        return outputsOff && powerOff;
    }

    if (!BoardPower::set(BoardPower::Domain::LED, true))
        return false;
    delay(ENABLE_SETTLE_MS);
    return driver.setOutputs(static_cast<uint8_t>(color), TCA6507::OutputState::FullyOn);
}
} // namespace

bool set(Color color)
{
    BoardPower::Lock lock;
    requested = color;
    if (overrideActive && color != Color::OFF)
        return true;
    overrideActive = false;
    return apply(color);
}

bool setOverride(Color color)
{
    BoardPower::Lock lock;
    overrideActive = true;
    return apply(color);
}

void clearOverride()
{
    BoardPower::Lock lock;
    if (!overrideActive)
        return;
    overrideActive = false;
    apply(requested);
}
} // namespace StatusLed
