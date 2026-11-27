#include "tca6507_driver.h"

#include <Wire.h>
#include "i2c_bus.h"

using TCA6507::Register;

bool Tca6507Driver::probe() const
{
    return BoardI2C::probe(TCA6507::I2C_ADDRESS_7BIT);
}

bool Tca6507Driver::readRegister(Register reg, uint8_t &value) const
{
    if (reg == Register::Initialization)
        return false; // Write-only register.
    return BoardI2C::read8(TCA6507::I2C_ADDRESS_7BIT, static_cast<uint8_t>(reg), value);
}

bool Tca6507Driver::writeRegister(Register reg, uint8_t value) const
{
    return BoardI2C::write8(TCA6507::I2C_ADDRESS_7BIT, static_cast<uint8_t>(reg), value);
}

bool Tca6507Driver::writeSelect(uint8_t select0, uint8_t select1, uint8_t select2) const
{
    const uint8_t data[3] = {
        static_cast<uint8_t>(select0 & TCA6507::ALL_OUTPUTS_MASK),
        static_cast<uint8_t>(select1 & TCA6507::ALL_OUTPUTS_MASK),
        static_cast<uint8_t>(select2 & TCA6507::ALL_OUTPUTS_MASK)};
    const uint8_t command = static_cast<uint8_t>(TCA6507::COMMAND_AUTO_INCREMENT |
                                                 static_cast<uint8_t>(Register::Select0));
    return BoardI2C::writeBlock(TCA6507::I2C_ADDRESS_7BIT, command, data, sizeof(data));
}

bool Tca6507Driver::setOutputs(uint8_t outputMask, TCA6507::OutputState state) const
{
    const uint8_t code = static_cast<uint8_t>(state);
    const uint8_t mask = static_cast<uint8_t>(outputMask & TCA6507::ALL_OUTPUTS_MASK);
    return writeSelect((code & 0x1U) != 0U ? mask : 0x00U,
                       (code & 0x2U) != 0U ? mask : 0x00U,
                       (code & 0x4U) != 0U ? mask : 0x00U);
}

bool Tca6507Driver::setMaximumIntensity(uint8_t bank0Code, uint8_t bank1Code) const
{
    return writeRegister(Register::MaximumIntensity, TCA6507::packBanks(bank0Code, bank1Code));
}

bool Tca6507Driver::writeBankNibble(Register reg, uint8_t bank, uint8_t code) const
{
    uint8_t current = 0U;
    if (bank > 1U || !readRegister(reg, current))
        return false;
    const uint8_t updated = bank == 0U
                                ? TCA6507::packBanks(code, static_cast<uint8_t>(current >> 4))
                                : TCA6507::packBanks(static_cast<uint8_t>(current & 0x0FU), code);
    return writeRegister(reg, updated);
}

bool Tca6507Driver::setBlinkTiming(uint8_t bank, uint8_t fadeOnCode, uint8_t fullyOnCode,
                                   uint8_t fadeOffCode, uint8_t firstFullyOffCode,
                                   uint8_t secondFullyOffCode) const
{
    return writeBankNibble(Register::FadeOnTime, bank, fadeOnCode) &&
           writeBankNibble(Register::FullyOnTime, bank, fullyOnCode) &&
           writeBankNibble(Register::FadeOffTime, bank, fadeOffCode) &&
           writeBankNibble(Register::FirstFullyOffTime, bank, firstFullyOffCode) &&
           writeBankNibble(Register::SecondFullyOffTime, bank, secondFullyOffCode);
}
