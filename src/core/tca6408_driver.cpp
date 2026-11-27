#include "tca6408_driver.h"

#include "i2c_bus.h"

bool Tca6408Driver::probe() const
{
    return BoardI2C::probe(address_);
}

bool Tca6408Driver::readRegister(TCA6408::Register reg, uint8_t &value) const
{
    return BoardI2C::read8(address_, static_cast<uint8_t>(reg), value);
}

bool Tca6408Driver::writeRegister(TCA6408::Register reg, uint8_t value) const
{
    return BoardI2C::write8(address_, static_cast<uint8_t>(reg), value);
}
