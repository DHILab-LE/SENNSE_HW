#ifndef TCA6408_DRIVER_H
#define TCA6408_DRIVER_H

#include <Arduino.h>
#include "tca6408_registers.h"

/**
 * @brief Register-level driver for the TCA6408A I/O expander.
 *
 * The driver performs single-byte register transfers through BoardI2C and
 * keeps no cached state: every read reflects the device. Higher-level policy
 * (domain interlocks, read-back verification) belongs to BoardPower.
 */
class Tca6408Driver
{
public:
    explicit Tca6408Driver(uint8_t address = TCA6408::I2C_ADDRESS_ADDR_HIGH)
        : address_(address)
    {
    }

    /** @brief I2C address used by this instance. */
    uint8_t address() const
    {
        return address_;
    }

    /** @brief Returns true when the device acknowledges its address. */
    bool probe() const;

    bool readRegister(TCA6408::Register reg, uint8_t &value) const;
    bool writeRegister(TCA6408::Register reg, uint8_t value) const;

    /** @brief Reads the logic level present on the port pins. */
    bool readInput(uint8_t &value) const
    {
        return readRegister(TCA6408::Register::Input, value);
    }

    /** @brief Reads the output latch (not the pin level). */
    bool readOutput(uint8_t &value) const
    {
        return readRegister(TCA6408::Register::Output, value);
    }

    bool writeOutput(uint8_t value) const
    {
        return writeRegister(TCA6408::Register::Output, value);
    }

    /**
     * @brief Sets the direction of every pin.
     * @param inputMask Bit set = input, bit clear = output.
     */
    bool writeConfiguration(uint8_t inputMask) const
    {
        return writeRegister(TCA6408::Register::Configuration, inputMask);
    }

    bool readConfiguration(uint8_t &inputMask) const
    {
        return readRegister(TCA6408::Register::Configuration, inputMask);
    }

    /** @brief Sets the input polarity inversion mask (bit set = inverted). */
    bool writePolarity(uint8_t invertMask) const
    {
        return writeRegister(TCA6408::Register::Polarity, invertMask);
    }

    bool readPolarity(uint8_t &invertMask) const
    {
        return readRegister(TCA6408::Register::Polarity, invertMask);
    }

private:
    uint8_t address_;
};

#endif // TCA6408_DRIVER_H
