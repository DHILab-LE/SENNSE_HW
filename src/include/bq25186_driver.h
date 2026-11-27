#ifndef BQ25186_DRIVER_H
#define BQ25186_DRIVER_H

#include <stdint.h>
#include "bq25186_registers.h"

struct ChargerReading
{
    bool valid = false;
    uint8_t status0 = 0;
    uint8_t status1 = 0;
    uint8_t flags = 0;
    uint8_t deferredFlags = 0; ///< Previously consumed FLAG0 events, not current snapshot state.
    uint8_t chargeState = 0;
    bool inputPowerGood = false;
    bool fault = false;
};

/** @brief Non-destructive live status decoded from STAT0. */
struct Bq25186LiveStatus
{
    BQ25186::ChargeStatus chargeState = BQ25186::ChargeStatus::NotCharging;
    bool thermistorOpenOrBatteryBelowHalt = false;
    bool inputCurrentLimitActive = false;
    bool vdppmActive = false;
    bool vindpmActive = false;
    bool thermalRegulationActive = false;
    bool externalPowerGood = false;
};

/** @brief STAT1 snapshot; the read consumes RC flags, but the timer fault condition needs CE toggle to clear. */
struct Bq25186Status1Snapshot
{
    bool inputOvervoltageActive = false;
    bool batteryUndervoltageLockoutActive = false;
    BQ25186::TsStatus thermistorStatus = BQ25186::TsStatus::Normal;
    bool safetyTimerExpiredFlag = false;
    bool wake1Flag = false;
    bool wake2Flag = false;
};

/** @brief Detailed FLAG0 snapshot; reading FLAG0 clears every returned flag. */
struct Bq25186Flags
{
    bool thermistorFault = false;
    bool inputCurrentLimitEvent = false;
    bool vdppmEvent = false;
    bool vindpmEvent = false;
    bool thermalRegulationEvent = false;
    bool inputOvervoltageFault = false;
    bool batteryUndervoltageFault = false;
    bool batteryOvercurrentFault = false;
};

/** @brief Current values for the supported, unambiguous configuration fields. */
struct Bq25186Configuration
{
    uint16_t chargeVoltageMillivolts = 0;
    uint16_t fastChargeCurrentMilliamps = 0;
    bool chargingDisabled = false;
    BQ25186::PrechargeMultiplier prechargeMultiplier = BQ25186::PrechargeMultiplier::TwiceTermination;
    BQ25186::TerminationCurrent terminationCurrent = BQ25186::TerminationCurrent::Disabled;
    BQ25186::ThermalRegulation thermalRegulation = BQ25186::ThermalRegulation::Celsius100;
    BQ25186::PrechargeVoltage prechargeVoltage = BQ25186::PrechargeVoltage::Volts3_0;
    BQ25186::RechargeVoltage rechargeThreshold = BQ25186::RechargeVoltage::Millivolts100;
    BQ25186::SafetyTimer safetyTimer = BQ25186::SafetyTimer::Hours3;
    BQ25186::WatchdogSelection watchdog = BQ25186::WatchdogSelection::Seconds160Default;
    BQ25186::InputCurrentLimit inputCurrentLimit = BQ25186::InputCurrentLimit::Milliamp50;
    BQ25186::SysRegulation sysRegulation = BQ25186::SysRegulation::BatteryTracking;
    BQ25186::SysMode sysMode = BQ25186::SysMode::VinOrBattery;
    BQ25186::TsHotThreshold thermistorHotThreshold = BQ25186::TsHotThreshold::Celsius60;
    BQ25186::TsColdThreshold thermistorColdThreshold = BQ25186::TsColdThreshold::Celsius0;
    bool thermistorAutoFunctionEnabled = true;
    bool thermistorWarmRegionEnabled = true;
    bool thermistorCoolRegionEnabled = true;
    bool thermistorChargeCurrentReducedTo20Percent = false;
    bool thermistorWarmVoltageReductionTo200Millivolts = false;
    bool safetyTimerSlowEnabled = false;
};

/** @brief State of the four interrupt mask bits in MASK_ID. */
struct Bq25186InterruptMasks
{
    bool thermistorMasked = false;
    bool thermalRegulationMasked = true;
    bool batteryFaultMasked = false;
    bool powerGoodMasked = false;
};

/** @brief I2C command transport result; ACK does not verify the resulting device state. */
enum class Bq25186CommandResult : uint8_t
{
    TransportError,
    AcknowledgedExecutionUnverified
};

enum class Bq25186Interrupt : uint8_t
{
    Thermistor,
    ThermalRegulation,
    BatteryFault,
    PowerGood
};

/**
 * @brief Typed and high-level BQ25186 interface.
 * @note Caller must select charge/profile values compatible with the installed cell and power design.
 *       No automatic battery policy or chemistry inference is applied.
 */
class Bq25186Driver
{
public:
    static constexpr uint8_t ADDRESS = BQ25186::I2C_ADDRESS_7BIT;

    bool begin(uint16_t chargeVoltageMv = 4200U, uint16_t chargeCurrentMa = 100U);
    bool read(ChargerReading &reading, bool clearFlags = true);

    /** @brief Read current VIN, charge, and regulation-loop status from STAT0; no flags are cleared. False means I2C failure. */
    bool readLiveStatus(Bq25186LiveStatus &status);

    /** @brief Read STAT1 once; consumes RC flags. SAFETY_TMR_FAULT condition itself clears only after CE toggle. */
    bool readAndClearStatus1(Bq25186Status1Snapshot &snapshot);

    /** @brief Read FLAG0 exactly once; this read clears all returned event/fault flags. False means I2C failure. */
    bool readAndClearFlags(Bq25186Flags &flags);

    /** @brief Read the read-only four-bit Device_ID from MASK_ID without changing masks; false means I2C failure. */
    bool readDeviceId(uint8_t &deviceId);

    /** @brief Read supported configuration fields; no read-to-clear register is accessed. False means I2C failure. */
    bool readConfiguration(Bq25186Configuration &configuration);

    /** @brief Read current interrupt mask states from MASK_ID without side effects; false means I2C failure. */
    bool readInterruptMasks(Bq25186InterruptMasks &masks);

    /**
     * @brief Set battery charge regulation voltage in mV (3500 to 4650, 10 mV steps).
     * @return false for an invalid value or I2C failure; invalid input causes no write.
     * @warning Select only a voltage compatible with the installed cell.
     * @note RMW changes VBATREG only and preserves VBAT_CTRL bit 7 without interpreting it.
     */
    bool setChargeVoltageMillivolts(uint16_t millivolts);

    /**
     * @brief Set fast charge current in mA (5-35 in 1 mA steps, or 40-1000 in 10 mA steps).
     * @return false for a gap/out-of-range value or I2C failure; invalid input causes no write.
     * @warning Select only a current compatible with the installed cell and power design.
     * @note RMW changes ICHG only and preserves CHG_DIS.
     */
    bool setFastChargeCurrentMilliamps(uint16_t milliamps);

    /** @brief Enable/disable battery charging via ICHG_CTRL.CHG_DIS; false means enabled, return false means I2C failure. */
    bool setChargingEnabled(bool enabled);

    /**
     * @brief Set precharge current to 2x termination or 1x termination (CHARGECTRL0.IPRECHG).
     * @return false for an invalid enum value or I2C failure; no write for invalid input.
     * @warning Check the resulting charge profile against the installed cell specification.
     */
    bool setPrechargeMultiplier(BQ25186::PrechargeMultiplier multiplier);

    /** @brief Set CHARGECTRL0.ITERM to disabled, 5%, 10%, or 20% of ICHG; false indicates invalid enum/I2C failure. */
    bool setTerminationCurrent(BQ25186::TerminationCurrent termination);

    /** @brief Set IC_CTRL.VLOWV_SEL to a 3.0 V or 2.8 V precharge transition; false indicates invalid enum/I2C failure. */
    bool setPrechargeVoltage(BQ25186::PrechargeVoltage voltage);

    /** @brief Set IC_CTRL.VRCH to 100 mV or 200 mV below VBATREG; false indicates invalid enum/I2C failure. */
    bool setRechargeThreshold(BQ25186::RechargeVoltage threshold);

    /**
     * @brief Set TMR_ILIM.ILIM to 50/100/200/300/400/500/665/1050 mA.
     * @return false for an unsupported value or I2C failure; unsupported values cause no write.
     */
    bool setInputCurrentLimitMilliamps(uint16_t milliamps);

    /** @brief Set IC_CTRL.SAFETY_TIMER to 3/6/12 hours or disabled; false indicates invalid enum/I2C failure. */
    bool setSafetyTimer(BQ25186::SafetyTimer timer);

    /** @brief Set IC_CTRL.WATCHDOG_SEL to 160 s default, 160 s reset, 40 s reset, or disabled; false indicates invalid enum/I2C failure. */
    bool setWatchdog(BQ25186::WatchdogSelection watchdog);

    /** @brief Set CHARGECTRL0.THERM_REG to 100/80/60 C or disabled; false indicates invalid enum/I2C failure. */
    bool setThermalRegulation(BQ25186::ThermalRegulation regulation);

    /** @brief Enable/disable IC_CTRL.2XTMR_EN; false indicates I2C failure. */
    bool setSafetyTimerSlowEnabled(bool enabled);

    /** @brief Set SYS regulation to battery tracking or 4.4-4.9 V; ambiguous code 7 is rejected. */
    bool setSysRegulation(BQ25186::SysRegulation regulation);

    /** @brief Set SYS_REG.SYS_MODE; preserves reserved bit 4 and reports invalid enum/I2C failure as false. */
    bool setSysMode(BQ25186::SysMode mode);

    /** @brief Set TS_CONTROL.HOT/COLD thresholds from documented enums; invalid enum/I2C failure returns false. */
    bool setThermistorThresholds(BQ25186::TsHotThreshold hot, BQ25186::TsColdThreshold cold);

    /** @brief Enable/disable IC_CTRL.TS_EN; TS monitoring remains active either way. False indicates I2C failure. */
    bool setThermistorAutoFunctionEnabled(bool enabled);

    /** @brief Set TS_CONTROL.TS_ICHG: true selects 0.2x, false selects 0.5x ICHG; false return means I2C failure. */
    bool setThermistorChargeCurrentReducedTo20Percent(bool enabled);

    /** @brief Set TS_CONTROL.TS_VRCG: true selects VBATREG-200 mV, false selects -100 mV; false return means I2C failure. */
    bool setThermistorWarmVoltageReductionTo200Millivolts(bool enabled);

    /** @brief Enable/disable TS_CONTROL.TS_WARM (bit 1 disables); false return indicates I2C failure. */
    bool setThermistorWarmRegionEnabled(bool enabled);

    /** @brief Enable/disable TS_CONTROL.TS_COOL (bit 2 disables); false return indicates I2C failure. */
    bool setThermistorCoolRegionEnabled(bool enabled);

    /** @brief Set one MASK_ID interrupt; true masks and false enables. Invalid enum/I2C failure returns false. */
    bool setInterruptMasked(Bq25186Interrupt interrupt, bool masked);

    /**
     * @brief Enter ship mode. ACK confirms only the I2C write, not mode entry.
     * @warning Hardware-sensitive: SYS is disconnected; wake by valid VIN or holding TSMR low for tSHIPWAKE.
     */
    Bq25186CommandResult enterShipMode();

    /**
     * @brief Enter shutdown mode. ACK confirms only the I2C write, not mode entry.
     * @warning Hardware-sensitive: SYS is disconnected; wake is by adapter/VIN insertion, not TSMR button.
     */
    Bq25186CommandResult enterShutdownMode();

    /** @brief Request the software reset; registers return to defaults and completion is not verified. */
    Bq25186CommandResult requestSoftwareReset();

    /** @brief Request the hardware reset/power cycle; SYS is interrupted and completion is not verified. */
    Bq25186CommandResult requestHardwareReset();

    /**
     * @brief Read a typed BQ25186 register as its raw 8-bit value.
     * @param reg Register-map entry.
     * @param value Receives the unconverted register byte on success.
     * @return true on successful I2C transfer; false for unsupported entries or I2C failure.
     * @warning STAT1 contains read-to-clear status fields; reading it may clear
     *          those fields. FLAG0 is read-to-clear in its entirety. This API
     *          performs exactly one read and no validation reread.
     */
    bool readRegister(BQ25186::Register reg, uint8_t &value);

    /**
     * @brief Write a raw byte to a normal typed RW register.
     * @param reg Register-map entry.
     * @param value Complete raw register byte; no fields are encoded implicitly.
     * @return true on successful I2C transfer; false for RO, mixed,
     *         read-to-clear, reserved/unsupported entries or I2C failure.
     * @warning This writes the complete register. Do not invent values for
     *          reserved bits. SHIP_RST writes can reset, shut down, or enter
     *          ship mode. The documented datasheet discrepancies remain
     *          unresolved and are not interpreted by this API.
     */
    bool writeRegister(BQ25186::Register reg, uint8_t value);

    /**
     * @brief Reads a raw register offset.
     * @param registerAddress Device register offset, not the I2C slave address.
     * @param value Receives the raw register byte.
     * @return true on successful I2C transfer, otherwise false.
     * @warning Reserved addresses are not a supported API. This function does
     *          not validate access class or prevent read-to-clear side effects.
     */
    bool readRegisterRaw(uint8_t registerAddress, uint8_t &value);

    /**
     * @brief Writes a raw register offset.
     * @param registerAddress Device register offset, not the I2C slave address.
     * @param value Complete raw register byte.
     * @return I2C transport acknowledgement status.
     * @warning Reserved addresses are not a supported API and must not be
     *          written. No access-class or reserved-bit validation is performed;
     *          writes may change charging, power, reset, or ship-mode behavior.
     */
    bool writeRegisterRaw(uint8_t registerAddress, uint8_t value);

private:
    // Read-to-clear FLAG0 events retained when a later transaction fails.
    uint8_t pendingFlags_ = 0U;
};

#endif // BQ25186_DRIVER_H
