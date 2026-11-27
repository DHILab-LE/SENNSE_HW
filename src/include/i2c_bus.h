#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <Arduino.h>
#include <Wire.h>
#include "board_power.h"
#include "opt3004_registers.h"
#include "pins.h"
#include "tca6507_registers.h"

/**
 * @file i2c_bus.h
 * @brief Main I2C bus access for the SENNSE mainboard.
 *
 * Address 0x45 is shared by the TCA6507 LED driver (always on the bus) and
 * by the OPT3004 of external port E1 (on the bus while E1 is powered). Every
 * function in this file refuses to address 0x45 unless BoardPower confirms
 * that both external ports are off. External OPT3004 sensors are accessed
 * only through ExternalOpt3004Access, which enforces the opposite condition.
 */
namespace BoardI2C
{
constexpr uint32_t BUS_FREQUENCY_HZ = 400000U;
constexpr uint16_t BUS_TIMEOUT_MS = 50U;

/** @brief Address shared by the LED driver and the E1 OPT3004. */
constexpr uint8_t TCA6507_ADDRESS = TCA6507::I2C_ADDRESS_7BIT;

/**
 * @brief Status returned by probeRaw() when the address guard refuses the
 *        transaction. The value does not collide with Wire status codes 0..5.
 */
constexpr uint8_t ADDRESS_BLOCKED_RESULT = 6U;

enum class Write16Result : uint8_t
{
    Acknowledged,
    AddressNotAcknowledged,
    DataNotAcknowledged,
    TransportError,
    AddressBlocked
};

/**
 * @brief Address guard for the shared 0x45 address.
 *
 * Returns false for 0x45 while either external port is powered or its state
 * has not been confirmed; every other address is always allowed.
 */
inline bool isAddressAllowed(uint8_t address)
{
    return address != TCA6507_ADDRESS || BoardPower::tca6507AccessAllowed();
}

/**
 * @brief Addresses @p address with an empty write and returns the Wire
 *        status code (0 = acknowledged). Returns ADDRESS_BLOCKED_RESULT
 *        without bus activity when the guard refuses the address.
 */
inline uint8_t probeRaw(uint8_t address)
{
    if (!isAddressAllowed(address))
        return ADDRESS_BLOCKED_RESULT;
    Wire.beginTransmission(address);
    return Wire.endTransmission(true);
}

/** @brief Starts the I2C peripheral on the mainboard pins. */
inline bool begin()
{
    if (!Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, BUS_FREQUENCY_HZ))
        return false;
    Wire.setTimeOut(BUS_TIMEOUT_MS);
    return true;
}

inline bool probe(uint8_t address)
{
    return probeRaw(address) == 0U;
}

/** @brief Writes one byte to an 8-bit register. */
inline bool write8(uint8_t address, uint8_t reg, uint8_t value)
{
    if (!isAddressAllowed(address))
        return false;
    Wire.beginTransmission(address);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission(true) == 0;
}

/**
 * @brief Writes @p length bytes starting at @p command in one transfer.
 *
 * The meaning of the command byte (plain register address or register
 * address with an auto-increment flag) depends on the target device.
 */
inline bool writeBlock(uint8_t address, uint8_t command, const uint8_t *data, size_t length)
{
    if (!isAddressAllowed(address) || (data == nullptr && length > 0U))
        return false;
    Wire.beginTransmission(address);
    Wire.write(command);
    for (size_t i = 0U; i < length; ++i)
        Wire.write(data[i]);
    return Wire.endTransmission(true) == 0;
}

/** @brief Reads one byte from an 8-bit register (write, repeated start, read). */
inline bool read8(uint8_t address, uint8_t reg, uint8_t &value)
{
    if (!isAddressAllowed(address))
        return false;
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0)
        return false;
    // Re-check the guard: the power state may have changed between phases.
    if (!isAddressAllowed(address))
        return false;
    if (Wire.requestFrom(static_cast<uint16_t>(address), static_cast<uint8_t>(1), true) != 1)
        return false;
    value = Wire.read();
    return true;
}

/** @brief Writes a 16-bit register, most significant byte first, and reports the bus outcome. */
inline Write16Result write16BEWithResult(uint8_t address, uint8_t reg, uint16_t value)
{
    if (!isAddressAllowed(address))
        return Write16Result::AddressBlocked;
    Wire.beginTransmission(address);
    Wire.write(reg);
    Wire.write(static_cast<uint8_t>(value >> 8));
    Wire.write(static_cast<uint8_t>(value & 0xFF));
    switch (Wire.endTransmission(true))
    {
    case 0:
        return Write16Result::Acknowledged;
    case 2:
        return Write16Result::AddressNotAcknowledged;
    case 3:
        return Write16Result::DataNotAcknowledged;
    default:
        return Write16Result::TransportError;
    }
}

inline bool write16BE(uint8_t address, uint8_t reg, uint16_t value)
{
    return write16BEWithResult(address, reg, value) == Write16Result::Acknowledged;
}

/** @brief Reads a 16-bit register, most significant byte first. */
inline bool read16BE(uint8_t address, uint8_t reg, uint16_t &value)
{
    if (!isAddressAllowed(address))
        return false;
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0)
        return false;
    if (!isAddressAllowed(address))
        return false;
    if (Wire.requestFrom(static_cast<uint16_t>(address), static_cast<uint8_t>(2), true) != 2)
        return false;
    value = (static_cast<uint16_t>(Wire.read()) << 8) | Wire.read();
    return true;
}

/** @brief Lists the acknowledging addresses 0x08..0x77 on @p out. */
inline void scan(Stream &out = Serial)
{
    out.println("[I2C] Scan start");
    for (uint8_t a = 0x08; a <= 0x77; ++a)
    {
        if (!isAddressAllowed(a))
        {
            out.println("[I2C] skip 0x45 (external sensor active or state unknown)");
            continue;
        }
        if (probe(a))
            out.printf("[I2C] device 0x%02X\n", a);
    }
    out.println("[I2C] Scan complete");
}

/**
 * @brief Single-use access session to the OPT3004 of the selected external port.
 *
 * begin() succeeds only when exactly one external port is powered, its
 * address matches the port (E0: 0x44, E1: 0x45), the internal sensor rail
 * is off and the LED driver is in shutdown. Every transaction re-checks
 * these conditions; any failure revokes the session. All documented
 * registers are readable; only Configuration, LowLimit and HighLimit are
 * writable. The regular BoardI2C functions stay blocked for 0x45 for the
 * whole session.
 *
 * Revoking a session does not stop conversions or switch power domains.
 * The owner must switch the sensor rail off through the power manager.
 * Opt3004Driver explicitly restores its single-shot settings before a read.
 */
class ExternalOpt3004Access
{
public:
    ExternalOpt3004Access() = default;
    ExternalOpt3004Access(const ExternalOpt3004Access &) = delete;
    ExternalOpt3004Access &operator=(const ExternalOpt3004Access &) = delete;

    ~ExternalOpt3004Access();

    /**
     * @param externalConfigured External sensors are enabled in the device configuration.
     * @param address OPT3004 address of the selected port.
     */
    bool begin(bool externalConfigured, uint8_t address = TCA6507_ADDRESS);

    /** @brief Revoke bus access without changing sensor configuration or power. */
    void revoke();

    /** @brief Addresses the sensor once; required before register access. */
    bool probe(uint8_t &result);

    /** @brief Read a documented register; reading Configuration can clear interrupt flags. */
    bool read16BE(uint8_t reg, uint16_t &value);

    /**
     * @brief Write a raw value to a documented RW register.
     * @note Configuration values must follow the datasheet; status bits are read-only.
     *       No conversion mode, range or integration time is imposed by this API.
     */
    bool write16BE(uint8_t reg, uint16_t value);

    bool active() const;

private:
    static bool powerStateConfirmed(uint8_t address);
    bool readyForTransaction();

    bool active_ = false;
    bool probed_ = false;
    bool started_ = false;
    uint8_t address_ = TCA6507_ADDRESS;
};
} // namespace BoardI2C

#endif // I2C_BUS_H
