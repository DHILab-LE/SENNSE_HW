#include "board_power.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "led_controller.h"
#include "tca6408_driver.h"

namespace BoardPower
{
namespace
{
const Tca6408Driver expander{TCA6408_ADDR};

// Last output value confirmed by read-back.
uint8_t outputShadow = 0;
bool ready = false;
// False when the expander state is unknown (failed write or read-back).
bool shadowValid = false;
// Access to address 0x45 for the LED driver. Starts closed and opens only
// when both external ports are confirmed off.
bool tca6507Allowed = false;

const char *domainName(Domain domain)
{
    switch (domain)
    {
    case Domain::SD: return "SD";
    case Domain::LORA: return "LORA";
    case Domain::SENSOR_INTERNAL: return "INTERNAL";
    case Domain::POE_MPS_RESERVED: return "POE_MPS_RESERVED";
    case Domain::SENSOR_EXTERNAL_0: return "E0";
    case Domain::SENSOR_EXTERNAL_1: return "E1";
    case Domain::LED: return "LED";
    case Domain::LAN: return "LAN";
    }
    return "UNKNOWN";
}

bool logSetFailure(Domain domain, bool enabled, bool shadowValidBefore,
                   const char *reason)
{
    Serial.printf("[POWER] Domain update failed domain=%s request=%s stateValid=%u reason=%s\n",
                  domainName(domain), enabled ? "ON" : "OFF",
                  shadowValidBefore ? 1U : 0U, reason);
    return false;
}
SemaphoreHandle_t lockHandle()
{
    // Function-local static: created once, thread-safely, at first use.
    static SemaphoreHandle_t handle = xSemaphoreCreateRecursiveMutex();
    return handle;
}
} // namespace

Lock::Lock()
{
    xSemaphoreTakeRecursive(lockHandle(), portMAX_DELAY);
}

Lock::~Lock()
{
    xSemaphoreGiveRecursive(lockHandle());
}

bool begin()
{
    Lock lock;
    tca6507Allowed = false;
    ready = false;
    shadowValid = false;
    // Outputs low before the pins become outputs, so no domain glitches on.
    if (!expander.probe())
        return false;
    if (!expander.writeOutput(0x00U))
        return false;
    if (!expander.writePolarity(0x00U))
        return false;
    if (!expander.writeConfiguration(SUPPLY_STATUS_MASK))
        return false;
    uint8_t config = 0xFF, output = 0xFF, input = 0xFF;
    if (!expander.readConfiguration(config) || config != SUPPLY_STATUS_MASK ||
        !expander.readOutput(output) || output != 0x00U ||
        !expander.readInput(input) ||
        (input & (domainMask(Domain::SENSOR_EXTERNAL_0) |
                  domainMask(Domain::SENSOR_EXTERNAL_1))) != 0U)
    {
        return false;
    }
    outputShadow = 0;
    ready = true;
    shadowValid = true;
    tca6507Allowed = true;
    return true;
}

bool set(Domain domain, bool enabled)
{
    Lock lock;
    const bool shadowValidBefore = shadowValid;
    if (domain == Domain::LAN || domain == Domain::POE_MPS_RESERVED)
        return logSetFailure(domain, enabled, shadowValidBefore, "UNSUPPORTED_DOMAIN");
    if (!ready)
        return logSetFailure(domain, enabled, shadowValidBefore, "POWER_MANAGER_NOT_READY");
    // With an unknown expander state nothing is changed; allOff() recovers.
    if (!shadowValid)
        return logSetFailure(domain, enabled, shadowValidBefore, "SHADOW_INVALID");

    const bool external0 = domain == Domain::SENSOR_EXTERNAL_0;
    const bool external1 = domain == Domain::SENSOR_EXTERNAL_1;
    const bool external = external0 || external1;

    // A repeated enable of an external port is a no-op: the port is already
    // in the protected state and 0x45 must not be addressed.
    if (external && enabled && (outputShadow & domainMask(domain)) != 0U)
    {
        return true;
    }

    // The E1 light sensor shares 0x45 with the LED driver: turn the LED
    // driver off before either external port is powered.
    if (external && enabled)
    {
        if (!tca6507AccessAllowed())
            return logSetFailure(domain, enabled, shadowValidBefore, "LED_ACCESS_GATE_CLOSED");
        if (isEnabled(Domain::LED))
        {
            if (!StatusLed::set(StatusLed::Color::OFF))
                return logSetFailure(domain, enabled, shadowValidBefore, "LED_OFF_COMMAND_FAILED");
        }
    }

    // Reserve 0x45 before any external-port transition. It is released only
    // after the port is confirmed off on both the output latch and the pin.
    if (external)
        tca6507Allowed = false;

    // New output value derived from the last confirmed state, with the
    // interlocks applied: INTERNAL/E0 and E0/E1 are mutually exclusive.
    uint8_t desired = outputShadow;
    if (enabled && domain == Domain::SENSOR_INTERNAL)
        desired &= static_cast<uint8_t>(~domainMask(Domain::SENSOR_EXTERNAL_0));
    if (enabled && domain == Domain::SENSOR_EXTERNAL_0)
        desired &= static_cast<uint8_t>(~domainMask(Domain::SENSOR_INTERNAL));
    if (enabled && external0)
        desired &= static_cast<uint8_t>(~domainMask(Domain::SENSOR_EXTERNAL_1));
    if (enabled && external1)
        desired &= static_cast<uint8_t>(~domainMask(Domain::SENSOR_EXTERNAL_0));
    if (enabled)
        desired |= domainMask(domain);
    else
        desired &= static_cast<uint8_t>(~domainMask(domain));

    if (!shadowValid && enabled)
        return logSetFailure(domain, enabled, shadowValidBefore, "SHADOW_INVALID_BEFORE_ENABLE");

    // Write, then confirm by read-back.
    if (!expander.writeOutput(desired))
    {
        shadowValid = false;
        return logSetFailure(domain, enabled, shadowValidBefore, "WRITE_OUTPUT_FAILED");
    }
    uint8_t actual = 0;
    if (!expander.readOutput(actual))
    {
        shadowValid = false;
        return logSetFailure(domain, enabled, shadowValidBefore, "READ_OUTPUT_FAILED");
    }
    if (actual != desired)
    {
        shadowValid = false;
        Serial.printf("[POWER] Output read-back mismatch expected=0x%02X actual=0x%02X\n",
                      desired, actual);
        return logSetFailure(domain, enabled, shadowValidBefore, "OUTPUT_MISMATCH");
    }

    // An external port is considered off only when its enable pin reads low.
    if (external && !enabled)
    {
        uint8_t input = 0xFFU;
        if ((actual & domainMask(domain)) != 0U)
        {
            shadowValid = false;
            if (external1)
                tca6507Allowed = false;
            return logSetFailure(domain, enabled, shadowValidBefore, "OUTPUT_BIT_STILL_HIGH_AFTER_OFF");
        }
        if (!expander.readInput(input))
        {
            shadowValid = false;
            if (external1)
                tca6507Allowed = false;
            return logSetFailure(domain, enabled, shadowValidBefore, "READ_INPUT_FAILED_AFTER_OFF");
        }
        if ((input & domainMask(domain)) != 0U)
        {
            shadowValid = false;
            if (external1)
                tca6507Allowed = false;
            Serial.printf("[POWER] Input read-back mismatch domain=%s expected=LOW input=0x%02X mask=0x%02X\n",
                          domainName(domain), input, domainMask(domain));
            return logSetFailure(domain, enabled, shadowValidBefore, "INPUT_BIT_STILL_HIGH_AFTER_OFF");
        }
    }

    // Confirmed.
    outputShadow = actual;
    shadowValid = true;
    if (external && !enabled)
    {
        const uint8_t externalMask = domainMask(Domain::SENSOR_EXTERNAL_0) |
                                     domainMask(Domain::SENSOR_EXTERNAL_1);
        if ((outputShadow & externalMask) == 0U)
            tca6507Allowed = true;
    }
    return true;
}

bool isEnabled(Domain domain)
{
    return (outputShadow & domainMask(domain)) != 0;
}

bool supplyStatus(bool &active)
{
    uint8_t value = 0;
    if (!ready || !expander.readInput(value))
        return false;
    active = (value & SUPPLY_STATUS_MASK) != 0;
    return true;
}

bool allOff()
{
    Lock lock;
    if (!ready)
        return false;
    tca6507Allowed = false;
    const uint8_t desired = 0x00;
    if (!expander.writeOutput(desired))
    {
        shadowValid = false;
        return false;
    }
    uint8_t actual = 0, input = 0xFFU;
    if (!expander.readOutput(actual))
    {
        shadowValid = false;
        return false;
    }
    if (actual != desired ||
        !expander.readInput(input) ||
        (input & (domainMask(Domain::SENSOR_EXTERNAL_0) |
                  domainMask(Domain::SENSOR_EXTERNAL_1))) != 0U)
    {
        shadowValid = false;
        return false;
    }
    outputShadow = 0;
    shadowValid = true;
    tca6507Allowed = true;
    return true;
}

bool getOutputState(uint8_t &state)
{
    if (!shadowValid)
        return false;
    state = outputShadow;
    return true;
}

bool isShadowValid()
{
    return shadowValid;
}

bool isReady()
{
    return ready;
}

bool tca6507AccessAllowed()
{
    const uint8_t externalMask = domainMask(Domain::SENSOR_EXTERNAL_0) |
                                 domainMask(Domain::SENSOR_EXTERNAL_1);
    return tca6507Allowed && shadowValid &&
           (outputShadow & externalMask) == 0U;
}

bool externalOpt3004AccessStateConfirmed()
{
    if (!ready || !shadowValid)
        return false;

    uint8_t output = 0xFFU;
    uint8_t input = 0xFFU;
    if (!expander.readOutput(output) || !expander.readInput(input) || output != outputShadow)
        return false;

    const uint8_t e0Mask = domainMask(Domain::SENSOR_EXTERNAL_0);
    const uint8_t e1Mask = domainMask(Domain::SENSOR_EXTERNAL_1);
    const uint8_t ledMask = domainMask(Domain::LED);
    const bool e0On = (outputShadow & e0Mask) != 0U;
    const bool e1On = (outputShadow & e1Mask) != 0U;
    return (e0On != e1On) &&
           (input & (e0On ? e0Mask : e1Mask)) != 0U &&
           (input & (e0On ? e1Mask : e0Mask)) == 0U &&
           (outputShadow & ledMask) == 0U && (input & ledMask) == 0U &&
           !tca6507AccessAllowed();
}
} // namespace BoardPower
