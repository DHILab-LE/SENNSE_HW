#ifndef TCA6507_DRIVER_H
#define TCA6507_DRIVER_H

#include <Arduino.h>
#include "tca6507_registers.h"

/**
 * @brief Register-level driver for the TCA6507 LED driver.
 *
 * All transfers go through BoardI2C, so they are subject to the address
 * guard that protects 0x45 while an external sensor port is powered (see
 * i2c_bus.h). The driver does not control the EN pin; on the SENNSE
 * mainboard EN is driven by the power expander (BoardPower::Domain::LED).
 */
class Tca6507Driver
{
public:
    /** @brief Returns true when the device acknowledges its address. */
    bool probe() const;

    bool readRegister(TCA6507::Register reg, uint8_t &value) const;
    bool writeRegister(TCA6507::Register reg, uint8_t value) const;

    /**
     * @brief Applies one output state to the outputs in @p outputMask and
     *        the Off state to all other outputs.
     *
     * The three Select registers are written in a single auto-increment
     * transfer so that all outputs change together.
     */
    bool setOutputs(uint8_t outputMask, TCA6507::OutputState state) const;

    /** @brief Writes the three Select registers in one transfer. */
    bool writeSelect(uint8_t select0, uint8_t select1, uint8_t select2) const;

    /** @brief Sets every output to the Off state. */
    bool allOff() const
    {
        return writeSelect(0x00U, 0x00U, 0x00U);
    }

    /**
     * @brief Sets the maximum intensity of both PWM banks.
     * @param bank0Code Intensity code 0..15 for bank 0.
     * @param bank1Code Intensity code 0..15 for bank 1.
     */
    bool setMaximumIntensity(uint8_t bank0Code, uint8_t bank1Code) const;

    /**
     * @brief Programs the blink timing of one bank.
     *
     * All arguments are 4-bit time codes (see TCA6507::TIME_CODE_MILLISECONDS).
     * The other bank keeps its current timing.
     */
    bool setBlinkTiming(uint8_t bank, uint8_t fadeOnCode, uint8_t fullyOnCode,
                        uint8_t fadeOffCode, uint8_t firstFullyOffCode,
                        uint8_t secondFullyOffCode) const;

private:
    bool writeBankNibble(TCA6507::Register reg, uint8_t bank, uint8_t code) const;
};

#endif // TCA6507_DRIVER_H
