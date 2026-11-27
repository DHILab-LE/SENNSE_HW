#include "bq25186_driver.h"

#include "i2c_bus.h"

namespace
{
bool updateRwField(Bq25186Driver &driver, BQ25186::Register reg, uint8_t mask, uint8_t value)
{
    uint8_t current = 0;
    if (!driver.readRegister(reg, current))
        return false;
    const uint8_t updated = static_cast<uint8_t>(
        (current & static_cast<uint8_t>(~mask)) | (value & mask));
    return driver.writeRegister(reg, updated);
}

Bq25186CommandResult commandResult(bool acknowledged)
{
    return acknowledged ? Bq25186CommandResult::AcknowledgedExecutionUnverified
                        : Bq25186CommandResult::TransportError;
}

Bq25186CommandResult requestShipResetAction(Bq25186Driver &driver, uint8_t action)
{
    uint8_t current = 0;
    if (!driver.readRegister(BQ25186::Register::ShipRst, current))
        return Bq25186CommandResult::TransportError;

    const uint8_t commandMask = static_cast<uint8_t>(
        BQ25186::SHIP_RST_REG_RST_MASK | BQ25186::SHIP_RST_EN_RST_SHIP_MASK);
    const uint8_t value = static_cast<uint8_t>(
        (current & static_cast<uint8_t>(~commandMask)) |
        ((action << BQ25186::SHIP_RST_EN_RST_SHIP_SHIFT) & BQ25186::SHIP_RST_EN_RST_SHIP_MASK));
    return commandResult(driver.writeRegister(BQ25186::Register::ShipRst, value));
}
} // namespace

bool Bq25186Driver::begin(uint16_t chargeVoltageMv, uint16_t chargeCurrentMa)
{
    if (!BoardI2C::probe(ADDRESS))
        return false;

    // Disable the I2C watchdog (WATCHDOG_SEL = 11). The host sleeps for longer
    // than any watchdog period and would not refresh it; on expiry the charger
    // would return to its default charge settings.
    uint8_t icCtrl = 0;
    constexpr uint8_t icCtrlRegister = static_cast<uint8_t>(BQ25186::Register::IcCtrl);
    if (!BoardI2C::read8(ADDRESS, icCtrlRegister, icCtrl))
        return false;
    constexpr uint8_t watchdogDisabled = static_cast<uint8_t>(BQ25186::WatchdogSelection::Disabled);
    const uint8_t watchdogMask = static_cast<uint8_t>(BQ25186::IC_CTRL_WATCHDOG_SEL_MASK <<
                                                       BQ25186::IC_CTRL_WATCHDOG_SEL_SHIFT);
    const uint8_t watchdogValue = static_cast<uint8_t>(watchdogDisabled << BQ25186::IC_CTRL_WATCHDOG_SEL_SHIFT);
    if (!BoardI2C::write8(ADDRESS, icCtrlRegister,
                          static_cast<uint8_t>((icCtrl & static_cast<uint8_t>(~watchdogMask)) | watchdogValue)))
        return false;

    constexpr uint16_t voltageMinMv = BQ25186::VBAT_CTRL_BASE_MILLIVOLTS;
    constexpr uint16_t voltageMaxMv = BQ25186::VBAT_CTRL_BASE_MILLIVOLTS +
                                      BQ25186::VBAT_CTRL_MAX_CODE * BQ25186::VBAT_CTRL_STEP_MILLIVOLTS;
    if (chargeVoltageMv < voltageMinMv)
        chargeVoltageMv = voltageMinMv;
    else if (chargeVoltageMv > voltageMaxMv)
        chargeVoltageMv = voltageMaxMv;
    const uint8_t voltageCode = static_cast<uint8_t>((chargeVoltageMv - voltageMinMv) /
                                                     BQ25186::VBAT_CTRL_STEP_MILLIVOLTS);
    constexpr uint8_t vbatCtrlRegister = static_cast<uint8_t>(BQ25186::Register::VbatCtrl);
    if (!BoardI2C::write8(ADDRESS, vbatCtrlRegister,
                          static_cast<uint8_t>(voltageCode & BQ25186::VBAT_CTRL_VBATREG_MASK)))
        return false;

    uint8_t currentCode = 0;
    if (chargeCurrentMa <= BQ25186::ICHG_CTRL_LOW_RANGE_MAX_MA)
    {
        if (chargeCurrentMa < BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA)
            chargeCurrentMa = BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA;
        currentCode = static_cast<uint8_t>(chargeCurrentMa - BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA);
    }
    else
    {
        if (chargeCurrentMa < BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA)
            chargeCurrentMa = BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA;
        else if (chargeCurrentMa > BQ25186::ICHG_CTRL_MAX_MA)
            chargeCurrentMa = BQ25186::ICHG_CTRL_MAX_MA;
        currentCode = static_cast<uint8_t>(BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_CODE +
                                           ((chargeCurrentMa - BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA) /
                                            BQ25186::ICHG_CTRL_HIGH_RANGE_STEP_MA));
    }
    constexpr uint8_t ichgCtrlRegister = static_cast<uint8_t>(BQ25186::Register::IchgCtrl);
    return BoardI2C::write8(ADDRESS, ichgCtrlRegister,
                            static_cast<uint8_t>(currentCode & BQ25186::ICHG_CTRL_ICHG_MASK));
}

bool Bq25186Driver::read(ChargerReading &reading, bool clearFlags)
{
    reading = ChargerReading{};
    constexpr uint8_t stat0Register = static_cast<uint8_t>(BQ25186::Register::Stat0);
    constexpr uint8_t stat1Register = static_cast<uint8_t>(BQ25186::Register::Stat1);
    constexpr uint8_t flag0Register = static_cast<uint8_t>(BQ25186::Register::Flag0);
    uint8_t status0 = 0U;
    uint8_t status1 = 0U;
    uint8_t flags = 0U;
    if (!BoardI2C::read8(ADDRESS, stat0Register, status0))
        return false;

    if (clearFlags && !BoardI2C::read8(ADDRESS, flag0Register, flags))
        return false;

    if (!BoardI2C::read8(ADDRESS, stat1Register, status1))
    {
        if (clearFlags)
            // FLAG0 was consumed; retain its event bits for the next complete snapshot.
            pendingFlags_ = static_cast<uint8_t>(pendingFlags_ | flags);
        return false;
    }

    ChargerReading decoded;
    decoded.status0 = status0;
    decoded.status1 = status1;
    decoded.flags = flags;
    decoded.deferredFlags = pendingFlags_;
    pendingFlags_ = 0U;
    decoded.chargeState = static_cast<uint8_t>(
        (status0 & BQ25186::STAT0_CHG_STAT_MASK) >> BQ25186::STAT0_CHG_STAT_SHIFT);
    decoded.inputPowerGood = (status0 & BQ25186::STAT0_VIN_PGOOD_MASK) != 0U;
    decoded.fault = status1 != 0U || flags != 0U;
    decoded.valid = true;
    reading = decoded;
    return true;
}

bool Bq25186Driver::readRegister(BQ25186::Register reg, uint8_t &value)
{
    const BQ25186::Access access = BQ25186::registerAccess(reg);
    if (access == BQ25186::Access::Reserved || access == BQ25186::Access::WriteOnly)
        return false;
    return readRegisterRaw(static_cast<uint8_t>(reg), value);
}

bool Bq25186Driver::writeRegister(BQ25186::Register reg, uint8_t value)
{
    if (BQ25186::registerAccess(reg) != BQ25186::Access::ReadWrite)
        return false;
    return writeRegisterRaw(static_cast<uint8_t>(reg), value);
}

bool Bq25186Driver::readRegisterRaw(uint8_t registerAddress, uint8_t &value)
{
    return BoardI2C::read8(ADDRESS, registerAddress, value);
}

bool Bq25186Driver::writeRegisterRaw(uint8_t registerAddress, uint8_t value)
{
    return BoardI2C::write8(ADDRESS, registerAddress, value);
}

bool Bq25186Driver::readLiveStatus(Bq25186LiveStatus &status)
{
    uint8_t raw = 0;
    if (!readRegister(BQ25186::Register::Stat0, raw))
        return false;

    Bq25186LiveStatus decoded;
    decoded.thermistorOpenOrBatteryBelowHalt = (raw & BQ25186::STAT0_TS_OPEN_MASK) != 0U;
    decoded.chargeState = static_cast<BQ25186::ChargeStatus>(
        (raw & BQ25186::STAT0_CHG_STAT_MASK) >> BQ25186::STAT0_CHG_STAT_SHIFT);
    decoded.inputCurrentLimitActive = (raw & BQ25186::STAT0_ILIM_ACTIVE_MASK) != 0U;
    decoded.vdppmActive = (raw & BQ25186::STAT0_VDPPM_ACTIVE_MASK) != 0U;
    decoded.vindpmActive = (raw & BQ25186::STAT0_VINDPM_ACTIVE_MASK) != 0U;
    decoded.thermalRegulationActive = (raw & BQ25186::STAT0_THERMREG_ACTIVE_MASK) != 0U;
    decoded.externalPowerGood = (raw & BQ25186::STAT0_VIN_PGOOD_MASK) != 0U;
    status = decoded;
    return true;
}

bool Bq25186Driver::readAndClearStatus1(Bq25186Status1Snapshot &snapshot)
{
    uint8_t raw = 0;
    if (!readRegister(BQ25186::Register::Stat1, raw))
        return false;

    Bq25186Status1Snapshot decoded;
    decoded.inputOvervoltageActive = (raw & BQ25186::STAT1_VIN_OVP_MASK) != 0U;
    decoded.batteryUndervoltageLockoutActive = (raw & BQ25186::STAT1_BUVLO_MASK) != 0U;
    decoded.thermistorStatus = static_cast<BQ25186::TsStatus>(
        (raw & BQ25186::STAT1_TS_STAT_MASK) >> BQ25186::STAT1_TS_STAT_SHIFT);
    decoded.safetyTimerExpiredFlag = (raw & BQ25186::STAT1_SAFETY_TMR_FAULT_MASK) != 0U;
    decoded.wake1Flag = (raw & BQ25186::STAT1_WAKE1_MASK) != 0U;
    decoded.wake2Flag = (raw & BQ25186::STAT1_WAKE2_MASK) != 0U;
    snapshot = decoded;
    return true;
}

bool Bq25186Driver::readAndClearFlags(Bq25186Flags &flags)
{
    uint8_t raw = 0;
    if (!readRegister(BQ25186::Register::Flag0, raw))
        return false;

    Bq25186Flags decoded;
    decoded.thermistorFault = (raw & BQ25186::FLAG0_TS_FAULT_MASK) != 0U;
    decoded.inputCurrentLimitEvent = (raw & BQ25186::FLAG0_ILIM_ACTIVE_MASK) != 0U;
    decoded.vdppmEvent = (raw & BQ25186::FLAG0_VDPPM_ACTIVE_MASK) != 0U;
    decoded.vindpmEvent = (raw & BQ25186::FLAG0_VINDPM_ACTIVE_MASK) != 0U;
    decoded.thermalRegulationEvent = (raw & BQ25186::FLAG0_THERMREG_ACTIVE_MASK) != 0U;
    decoded.inputOvervoltageFault = (raw & BQ25186::FLAG0_VIN_OVP_FAULT_MASK) != 0U;
    decoded.batteryUndervoltageFault = (raw & BQ25186::FLAG0_BUVLO_FAULT_MASK) != 0U;
    decoded.batteryOvercurrentFault = (raw & BQ25186::FLAG0_BAT_OCP_FAULT_MASK) != 0U;
    flags = decoded;
    return true;
}

bool Bq25186Driver::readDeviceId(uint8_t &deviceId)
{
    uint8_t raw = 0;
    if (!readRegister(BQ25186::Register::MaskId, raw))
        return false;
    deviceId = static_cast<uint8_t>((raw & BQ25186::MASK_ID_DEVICE_ID_MASK) >>
                                    BQ25186::MASK_ID_DEVICE_ID_SHIFT);
    return true;
}

bool Bq25186Driver::readConfiguration(Bq25186Configuration &configuration)
{
    uint8_t vbatCtrl = 0;
    uint8_t ichgCtrl = 0;
    uint8_t chargeCtrl0 = 0;
    uint8_t icCtrl = 0;
    uint8_t tmrIlim = 0;
    uint8_t sysReg = 0;
    uint8_t tsControl = 0;
    if (!readRegister(BQ25186::Register::VbatCtrl, vbatCtrl) ||
        !readRegister(BQ25186::Register::IchgCtrl, ichgCtrl) ||
        !readRegister(BQ25186::Register::ChargeCtrl0, chargeCtrl0) ||
        !readRegister(BQ25186::Register::IcCtrl, icCtrl) ||
        !readRegister(BQ25186::Register::TmrIlim, tmrIlim) ||
        !readRegister(BQ25186::Register::SysReg, sysReg) ||
        !readRegister(BQ25186::Register::TsControl, tsControl))
        return false;

    Bq25186Configuration decoded;
    const uint8_t voltageCode = static_cast<uint8_t>(vbatCtrl & BQ25186::VBAT_CTRL_VBATREG_MASK);
    decoded.chargeVoltageMillivolts = static_cast<uint16_t>(
        BQ25186::VBAT_CTRL_BASE_MILLIVOLTS + voltageCode * BQ25186::VBAT_CTRL_STEP_MILLIVOLTS);

    const uint8_t currentCode = static_cast<uint8_t>(ichgCtrl & BQ25186::ICHG_CTRL_ICHG_MASK);
    if (currentCode <= (BQ25186::ICHG_CTRL_LOW_RANGE_MAX_MA - BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA))
    {
        decoded.fastChargeCurrentMilliamps = static_cast<uint16_t>(
            BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA + currentCode);
    }
    else
    {
        decoded.fastChargeCurrentMilliamps = static_cast<uint16_t>(
            BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA +
            (currentCode - BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_CODE) *
                BQ25186::ICHG_CTRL_HIGH_RANGE_STEP_MA);
    }
    decoded.chargingDisabled = (ichgCtrl & BQ25186::ICHG_CTRL_CHG_DIS_MASK) != 0U;
    decoded.prechargeMultiplier = static_cast<BQ25186::PrechargeMultiplier>(
        (chargeCtrl0 & BQ25186::CHARGECTRL0_IPRECHG_MASK) >> BQ25186::CHARGECTRL0_IPRECHG_SHIFT);
    decoded.terminationCurrent = static_cast<BQ25186::TerminationCurrent>(
        (chargeCtrl0 & BQ25186::CHARGECTRL0_ITERM_MASK) >> BQ25186::CHARGECTRL0_ITERM_SHIFT);
    decoded.thermalRegulation = static_cast<BQ25186::ThermalRegulation>(
        (chargeCtrl0 & BQ25186::CHARGECTRL0_THERM_REG_MASK) >> BQ25186::CHARGECTRL0_THERM_REG_SHIFT);
    decoded.prechargeVoltage = static_cast<BQ25186::PrechargeVoltage>(
        (icCtrl & BQ25186::IC_CTRL_VLOWV_SEL_MASK) >> BQ25186::IC_CTRL_VLOWV_SEL_SHIFT);
    decoded.rechargeThreshold = static_cast<BQ25186::RechargeVoltage>(
        (icCtrl & BQ25186::IC_CTRL_VRCH_MASK) >> BQ25186::IC_CTRL_VRCH_SHIFT);
    decoded.safetyTimerSlowEnabled = (icCtrl & BQ25186::IC_CTRL_2XTMR_EN_MASK) != 0U;
    decoded.safetyTimer = static_cast<BQ25186::SafetyTimer>(
        (icCtrl & BQ25186::IC_CTRL_SAFETY_TIMER_MASK) >> BQ25186::IC_CTRL_SAFETY_TIMER_SHIFT);
    decoded.watchdog = static_cast<BQ25186::WatchdogSelection>(
        (icCtrl & BQ25186::IC_CTRL_WATCHDOG_SEL_MASK) >> BQ25186::IC_CTRL_WATCHDOG_SEL_SHIFT);
    decoded.inputCurrentLimit = static_cast<BQ25186::InputCurrentLimit>(
        (tmrIlim & BQ25186::TMR_ILIM_ILIM_MASK) >> BQ25186::TMR_ILIM_ILIM_SHIFT);
    decoded.sysRegulation = static_cast<BQ25186::SysRegulation>(
        (sysReg & BQ25186::SYS_REG_CTRL_MASK) >> BQ25186::SYS_REG_CTRL_SHIFT);
    decoded.sysMode = static_cast<BQ25186::SysMode>(
        (sysReg & BQ25186::SYS_REG_MODE_MASK) >> BQ25186::SYS_REG_MODE_SHIFT);
    decoded.thermistorHotThreshold = static_cast<BQ25186::TsHotThreshold>(
        (tsControl & BQ25186::TS_CONTROL_TS_HOT_MASK) >> BQ25186::TS_CONTROL_TS_HOT_SHIFT);
    decoded.thermistorColdThreshold = static_cast<BQ25186::TsColdThreshold>(
        (tsControl & BQ25186::TS_CONTROL_TS_COLD_MASK) >> BQ25186::TS_CONTROL_TS_COLD_SHIFT);
    decoded.thermistorAutoFunctionEnabled = (icCtrl & BQ25186::IC_CTRL_TS_EN_MASK) != 0U;
    decoded.thermistorWarmRegionEnabled = (tsControl & BQ25186::TS_CONTROL_TS_WARM_MASK) == 0U;
    decoded.thermistorCoolRegionEnabled = (tsControl & BQ25186::TS_CONTROL_TS_COOL_MASK) == 0U;
    decoded.thermistorChargeCurrentReducedTo20Percent =
        (tsControl & BQ25186::TS_CONTROL_TS_ICHG_MASK) != 0U;
    decoded.thermistorWarmVoltageReductionTo200Millivolts =
        (tsControl & BQ25186::TS_CONTROL_TS_VRCG_MASK) != 0U;
    configuration = decoded;
    return true;
}

bool Bq25186Driver::readInterruptMasks(Bq25186InterruptMasks &masks)
{
    uint8_t raw = 0;
    if (!readRegister(BQ25186::Register::MaskId, raw))
        return false;
    Bq25186InterruptMasks decoded;
    decoded.thermistorMasked = (raw & BQ25186::MASK_ID_TS_INT_MASK) != 0U;
    decoded.thermalRegulationMasked = (raw & BQ25186::MASK_ID_TREG_INT_MASK) != 0U;
    decoded.batteryFaultMasked = (raw & BQ25186::MASK_ID_BAT_INT_MASK) != 0U;
    decoded.powerGoodMasked = (raw & BQ25186::MASK_ID_PG_INT_MASK) != 0U;
    masks = decoded;
    return true;
}

bool Bq25186Driver::setChargeVoltageMillivolts(uint16_t millivolts)
{
    const uint16_t maximum = static_cast<uint16_t>(
        BQ25186::VBAT_CTRL_BASE_MILLIVOLTS +
        BQ25186::VBAT_CTRL_MAX_CODE * BQ25186::VBAT_CTRL_STEP_MILLIVOLTS);
    if (millivolts < BQ25186::VBAT_CTRL_BASE_MILLIVOLTS || millivolts > maximum ||
        ((millivolts - BQ25186::VBAT_CTRL_BASE_MILLIVOLTS) % BQ25186::VBAT_CTRL_STEP_MILLIVOLTS) != 0U)
        return false;
    const uint8_t code = static_cast<uint8_t>(
        (millivolts - BQ25186::VBAT_CTRL_BASE_MILLIVOLTS) / BQ25186::VBAT_CTRL_STEP_MILLIVOLTS);
    return updateRwField(*this, BQ25186::Register::VbatCtrl,
                         BQ25186::VBAT_CTRL_VBATREG_MASK, code);
}

bool Bq25186Driver::setFastChargeCurrentMilliamps(uint16_t milliamps)
{
    uint8_t code = 0;
    if (milliamps >= BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA &&
        milliamps <= BQ25186::ICHG_CTRL_LOW_RANGE_MAX_MA)
    {
        code = static_cast<uint8_t>(milliamps - BQ25186::ICHG_CTRL_LOW_RANGE_BASE_MA);
    }
    else if (milliamps >= BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA &&
             milliamps <= BQ25186::ICHG_CTRL_MAX_MA &&
             ((milliamps - BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA) %
              BQ25186::ICHG_CTRL_HIGH_RANGE_STEP_MA) == 0U)
    {
        code = static_cast<uint8_t>(BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_CODE +
                                    (milliamps - BQ25186::ICHG_CTRL_HIGH_RANGE_BASE_MA) /
                                        BQ25186::ICHG_CTRL_HIGH_RANGE_STEP_MA);
    }
    else
    {
        return false;
    }
    return updateRwField(*this, BQ25186::Register::IchgCtrl,
                         BQ25186::ICHG_CTRL_ICHG_MASK, code);
}

bool Bq25186Driver::setChargingEnabled(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::IchgCtrl,
                         BQ25186::ICHG_CTRL_CHG_DIS_MASK,
                         enabled ? 0U : BQ25186::ICHG_CTRL_CHG_DIS_MASK);
}

bool Bq25186Driver::setPrechargeMultiplier(BQ25186::PrechargeMultiplier multiplier)
{
    const uint8_t value = static_cast<uint8_t>(multiplier);
    if (value > static_cast<uint8_t>(BQ25186::PrechargeMultiplier::EqualToTermination))
        return false;
    return updateRwField(*this, BQ25186::Register::ChargeCtrl0,
                         BQ25186::CHARGECTRL0_IPRECHG_MASK,
                         static_cast<uint8_t>(value << BQ25186::CHARGECTRL0_IPRECHG_SHIFT));
}

bool Bq25186Driver::setTerminationCurrent(BQ25186::TerminationCurrent termination)
{
    const uint8_t value = static_cast<uint8_t>(termination);
    if (value > static_cast<uint8_t>(BQ25186::TerminationCurrent::Percent20))
        return false;
    return updateRwField(*this, BQ25186::Register::ChargeCtrl0,
                         BQ25186::CHARGECTRL0_ITERM_MASK,
                         static_cast<uint8_t>(value << BQ25186::CHARGECTRL0_ITERM_SHIFT));
}

bool Bq25186Driver::setPrechargeVoltage(BQ25186::PrechargeVoltage voltage)
{
    const uint8_t value = static_cast<uint8_t>(voltage);
    if (value > static_cast<uint8_t>(BQ25186::PrechargeVoltage::Volts2_8))
        return false;
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_VLOWV_SEL_MASK,
                         static_cast<uint8_t>(value << BQ25186::IC_CTRL_VLOWV_SEL_SHIFT));
}

bool Bq25186Driver::setRechargeThreshold(BQ25186::RechargeVoltage threshold)
{
    const uint8_t value = static_cast<uint8_t>(threshold);
    if (value > static_cast<uint8_t>(BQ25186::RechargeVoltage::Millivolts200))
        return false;
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_VRCH_MASK,
                         static_cast<uint8_t>(value << BQ25186::IC_CTRL_VRCH_SHIFT));
}

bool Bq25186Driver::setInputCurrentLimitMilliamps(uint16_t milliamps)
{
    uint8_t code = 0;
    switch (milliamps)
    {
    case 50U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp50); break;
    case 100U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp100); break;
    case 200U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp200); break;
    case 300U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp300); break;
    case 400U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp400); break;
    case 500U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp500); break;
    case 665U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp665); break;
    case 1050U: code = static_cast<uint8_t>(BQ25186::InputCurrentLimit::Milliamp1050); break;
    default: return false;
    }
    return updateRwField(*this, BQ25186::Register::TmrIlim,
                         BQ25186::TMR_ILIM_ILIM_MASK,
                         static_cast<uint8_t>(code << BQ25186::TMR_ILIM_ILIM_SHIFT));
}

bool Bq25186Driver::setSafetyTimer(BQ25186::SafetyTimer timer)
{
    const uint8_t value = static_cast<uint8_t>(timer);
    if (value > static_cast<uint8_t>(BQ25186::SafetyTimer::Disabled))
        return false;
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_SAFETY_TIMER_MASK,
                         static_cast<uint8_t>(value << BQ25186::IC_CTRL_SAFETY_TIMER_SHIFT));
}

bool Bq25186Driver::setWatchdog(BQ25186::WatchdogSelection watchdog)
{
    const uint8_t value = static_cast<uint8_t>(watchdog);
    if (value > static_cast<uint8_t>(BQ25186::WatchdogSelection::Disabled))
        return false;
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_WATCHDOG_SEL_MASK,
                         static_cast<uint8_t>(value << BQ25186::IC_CTRL_WATCHDOG_SEL_SHIFT));
}

bool Bq25186Driver::setThermalRegulation(BQ25186::ThermalRegulation regulation)
{
    const uint8_t value = static_cast<uint8_t>(regulation);
    if (value > static_cast<uint8_t>(BQ25186::ThermalRegulation::Disabled))
        return false;
    return updateRwField(*this, BQ25186::Register::ChargeCtrl0,
                         BQ25186::CHARGECTRL0_THERM_REG_MASK,
                         static_cast<uint8_t>(value << BQ25186::CHARGECTRL0_THERM_REG_SHIFT));
}

bool Bq25186Driver::setSafetyTimerSlowEnabled(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_2XTMR_EN_MASK,
                         enabled ? BQ25186::IC_CTRL_2XTMR_EN_MASK : 0U);
}

bool Bq25186Driver::setSysRegulation(BQ25186::SysRegulation regulation)
{
    const uint8_t value = static_cast<uint8_t>(regulation);
    if (value > static_cast<uint8_t>(BQ25186::SysRegulation::Volts4_9))
        return false; // Code 7 has OVP-dependent behavior and is intentionally unsupported.
    return updateRwField(*this, BQ25186::Register::SysReg,
                         BQ25186::SYS_REG_CTRL_MASK,
                         static_cast<uint8_t>(value << BQ25186::SYS_REG_CTRL_SHIFT));
}

bool Bq25186Driver::setSysMode(BQ25186::SysMode mode)
{
    const uint8_t value = static_cast<uint8_t>(mode);
    if (value > static_cast<uint8_t>(BQ25186::SysMode::DisconnectedPulldown))
        return false;
    return updateRwField(*this, BQ25186::Register::SysReg,
                         BQ25186::SYS_REG_MODE_MASK,
                         static_cast<uint8_t>(value << BQ25186::SYS_REG_MODE_SHIFT));
}

bool Bq25186Driver::setThermistorThresholds(BQ25186::TsHotThreshold hot,
                                            BQ25186::TsColdThreshold cold)
{
    const uint8_t hotValue = static_cast<uint8_t>(hot);
    const uint8_t coldValue = static_cast<uint8_t>(cold);
    if (hotValue > static_cast<uint8_t>(BQ25186::TsHotThreshold::Celsius45) ||
        coldValue > static_cast<uint8_t>(BQ25186::TsColdThreshold::CelsiusMinus3))
        return false;
    const uint8_t mask = static_cast<uint8_t>(BQ25186::TS_CONTROL_TS_HOT_MASK |
                                               BQ25186::TS_CONTROL_TS_COLD_MASK);
    const uint8_t value = static_cast<uint8_t>(
        (hotValue << BQ25186::TS_CONTROL_TS_HOT_SHIFT) |
        (coldValue << BQ25186::TS_CONTROL_TS_COLD_SHIFT));
    return updateRwField(*this, BQ25186::Register::TsControl, mask, value);
}

bool Bq25186Driver::setThermistorAutoFunctionEnabled(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::IcCtrl,
                         BQ25186::IC_CTRL_TS_EN_MASK,
                         enabled ? BQ25186::IC_CTRL_TS_EN_MASK : 0U);
}

bool Bq25186Driver::setThermistorChargeCurrentReducedTo20Percent(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::TsControl,
                         BQ25186::TS_CONTROL_TS_ICHG_MASK,
                         enabled ? BQ25186::TS_CONTROL_TS_ICHG_MASK : 0U);
}

bool Bq25186Driver::setThermistorWarmVoltageReductionTo200Millivolts(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::TsControl,
                         BQ25186::TS_CONTROL_TS_VRCG_MASK,
                         enabled ? BQ25186::TS_CONTROL_TS_VRCG_MASK : 0U);
}

bool Bq25186Driver::setThermistorWarmRegionEnabled(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::TsControl,
                         BQ25186::TS_CONTROL_TS_WARM_MASK,
                         enabled ? 0U : BQ25186::TS_CONTROL_TS_WARM_MASK);
}

bool Bq25186Driver::setThermistorCoolRegionEnabled(bool enabled)
{
    return updateRwField(*this, BQ25186::Register::TsControl,
                         BQ25186::TS_CONTROL_TS_COOL_MASK,
                         enabled ? 0U : BQ25186::TS_CONTROL_TS_COOL_MASK);
}

bool Bq25186Driver::setInterruptMasked(Bq25186Interrupt interrupt, bool masked)
{
    uint8_t mask = 0;
    switch (interrupt)
    {
    case Bq25186Interrupt::Thermistor:
        mask = BQ25186::MASK_ID_TS_INT_MASK;
        break;
    case Bq25186Interrupt::ThermalRegulation:
        mask = BQ25186::MASK_ID_TREG_INT_MASK;
        break;
    case Bq25186Interrupt::BatteryFault:
        mask = BQ25186::MASK_ID_BAT_INT_MASK;
        break;
    case Bq25186Interrupt::PowerGood:
        mask = BQ25186::MASK_ID_PG_INT_MASK;
        break;
    default:
        return false;
    }

    uint8_t current = 0;
    if (!readRegister(BQ25186::Register::MaskId, current))
        return false;
    const uint8_t value = masked ? static_cast<uint8_t>(current | mask)
                                 : static_cast<uint8_t>(current & static_cast<uint8_t>(~mask));
    return writeRegisterRaw(static_cast<uint8_t>(BQ25186::Register::MaskId), value);
}

Bq25186CommandResult Bq25186Driver::enterShipMode()
{
    return requestShipResetAction(*this, static_cast<uint8_t>(BQ25186::ResetShipAction::ShipMode));
}

Bq25186CommandResult Bq25186Driver::enterShutdownMode()
{
    return requestShipResetAction(*this, static_cast<uint8_t>(BQ25186::ResetShipAction::Shutdown));
}

Bq25186CommandResult Bq25186Driver::requestSoftwareReset()
{
    uint8_t current = 0;
    if (!readRegister(BQ25186::Register::ShipRst, current))
        return Bq25186CommandResult::TransportError;
    const uint8_t value = static_cast<uint8_t>(
        (current & static_cast<uint8_t>(~(BQ25186::SHIP_RST_REG_RST_MASK |
                                          BQ25186::SHIP_RST_EN_RST_SHIP_MASK))) |
        BQ25186::SHIP_RST_REG_RST_MASK);
    return commandResult(writeRegister(BQ25186::Register::ShipRst, value));
}

Bq25186CommandResult Bq25186Driver::requestHardwareReset()
{
    return requestShipResetAction(*this, static_cast<uint8_t>(BQ25186::ResetShipAction::HardwareReset));
}
