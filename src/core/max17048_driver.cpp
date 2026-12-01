#include "max17048_driver.h"

#include "i2c_bus.h"

#include <math.h>

namespace
{
Max17048CommandResult commandResult(BoardI2C::Write16Result result, bool noAckIsExpected)
{
    switch (result)
    {
    case BoardI2C::Write16Result::Acknowledged:
        return Max17048CommandResult::AcknowledgedExecutionUnverified;
    case BoardI2C::Write16Result::DataNotAcknowledged:
        return noAckIsExpected ? Max17048CommandResult::NoAckAfterCommandExecutionUnverified
                               : Max17048CommandResult::TransportError;
    case BoardI2C::Write16Result::AddressNotAcknowledged:
    case BoardI2C::Write16Result::TransportError:
    default:
        return Max17048CommandResult::TransportError;
    }
}

bool encodeThreshold(float value, float lsb, uint8_t &code)
{
    if (!(value >= 0.0f))
        return false;

    const float scaled = value / lsb;
    if (scaled > 255.01f)
        return false;
    const float rounded = roundf(scaled);
    if (fabsf(scaled - rounded) > 0.01f)
        return false;

    code = static_cast<uint8_t>(rounded);
    return true;
}
} // namespace

bool Max17048Driver::begin()
{
    uint16_t version = 0;
    return BoardI2C::read16BE(ADDRESS, static_cast<uint8_t>(MAX17048::Register::Version), version);
}

bool Max17048Driver::read(FuelGaugeReading &reading)
{
    reading = FuelGaugeReading{};
    uint16_t vcell = 0, soc = 0, rate = 0, status = 0;
    if (!BoardI2C::read16BE(ADDRESS, static_cast<uint8_t>(MAX17048::Register::Vcell), vcell) ||
        !BoardI2C::read16BE(ADDRESS, static_cast<uint8_t>(MAX17048::Register::Soc), soc) ||
        !BoardI2C::read16BE(ADDRESS, static_cast<uint8_t>(MAX17048::Register::Crate), rate) ||
        !BoardI2C::read16BE(ADDRESS, static_cast<uint8_t>(MAX17048::Register::Status), status))
        return false;

    const uint16_t vcellValue = static_cast<uint16_t>(
        (vcell & MAX17048::VCELL_VALUE_MASK) >> MAX17048::VCELL_VALUE_SHIFT);
    const uint16_t socValue = static_cast<uint16_t>(
        (soc & MAX17048::SOC_VALUE_MASK) >> MAX17048::SOC_VALUE_SHIFT);
    const uint16_t crateValue = static_cast<uint16_t>(
        (rate & MAX17048::CRATE_VALUE_MASK) >> MAX17048::CRATE_VALUE_SHIFT);

    FuelGaugeReading decoded;
    decoded.voltage = static_cast<float>(vcellValue) * MAX17048::VCELL_LSB_VOLTS;
    decoded.stateOfCharge = static_cast<float>(socValue) * MAX17048::SOC_LSB_PERCENT;
    decoded.ratePercentPerHour = static_cast<float>(static_cast<int16_t>(crateValue)) *
                                 MAX17048::CRATE_LSB_PERCENT_PER_HOUR;
    decoded.status = status;
    decoded.valid = true;
    reading = decoded;
    return true;
}

bool Max17048Driver::readRegister(MAX17048::Register reg, uint16_t &value)
{
    const MAX17048::Access access = MAX17048::registerAccess(reg);
    if (access == MAX17048::Access::Reserved || access == MAX17048::Access::WriteOnly)
        return false;
    return readRegisterRaw(static_cast<uint8_t>(reg), value);
}

bool Max17048Driver::writeRegister(MAX17048::Register reg, uint16_t value)
{
    if (MAX17048::registerAccess(reg) != MAX17048::Access::ReadWrite ||
        reg == MAX17048::Register::Command)
        return false;
    return writeRegisterRaw(static_cast<uint8_t>(reg), value);
}

bool Max17048Driver::readRegisterRaw(uint8_t registerAddress, uint16_t &value)
{
    return BoardI2C::read16BE(ADDRESS, registerAddress, value);
}

bool Max17048Driver::writeRegisterRaw(uint8_t registerAddress, uint16_t value)
{
    return BoardI2C::write16BE(ADDRESS, registerAddress, value);
}

bool Max17048Driver::readVoltageVolts(float &volts)
{
    uint16_t raw = 0;
    if (!readRegister(MAX17048::Register::Vcell, raw))
        return false;
    const uint16_t value = static_cast<uint16_t>((raw & MAX17048::VCELL_VALUE_MASK) >>
                                                 MAX17048::VCELL_VALUE_SHIFT);
    volts = static_cast<float>(value) * MAX17048::VCELL_LSB_VOLTS;
    return true;
}

bool Max17048Driver::readStateOfChargePercent(float &percent)
{
    uint16_t raw = 0;
    if (!readRegister(MAX17048::Register::Soc, raw))
        return false;
    const uint16_t value = static_cast<uint16_t>((raw & MAX17048::SOC_VALUE_MASK) >>
                                                 MAX17048::SOC_VALUE_SHIFT);
    percent = static_cast<float>(value) * MAX17048::SOC_LSB_PERCENT;
    return true;
}

bool Max17048Driver::readRatePercentPerHour(float &percentPerHour)
{
    uint16_t raw = 0;
    if (!readRegister(MAX17048::Register::Crate, raw))
        return false;
    const int16_t signedValue = static_cast<int16_t>((raw & MAX17048::CRATE_VALUE_MASK) >>
                                                     MAX17048::CRATE_VALUE_SHIFT);
    percentPerHour = static_cast<float>(signedValue) * MAX17048::CRATE_LSB_PERCENT_PER_HOUR;
    return true;
}

bool Max17048Driver::readDeviceVersion(uint16_t &version)
{
    uint16_t raw = 0;
    if (!readRegister(MAX17048::Register::Version, raw))
        return false;
    version = static_cast<uint16_t>((raw & MAX17048::VERSION_VALUE_MASK) >>
                                    MAX17048::VERSION_VALUE_SHIFT);
    return true;
}

bool Max17048Driver::readStatus(Max17048Status &status)
{
    uint16_t raw = 0;
    if (!readRegister(MAX17048::Register::Status, raw))
        return false;

    Max17048Status decoded;
    decoded.voltageResetAlertEnabled = (raw & MAX17048::STATUS_EN_VR_MASK) != 0;
    decoded.socChangeAlert = (raw & MAX17048::STATUS_SC_MASK) != 0;
    decoded.hibernate = (raw & MAX17048::STATUS_HD_MASK) != 0;
    decoded.voltageResetAlert = (raw & MAX17048::STATUS_VR_MASK) != 0;
    decoded.voltageLowAlert = (raw & MAX17048::STATUS_VL_MASK) != 0;
    decoded.voltageHighAlert = (raw & MAX17048::STATUS_VH_MASK) != 0;
    decoded.resetIndicator = (raw & MAX17048::STATUS_RI_MASK) != 0;
    status = decoded;
    return true;
}

bool Max17048Driver::setLowSocAlertThresholdPercent(uint8_t thresholdPercent)
{
    if (thresholdPercent < 1U || thresholdPercent > 32U)
        return false;

    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Config, current))
        return false;
    const uint16_t encoded = static_cast<uint16_t>(32U - thresholdPercent);
    const uint16_t updated = static_cast<uint16_t>(
        (current & static_cast<uint16_t>(~MAX17048::CONFIG_ATHD_MASK)) |
        ((encoded << MAX17048::CONFIG_ATHD_SHIFT) & MAX17048::CONFIG_ATHD_MASK));
    return writeRegister(MAX17048::Register::Config, updated);
}

bool Max17048Driver::setVoltageAlertThresholdsMillivolts(uint16_t lowMillivolts,
                                                          uint16_t highMillivolts)
{
    if (lowMillivolts > 5100U || highMillivolts > 5100U ||
        (lowMillivolts % 20U) != 0U || (highMillivolts % 20U) != 0U ||
        lowMillivolts > highMillivolts)
        return false;

    const uint16_t lowCode = static_cast<uint16_t>(lowMillivolts / 20U);
    const uint16_t highCode = static_cast<uint16_t>(highMillivolts / 20U);
    const uint16_t value = static_cast<uint16_t>(
        ((lowCode << MAX17048::VALRT_MIN_SHIFT) & MAX17048::VALRT_MIN_MASK) |
        ((highCode << MAX17048::VALRT_MAX_SHIFT) & MAX17048::VALRT_MAX_MASK));
    return writeRegister(MAX17048::Register::Valrt, value);
}

bool Max17048Driver::setVresetAlertEnabled(bool enabled)
{
    // STATUS flags are write-zero-to-clear. Write ones to all of them so this
    // configuration update cannot clear a pending or concurrently raised flag.
    const uint16_t value = static_cast<uint16_t>(MAX17048::STATUS_FLAG_MASK |
        (enabled ? MAX17048::STATUS_EN_VR_MASK : 0U));
    return writeRegisterRaw(static_cast<uint8_t>(MAX17048::Register::Status), value);
}

bool Max17048Driver::setRcomp(uint8_t rcomp, bool &changed)
{
    changed = false;
    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Config, current))
        return false;
    const uint16_t updated = static_cast<uint16_t>(
        (current & static_cast<uint16_t>(~MAX17048::CONFIG_RCOMP_MASK)) |
        (static_cast<uint16_t>(rcomp) << MAX17048::CONFIG_RCOMP_SHIFT));
    if (updated == current)
        return true;
    if (!writeRegister(MAX17048::Register::Config, updated))
        return false;
    changed = true;
    return true;
}

bool Max17048Driver::setVresetThresholdMillivolts(uint16_t millivolts)
{
    if (millivolts < 2280U || millivolts > 3480U ||
        ((millivolts - 2280U) % 40U) != 0U)
        return false;

    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::VresetId, current))
        return false;
    const uint16_t code = static_cast<uint16_t>(millivolts / 40U);
    const uint16_t thresholdBits = static_cast<uint16_t>(
        (code << MAX17048::VRESET_THRESHOLD_SHIFT) & MAX17048::VRESET_THRESHOLD_MASK);
    const uint16_t value = static_cast<uint16_t>(
        (current & static_cast<uint16_t>(~MAX17048::VRESET_THRESHOLD_MASK)) | thresholdBits);
    return writeRegisterRaw(static_cast<uint8_t>(MAX17048::Register::VresetId), value);
}

bool Max17048Driver::setVresetComparatorEnabled(bool enabled)
{
    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::VresetId, current))
        return false;
    uint16_t value = current;
    if (enabled)
        value = static_cast<uint16_t>(value & static_cast<uint16_t>(~MAX17048::VRESET_DISABLE_COMPARATOR_MASK));
    else
        value = static_cast<uint16_t>(value | MAX17048::VRESET_DISABLE_COMPARATOR_MASK);
    return writeRegisterRaw(static_cast<uint8_t>(MAX17048::Register::VresetId), value);
}

bool Max17048Driver::setSocChangeAlertEnabled(bool enabled)
{
    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Config, current))
        return false;
    uint16_t value = current;
    if (enabled)
        value = static_cast<uint16_t>(value | MAX17048::CONFIG_ALSC_MASK);
    else
        value = static_cast<uint16_t>(value & static_cast<uint16_t>(~MAX17048::CONFIG_ALSC_MASK));
    return writeRegister(MAX17048::Register::Config, value);
}

bool Max17048Driver::clearAlertOutput()
{
    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Config, current))
        return false;
    const uint16_t value = static_cast<uint16_t>(
        current & static_cast<uint16_t>(~MAX17048::CONFIG_ALRT_MASK));
    return writeRegister(MAX17048::Register::Config, value);
}

bool Max17048Driver::clearStatusFlag(Max17048StatusFlag flag)
{
    const uint16_t target = static_cast<uint16_t>(flag);
    switch (flag)
    {
    case Max17048StatusFlag::SocChange:
    case Max17048StatusFlag::Hibernate:
    case Max17048StatusFlag::VoltageReset:
    case Max17048StatusFlag::VoltageLow:
    case Max17048StatusFlag::VoltageHigh:
    case Max17048StatusFlag::ResetIndicator:
        break;
    default:
        return false;
    }

    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Status, current))
        return false;
    const uint16_t value = static_cast<uint16_t>(
        (current & MAX17048::STATUS_EN_VR_MASK) |
        (MAX17048::STATUS_FLAG_MASK & static_cast<uint16_t>(~target)));
    return writeRegisterRaw(static_cast<uint8_t>(MAX17048::Register::Status), value);
}

bool Max17048Driver::setHibernateThresholds(float entryRatePercentPerHour,
                                             float exitVoltageDifferenceMillivolts)
{
    uint8_t hibernateCode = 0;
    uint8_t activeCode = 0;
    if (!encodeThreshold(entryRatePercentPerHour,
                         MAX17048::HIBRT_HIB_THR_LSB_PERCENT_PER_HOUR,
                         hibernateCode) ||
        !encodeThreshold(exitVoltageDifferenceMillivolts,
                         MAX17048::HIBRT_ACT_THR_LSB_MILLIVOLTS,
                         activeCode))
        return false;

    const uint16_t value = static_cast<uint16_t>(
        ((static_cast<uint16_t>(hibernateCode) << MAX17048::HIBRT_HIB_THR_SHIFT) &
         MAX17048::HIBRT_HIB_THR_MASK) |
        ((static_cast<uint16_t>(activeCode) << MAX17048::HIBRT_ACT_THR_SHIFT) &
         MAX17048::HIBRT_ACT_THR_MASK));
    return writeRegister(MAX17048::Register::Hibrt, value);
}

Max17048CommandResult Max17048Driver::requestQuickStart()
{
    uint16_t current = 0;
    if (!readRegister(MAX17048::Register::Mode, current))
        return Max17048CommandResult::TransportError;
    const uint16_t value = static_cast<uint16_t>(current | MAX17048::MODE_QUICK_START_MASK);
    const BoardI2C::Write16Result result = BoardI2C::write16BEWithResult(
        ADDRESS, static_cast<uint8_t>(MAX17048::Register::Mode), value);
    return commandResult(result, false);
}

Max17048CommandResult Max17048Driver::requestPowerOnReset()
{
    const BoardI2C::Write16Result result = BoardI2C::write16BEWithResult(
        ADDRESS, static_cast<uint8_t>(MAX17048::Register::Command), MAX17048::CMD_POR_VALUE);
    return commandResult(result, true);
}
