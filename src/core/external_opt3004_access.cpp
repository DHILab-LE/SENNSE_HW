#include "i2c_bus.h"

namespace BoardI2C
{
ExternalOpt3004Access::~ExternalOpt3004Access()
{
    revoke();
}

bool ExternalOpt3004Access::powerStateConfirmed(uint8_t address)
{
    const bool e0On = BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_0);
    const bool e1On = BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_1);
    const bool addressMatchesSelectedPort =
        (address == OPT3004::I2C_ADDRESS_ADDR_GND && e0On && !e1On) ||
        (address == OPT3004::I2C_ADDRESS_ADDR_VDD && !e0On && e1On);
    return addressMatchesSelectedPort &&
           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_INTERNAL) &&
           BoardPower::externalOpt3004AccessStateConfirmed();
}

bool ExternalOpt3004Access::begin(bool externalConfigured, uint8_t address)
{
    if (started_ || active_ || !externalConfigured || !powerStateConfirmed(address))
        return false;
    address_ = address;
    started_ = true;
    active_ = true;
    return true;
}

void ExternalOpt3004Access::revoke()
{
    active_ = false;
}

bool ExternalOpt3004Access::readyForTransaction()
{
    if (!active_ || !powerStateConfirmed(address_))
    {
        revoke();
        return false;
    }
    return true;
}

bool ExternalOpt3004Access::probe(uint8_t &result)
{
    if (probed_ || !readyForTransaction())
    {
        revoke();
        return false;
    }
    Wire.beginTransmission(address_);
    result = Wire.endTransmission(true);
    if (result != 0U || !readyForTransaction())
    {
        revoke();
        return false;
    }
    probed_ = true;
    return true;
}

bool ExternalOpt3004Access::read16BE(uint8_t reg, uint16_t &value)
{
    if (!probed_ || OPT3004::registerAccess(static_cast<OPT3004::Register>(reg)) ==
                        OPT3004::Access::Reserved ||
        !readyForTransaction())
    {
        revoke();
        return false;
    }
    Wire.beginTransmission(address_);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 ||
        Wire.requestFrom(static_cast<int>(address_), 2, 1) != 2)
    {
        revoke();
        return false;
    }
    const uint16_t received = (static_cast<uint16_t>(Wire.read()) << 8) | Wire.read();
    if (!readyForTransaction())
        return false;
    value = received;
    return true;
}

bool ExternalOpt3004Access::write16BE(uint8_t reg, uint16_t value)
{
    if (!probed_ || OPT3004::registerAccess(static_cast<OPT3004::Register>(reg)) !=
                        OPT3004::Access::ReadWrite ||
        !readyForTransaction())
    {
        revoke();
        return false;
    }
    Wire.beginTransmission(address_);
    Wire.write(reg);
    Wire.write(static_cast<uint8_t>(value >> 8));
    Wire.write(static_cast<uint8_t>(value & 0xFFU));
    if (Wire.endTransmission(true) != 0 || !readyForTransaction())
    {
        revoke();
        return false;
    }
    return true;
}

bool ExternalOpt3004Access::active() const
{
    return active_;
}
} // namespace BoardI2C
