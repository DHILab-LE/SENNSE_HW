#include "board_support.h"

#include "board_power.h"
#include "i2c_bus.h"
#include "led_controller.h"
#include "pins.h"

namespace BoardSupport
{
namespace
{
bool initialized = false;
bool poeMpsActive = false;
portMUX_TYPE chargerInterruptMux = portMUX_INITIALIZER_UNLOCKED;
} // namespace

static volatile bool chargerInterruptPending = false;

void chargerIsr()
{
    portENTER_CRITICAL_ISR(&chargerInterruptMux);
    chargerInterruptPending = true;
    portEXIT_CRITICAL_ISR(&chargerInterruptMux);
}

bool takeChargerInterruptPending()
{
    portENTER_CRITICAL(&chargerInterruptMux);
    const bool pending = chargerInterruptPending;
    chargerInterruptPending = false;
    portEXIT_CRITICAL(&chargerInterruptMux);
    return pending;
}

void restoreChargerInterruptPending()
{
    portENTER_CRITICAL(&chargerInterruptMux);
    chargerInterruptPending = true;
    portEXIT_CRITICAL(&chargerInterruptMux);
}

bool begin(bool verbose)
{
    pinMode(PIN_CHARGER_INT, INPUT);
    pinMode(PIN_ETH_INT, INPUT);
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);

    if (!BoardI2C::begin())
        return false;
    if (verbose)
        BoardI2C::scan();
    if (!BoardPower::begin())
        return false;
    attachInterrupt(digitalPinToInterrupt(PIN_CHARGER_INT), chargerIsr, FALLING);
    initialized = true;
    StatusLed::set(StatusLed::Color::BLUE_ONLY);
    return true;
}

bool enableInternalSensors()
{
    if (!initialized || !BoardPower::set(BoardPower::Domain::SENSOR_INTERNAL, true))
        return false;
    delay(20);
    return true;
}

// LED colour policy: red = charger fault, yellow = charging, green = external
// supply present, blue = battery operation. The LED is always disabled before sleep.
void showPowerState(bool chargerValid, bool chargerFault,
                    bool externalPowerPresent, uint8_t chargeState)
{
    if (chargerValid && chargerFault)
        StatusLed::set(StatusLed::Color::RED_ONLY);
    else if (chargerValid && externalPowerPresent && chargeState != 0U)
        StatusLed::set(StatusLed::Color::YELLOW);
    else if (chargerValid && externalPowerPresent)
        StatusLed::set(StatusLed::Color::GREEN_ONLY);
    else
        StatusLed::set(StatusLed::Color::BLUE_ONLY);
}

// The MPS load is never driven (see startPoeMps), so there is nothing to switch
// off: BoardPower::set() refuses the reserved domain and only logged a failure.
void stopPoeMps()
{
    poeMpsActive = false;
}

// The PoE maintain-power-signature load is not driven yet: the pulse
// frequency and duty cycle must first be validated against the PSE and the
// PoE converter. The parameters are accepted for interface stability.
void startPoeMps(uint32_t frequencyHz, uint8_t dutyPercent)
{
    (void)frequencyHz;
    (void)dutyPercent;
    poeMpsActive = false;
}

bool prepareForDeepSleep()
{
    // Isolate all sensor domains before touching the shared 0x45 address.
    // If any state cannot be confirmed, recover toward all-off and retry later.
    const bool e0Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_0, false);
    const bool e1Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_1, false);
    const bool internalOff = BoardPower::set(BoardPower::Domain::SENSOR_INTERNAL, false);
    if (!e0Off || !e1Off || !internalOff)
    {
        BoardPower::allOff();
        return false;
    }
    if (!BoardPower::tca6507AccessAllowed())
        return false;

    // E1 is confirmed OFF, so it is now safe to send the LED OFF command.
    const bool ledOffCommandOk = StatusLed::set(StatusLed::Color::OFF);

    // Turn off and verify all remaining switched domains before sleep.
    if (!BoardPower::allOff())
        return false;
    if (!ledOffCommandOk)
        Serial.println("[SYSTEM] LED OFF command incomplete; all domains are confirmed OFF");
    stopPoeMps();

    // Prevent back-powering switched-off SPI peripherals.
    pinMode(PIN_SD_CS, INPUT);
    pinMode(PIN_LORA_CS, INPUT);
    pinMode(PIN_LORA_RST, INPUT);
    pinMode(PIN_SD_SCK, INPUT);
    pinMode(PIN_SD_MOSI, INPUT);
    pinMode(PIN_SD_MISO, INPUT);
    return true;
}
} // namespace BoardSupport
