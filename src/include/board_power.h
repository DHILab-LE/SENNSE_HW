#ifndef BOARD_POWER_H
#define BOARD_POWER_H

#include <Arduino.h>
#include "tca6408_registers.h"

/**
 * @file board_power.h
 * @brief Switched power domains of the SENNSE mainboard.
 *
 * The domains are controlled by the TCA6408A I/O expander (U1, address 0x21):
 *
 * | Port | Net           | Domain               |
 * |------|---------------|----------------------|
 * | P0   | EN_SD         | microSD card         |
 * | P1   | EN_LORA       | LoRa radio           |
 * | P2   | EN_SENS_INT   | internal sensors     |
 * | P3   | POE_MPS       | PoE maintain-power-signature load |
 * | P4   | EN_SENS_E0    | external port E0     |
 * | P5   | EN_SENS_E1    | external port E1     |
 * | P6   | EN_LED        | TCA6507 LED driver   |
 * | P7   | SUPPLY_STATUS | input: power multiplexer status |
 *
 * Every change is written to the expander and read back before the cached
 * output state (shadow) is updated. The following interlocks are enforced:
 * - the internal sensors and port E0 use the same I2C addresses and are
 *   never powered together;
 * - ports E0 and E1 are never powered together;
 * - before an external port is powered the LED driver is turned off, and
 *   address 0x45 stays reserved until both external ports are confirmed off.
 */
namespace BoardPower
{
/** @brief I2C address of the power expander on the mainboard. */
constexpr uint8_t TCA6408_ADDR = TCA6408::I2C_ADDRESS_ADDR_HIGH;

/** @brief Expander register addresses, for read-back verification. */
constexpr uint8_t REG_INPUT = static_cast<uint8_t>(TCA6408::Register::Input);
constexpr uint8_t REG_OUTPUT = static_cast<uint8_t>(TCA6408::Register::Output);
constexpr uint8_t REG_POLARITY = static_cast<uint8_t>(TCA6408::Register::Polarity);
constexpr uint8_t REG_CONFIG = static_cast<uint8_t>(TCA6408::Register::Configuration);

/** @brief Power domains; the value is the expander port number. */
enum class Domain : uint8_t
{
    SD = 0,
    LORA = 1,
    SENSOR_INTERNAL = 2,
    POE_MPS_RESERVED = 3, ///< Reserved: not switched by set().
    SENSOR_EXTERNAL_0 = 4,
    SENSOR_EXTERNAL_1 = 5,
    LED = 6,
    LAN = 8 ///< Ethernet PHY, switched by ESP32 GPIO2 (not by the expander).
};

/** @brief Expander bit mask of @p domain; 0 for domains outside the expander. */
inline uint8_t domainMask(Domain domain)
{
    const uint8_t index = static_cast<uint8_t>(domain);
    return index < 8U ? static_cast<uint8_t>(1U << index) : 0U;
}

/** @brief Port P7 (SUPPLY_STATUS) is the only input. */
constexpr uint8_t SUPPLY_STATUS_MASK = TCA6408::pinMask(7U);

/**
 * @brief Serializes power-domain and status-LED changes between tasks.
 *
 * Recursive: set() may turn the LED off and StatusLed::set() may switch the
 * LED domain. Held by begin(), set(), allOff() and StatusLed; the USER button
 * task drives the LED while the main loop switches sensor domains, and set()
 * rewrites a cached output register.
 */
class Lock
{
public:
    Lock();
    ~Lock();
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
};

/**
 * @brief Configures the expander with every domain off and verifies it.
 * @return true when the expander responds and the read-back matches.
 */
bool begin();

/**
 * @brief Switches one domain, applying the interlocks, and verifies the result.
 *
 * Fails without changing anything when the cached state is not valid; use
 * allOff() to recover. For the external ports, switching off is also
 * verified on the input register (pin level).
 */
bool set(Domain domain, bool enabled);

/** @brief Cached state of @p domain (last confirmed value). */
bool isEnabled(Domain domain);

/** @brief Reads SUPPLY_STATUS (P7). */
bool supplyStatus(bool &active);

/** @brief Switches every domain off and verifies it. */
bool allOff();

/** @brief Copies the cached output state; fails when it is not valid. */
bool getOutputState(uint8_t &state);
bool isShadowValid();
bool isReady();

/**
 * @brief True only when both external ports are confirmed off, i.e. address
 *        0x45 belongs to the LED driver.
 */
bool tca6507AccessAllowed();

/**
 * @brief Preconditions for addressing an external OPT3004: exactly one
 *        external port is on (output and pin level), the other is off, and
 *        the LED driver is in shutdown.
 */
bool externalOpt3004AccessStateConfirmed();
} // namespace BoardPower

#endif // BOARD_POWER_H
