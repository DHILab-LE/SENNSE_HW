#ifndef OPT3004_DRIVER_H
#define OPT3004_DRIVER_H

#include <Arduino.h>
#include "i2c_bus.h"
#include "opt3004_registers.h"

/**
 * @brief Driver for the OPT3004 ambient light sensor.
 *
 * Two access paths are provided:
 * - the internal sensor at 0x44, reached through the regular BoardI2C API;
 * - an external sensor on port E0 (0x44) or E1 (0x45), reached through a
 *   BoardI2C::ExternalOpt3004Access session. The session enforces the
 *   power-state preconditions that make the shared 0x45 address safe.
 *
 * Measurements use automatic full-scale range and a single 100 ms
 * conversion; the sensor returns to shutdown after each measurement.
 */
class Opt3004Driver
{
public:
    static constexpr uint8_t ADDRESS = OPT3004::I2C_ADDRESS_ADDR_GND;
    static constexpr uint32_t DEFAULT_TIMEOUT_MS = 1000U;

    /** @brief Checks the manufacturer ID of the internal sensor. */
    bool begin();

    /** @brief Performs a single measurement on the internal sensor. */
    bool readLux(float &lux, uint32_t timeoutMs = DEFAULT_TIMEOUT_MS);

    /** @brief Reads the identification registers of an external sensor. */
    bool readExternalIds(BoardI2C::ExternalOpt3004Access &access,
                         uint16_t &manufacturer, uint16_t &device);

    /** @brief Performs a single measurement on an external sensor. */
    bool readLuxExternal(BoardI2C::ExternalOpt3004Access &access,
                         float &lux, uint32_t timeoutMs = DEFAULT_TIMEOUT_MS);

private:
    /** @brief Minimal 16-bit register interface shared by both access paths. */
    class RegisterBus
    {
    public:
        virtual bool read16(uint8_t reg, uint16_t &value) = 0;
        virtual bool write16(uint8_t reg, uint16_t value) = 0;

    protected:
        ~RegisterBus() = default;
    };

    class InternalBus;
    class ExternalBus;

    static bool measureLux(RegisterBus &bus, float &lux, uint32_t timeoutMs);
};

#endif // OPT3004_DRIVER_H
