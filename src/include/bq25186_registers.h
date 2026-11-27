#ifndef BQ25186_REGISTERS_H
#define BQ25186_REGISTERS_H

#include <stdint.h>

/**
 * @file bq25186_registers.h
 * @brief BQ25186 register map from Texas Instruments datasheet Rev. A.
 *
 * Definitions only: no I2C operations, runtime state, or driver behavior.
 * Reserved register offsets outside 0x00-0x0C are intentionally not named.
 */
namespace BQ25186
{
constexpr uint8_t I2C_ADDRESS_7BIT = 0x6AU;

enum class Access : uint8_t
{
    ReadOnly,
    ReadWrite,
    WriteOnly,
    WriteOneToClear,
    ReadToClear,
    Reserved,
    Mixed
};

/** @brief Every register listed in TI datasheet Rev. A Table 6-8. */
enum class Register : uint8_t
{
    Stat0 = 0x00U,       ///< STAT0, RO live charger/power status, reset X; SENNSE: READ.
    Stat1 = 0x01U,       ///< STAT1, RO status + RC flags, reset X; SENNSE: READ (read clears RC bits).
    Flag0 = 0x02U,       ///< FLAG0, all fields RC, reset X; SENNSE: READ (read-to-clear).
    VbatCtrl = 0x03U,    ///< VBAT_CTRL, RW battery voltage/GPO control, reset 0x46; SENNSE: written at start-up.
    IchgCtrl = 0x04U,    ///< ICHG_CTRL, RW charge current, reset 0x05; SENNSE: written at start-up.
    ChargeCtrl0 = 0x05U, ///< CHARGECTRL0, RW charge profile, reset 0x24; SENNSE: not used by the application.
    ChargeCtrl1 = 0x06U, ///< CHARGECTRL1, RW discharge/BUVLO/interrupt mask, reset 0x56; SENNSE: not used by the application.
    IcCtrl = 0x07U,      ///< IC_CTRL, RW timers/watchdog/charge controls, reset 0x84; SENNSE: read and written at start-up.
    TmrIlim = 0x08U,     ///< TMR_ILIM, RW pushbutton/wakeup/input limit, reset 0x4D; SENNSE: not used by the application.
    ShipRst = 0x09U,     ///< SHIP_RST, RW ship/shutdown/reset controls, reset 0x11; SENNSE: not used by the application.
    SysReg = 0x0AU,      ///< SYS_REG, RW SYS rail/power-path control, reset 0x42; SENNSE: not used by the application.
    TsControl = 0x0BU,   ///< TS_CONTROL, RW thermistor thresholds, reset 0x00; SENNSE: not used by the application.
    MaskId = 0x0CU       ///< MASK_ID, mixed RW interrupt masks + RO ID, reset 0x40; SENNSE: not used by the application.
};

/** @brief Register-level access metadata, including read-to-clear/mixed registers. */
inline Access registerAccess(Register reg)
{
    switch (reg)
    {
    case Register::Stat0:
        return Access::ReadOnly;
    case Register::Stat1:
    case Register::MaskId:
        return Access::Mixed;
    case Register::Flag0:
        return Access::ReadToClear;
    case Register::VbatCtrl:
    case Register::IchgCtrl:
    case Register::ChargeCtrl0:
    case Register::ChargeCtrl1:
    case Register::IcCtrl:
    case Register::TmrIlim:
    case Register::ShipRst:
    case Register::SysReg:
    case Register::TsControl:
        return Access::ReadWrite;
    }
    return Access::Reserved;
}

constexpr uint8_t REGISTER_BYTES = 1U;
constexpr uint8_t REGISTER_COUNT = 13U;
constexpr uint8_t REGISTER_FIRST = 0x00U;
constexpr uint8_t REGISTER_LAST = 0x0CU;

// STAT0 (0x00), RO, reset value is unspecified (X) in the datasheet.
constexpr uint8_t STAT0_TS_OPEN_MASK = 0x80U;
constexpr uint8_t STAT0_TS_OPEN_SHIFT = 7U;
constexpr uint8_t STAT0_CHG_STAT_MASK = 0x60U;
constexpr uint8_t STAT0_CHG_STAT_SHIFT = 5U;
constexpr uint8_t STAT0_ILIM_ACTIVE_MASK = 0x10U;
constexpr uint8_t STAT0_ILIM_ACTIVE_SHIFT = 4U;
constexpr uint8_t STAT0_VDPPM_ACTIVE_MASK = 0x08U;
constexpr uint8_t STAT0_VDPPM_ACTIVE_SHIFT = 3U;
constexpr uint8_t STAT0_VINDPM_ACTIVE_MASK = 0x04U;
constexpr uint8_t STAT0_VINDPM_ACTIVE_SHIFT = 2U;
constexpr uint8_t STAT0_THERMREG_ACTIVE_MASK = 0x02U;
constexpr uint8_t STAT0_THERMREG_ACTIVE_SHIFT = 1U;
constexpr uint8_t STAT0_VIN_PGOOD_MASK = 0x01U;
constexpr uint8_t STAT0_VIN_PGOOD_SHIFT = 0U;
enum class ChargeStatus : uint8_t
{
    NotCharging = 0U,
    ConstantCurrent = 1U,
    ConstantVoltage = 2U,
    DoneOrDisabled = 3U
};
enum class PrechargeMultiplier : uint8_t { TwiceTermination = 0U, EqualToTermination = 1U };

// STAT1 (0x01), mixed RO and RC fields; reset/default byte is X.
constexpr uint8_t STAT1_VIN_OVP_MASK = 0x80U;
constexpr uint8_t STAT1_VIN_OVP_SHIFT = 7U;
constexpr uint8_t STAT1_BUVLO_MASK = 0x40U;
constexpr uint8_t STAT1_BUVLO_SHIFT = 6U;
constexpr uint8_t STAT1_RESERVED_MASK = 0x20U;
constexpr uint8_t STAT1_TS_STAT_MASK = 0x18U;
constexpr uint8_t STAT1_TS_STAT_SHIFT = 3U;
constexpr uint8_t STAT1_SAFETY_TMR_FAULT_MASK = 0x04U;
constexpr uint8_t STAT1_SAFETY_TMR_FAULT_SHIFT = 2U;
constexpr uint8_t STAT1_WAKE1_MASK = 0x02U;
constexpr uint8_t STAT1_WAKE1_SHIFT = 1U;
constexpr uint8_t STAT1_WAKE2_MASK = 0x01U;
constexpr uint8_t STAT1_WAKE2_SHIFT = 0U;
enum class TsStatus : uint8_t
{
    Normal = 0U,
    ChargingSuspended = 1U,
    CoolCurrentReduced = 2U,
    WarmVoltageReduced = 3U
};

// FLAG0 (0x02), all fields RC (read-to-clear); reset/default byte is X.
constexpr uint8_t FLAG0_TS_FAULT_MASK = 0x80U;
constexpr uint8_t FLAG0_TS_FAULT_SHIFT = 7U;
constexpr uint8_t FLAG0_ILIM_ACTIVE_MASK = 0x40U;
constexpr uint8_t FLAG0_ILIM_ACTIVE_SHIFT = 6U;
constexpr uint8_t FLAG0_VDPPM_ACTIVE_MASK = 0x20U;
constexpr uint8_t FLAG0_VDPPM_ACTIVE_SHIFT = 5U;
constexpr uint8_t FLAG0_VINDPM_ACTIVE_MASK = 0x10U;
constexpr uint8_t FLAG0_VINDPM_ACTIVE_SHIFT = 4U;
constexpr uint8_t FLAG0_THERMREG_ACTIVE_MASK = 0x08U;
constexpr uint8_t FLAG0_THERMREG_ACTIVE_SHIFT = 3U;
constexpr uint8_t FLAG0_VIN_OVP_FAULT_MASK = 0x04U;
constexpr uint8_t FLAG0_VIN_OVP_FAULT_SHIFT = 2U;
constexpr uint8_t FLAG0_BUVLO_FAULT_MASK = 0x02U;
constexpr uint8_t FLAG0_BUVLO_FAULT_SHIFT = 1U;
constexpr uint8_t FLAG0_BAT_OCP_FAULT_MASK = 0x01U;
constexpr uint8_t FLAG0_BAT_OCP_FAULT_SHIFT = 0U;

// VBAT_CTRL (0x03), RW, reset 0x46. VBATREG[mV] = 3500 + code * 10.
// TI Rev. A Figure 6-16 labels bit 7 RESERVED, while Table 6-13 defines
// PG_MODE at bit 7; the field definition is represented here, with no reserved
// mask asserted for that bit pending resolution of the datasheet discrepancy.
constexpr uint8_t VBAT_CTRL_PG_MODE_MASK = 0x80U;
constexpr uint8_t VBAT_CTRL_PG_MODE_SHIFT = 7U;
constexpr uint8_t VBAT_CTRL_VBATREG_MASK = 0x7FU;
constexpr uint8_t VBAT_CTRL_VBATREG_SHIFT = 0U;
constexpr uint8_t VBAT_CTRL_RESET = 0x46U;
constexpr uint16_t VBAT_CTRL_BASE_MILLIVOLTS = 3500U;
constexpr uint16_t VBAT_CTRL_STEP_MILLIVOLTS = 10U;
constexpr uint8_t VBAT_CTRL_MAX_CODE = 0x73U; // 4.65V maximum per datasheet.

// ICHG_CTRL (0x04), RW, reset 0x05. Encoded current is in mA.
constexpr uint8_t ICHG_CTRL_CHG_DIS_MASK = 0x80U;
constexpr uint8_t ICHG_CTRL_CHG_DIS_SHIFT = 7U;
constexpr uint8_t ICHG_CTRL_ICHG_MASK = 0x7FU;
constexpr uint8_t ICHG_CTRL_ICHG_SHIFT = 0U;
constexpr uint8_t ICHG_CTRL_RESET = 0x05U;
constexpr uint16_t ICHG_CTRL_LOW_RANGE_MAX_MA = 35U;
constexpr uint16_t ICHG_CTRL_LOW_RANGE_BASE_MA = 5U;
constexpr uint16_t ICHG_CTRL_HIGH_RANGE_BASE_MA = 40U;
constexpr uint8_t ICHG_CTRL_HIGH_RANGE_BASE_CODE = 31U;
constexpr uint16_t ICHG_CTRL_HIGH_RANGE_STEP_MA = 10U;
constexpr uint16_t ICHG_CTRL_MAX_MA = 1000U;

// CHARGECTRL0 (0x05), RW, reset 0x24. Figure 6-18 labels bit 7 RESERVED,
// whereas Table 6-15 describes EN_FC_MODE at bit 7; constants follow the
// detailed field-description table. The VINDPM reset encoding also conflicts
// with the reset byte; see the note after CHARGECTRL0_RESET.
constexpr uint8_t CHARGECTRL0_EN_FC_MODE_MASK = 0x80U;
constexpr uint8_t CHARGECTRL0_EN_FC_MODE_SHIFT = 7U;
constexpr uint8_t CHARGECTRL0_IPRECHG_MASK = 0x40U;
constexpr uint8_t CHARGECTRL0_IPRECHG_SHIFT = 6U;
constexpr uint8_t CHARGECTRL0_ITERM_MASK = 0x30U;
constexpr uint8_t CHARGECTRL0_ITERM_SHIFT = 4U;
constexpr uint8_t CHARGECTRL0_VINDPM_MASK = 0x0CU;
constexpr uint8_t CHARGECTRL0_VINDPM_SHIFT = 2U;
constexpr uint8_t CHARGECTRL0_THERM_REG_MASK = 0x03U;
constexpr uint8_t CHARGECTRL0_THERM_REG_SHIFT = 0U;
constexpr uint8_t CHARGECTRL0_RESET = 0x24U;
// The byte reset (0x24) decodes VINDPM as 01, while Table 6-15 lists the
// VINDPM field reset as 00. No field-reset constant is provided for that field.
enum class TerminationCurrent : uint8_t { Disabled = 0U, Percent5 = 1U, Percent10 = 2U, Percent20 = 3U };
enum class VindpmLevel : uint8_t { BatteryPlus300mV = 0U, Volts4_5 = 1U, Volts4_7 = 2U, Disabled = 3U };
enum class ThermalRegulation : uint8_t { Celsius100 = 0U, Celsius80 = 1U, Celsius60 = 2U, Disabled = 3U };

// CHARGECTRL1 (0x06), RW, reset 0x56.
constexpr uint8_t CHARGECTRL1_IBAT_OCP_MASK = 0xC0U;
constexpr uint8_t CHARGECTRL1_IBAT_OCP_SHIFT = 6U;
constexpr uint8_t CHARGECTRL1_BUVLO_MASK = 0x38U;
constexpr uint8_t CHARGECTRL1_BUVLO_SHIFT = 3U;
constexpr uint8_t CHARGECTRL1_CHG_STATUS_INT_MASK = 0x04U;
constexpr uint8_t CHARGECTRL1_CHG_STATUS_INT_SHIFT = 2U;
constexpr uint8_t CHARGECTRL1_ILIM_INT_MASK = 0x02U;
constexpr uint8_t CHARGECTRL1_ILIM_INT_SHIFT = 1U;
constexpr uint8_t CHARGECTRL1_VINDPM_INT_MASK = 0x01U;
constexpr uint8_t CHARGECTRL1_VINDPM_INT_SHIFT = 0U;
constexpr uint8_t CHARGECTRL1_RESET = 0x56U;
enum class BatteryDischargeLimit : uint8_t { Milliamp500 = 0U, Milliamp1000 = 1U, Milliamp1500 = 2U, Milliamp3000 = 3U };
enum class BatteryUvlo : uint8_t { Volts3_0_Code0 = 0U, Volts3_0_Code1 = 1U, Volts3_0_Code2 = 2U, Volts2_8 = 3U, Volts2_6 = 4U, Volts2_4 = 5U, Volts2_2 = 6U, Volts2_0 = 7U };

// IC_CTRL (0x07), RW, reset 0x84.
constexpr uint8_t IC_CTRL_TS_EN_MASK = 0x80U;
constexpr uint8_t IC_CTRL_TS_EN_SHIFT = 7U;
constexpr uint8_t IC_CTRL_VLOWV_SEL_MASK = 0x40U;
constexpr uint8_t IC_CTRL_VLOWV_SEL_SHIFT = 6U;
constexpr uint8_t IC_CTRL_VRCH_MASK = 0x20U;
constexpr uint8_t IC_CTRL_VRCH_SHIFT = 5U;
constexpr uint8_t IC_CTRL_2XTMR_EN_MASK = 0x10U;
constexpr uint8_t IC_CTRL_2XTMR_EN_SHIFT = 4U;
constexpr uint8_t IC_CTRL_SAFETY_TIMER_MASK = 0x0CU;
constexpr uint8_t IC_CTRL_SAFETY_TIMER_SHIFT = 2U;
constexpr uint8_t IC_CTRL_WATCHDOG_SEL_MASK = 0x03U;
constexpr uint8_t IC_CTRL_WATCHDOG_SEL_SHIFT = 0U;
constexpr uint8_t IC_CTRL_RESET = 0x84U;
enum class PrechargeVoltage : uint8_t { Volts3_0 = 0U, Volts2_8 = 1U };
enum class RechargeVoltage : uint8_t { Millivolts100 = 0U, Millivolts200 = 1U };
enum class SafetyTimer : uint8_t { Hours3 = 0U, Hours6 = 1U, Hours12 = 2U, Disabled = 3U };
enum class WatchdogSelection : uint8_t { Seconds160Default = 0U, Seconds160Reset = 1U, Seconds40Reset = 2U, Disabled = 3U };
enum class TimerSlow : uint8_t { Disabled = 0U, Enabled = 1U };

// TMR_ILIM (0x08), RW, reset 0x4D.
constexpr uint8_t TMR_ILIM_MR_LPRESS_MASK = 0xC0U;
constexpr uint8_t TMR_ILIM_MR_LPRESS_SHIFT = 6U;
constexpr uint8_t TMR_ILIM_MR_RESET_VIN_MASK = 0x20U;
constexpr uint8_t TMR_ILIM_MR_RESET_VIN_SHIFT = 5U;
constexpr uint8_t TMR_ILIM_AUTOWAKE_MASK = 0x18U;
constexpr uint8_t TMR_ILIM_AUTOWAKE_SHIFT = 3U;
constexpr uint8_t TMR_ILIM_ILIM_MASK = 0x07U;
constexpr uint8_t TMR_ILIM_ILIM_SHIFT = 0U;
constexpr uint8_t TMR_ILIM_RESET = 0x4DU;
enum class PushbuttonLongPressDuration : uint8_t { Seconds5 = 0U, Seconds10 = 1U, Seconds15 = 2U, Seconds20 = 3U };
enum class AutoWakeDuration : uint8_t { Milliseconds500 = 0U, Seconds1 = 1U, Seconds2 = 2U, Seconds4 = 3U };
enum class InputCurrentLimit : uint8_t { Milliamp50 = 0U, Milliamp100 = 1U, Milliamp200 = 2U, Milliamp300 = 3U, Milliamp400 = 4U, Milliamp500 = 5U, Milliamp665 = 6U, Milliamp1050 = 7U };

// SHIP_RST (0x09), RW, reset 0x11. Writes may reset or power down the device.
constexpr uint8_t SHIP_RST_REG_RST_MASK = 0x80U;
constexpr uint8_t SHIP_RST_REG_RST_SHIFT = 7U;
constexpr uint8_t SHIP_RST_EN_RST_SHIP_MASK = 0x60U;
constexpr uint8_t SHIP_RST_EN_RST_SHIP_SHIFT = 5U;
constexpr uint8_t SHIP_RST_PB_LPRESS_ACTION_MASK = 0x18U;
constexpr uint8_t SHIP_RST_PB_LPRESS_ACTION_SHIFT = 3U;
constexpr uint8_t SHIP_RST_WAKE1_TMR_MASK = 0x04U;
constexpr uint8_t SHIP_RST_WAKE1_TMR_SHIFT = 2U;
constexpr uint8_t SHIP_RST_WAKE2_TMR_MASK = 0x02U;
constexpr uint8_t SHIP_RST_WAKE2_TMR_SHIFT = 1U;
constexpr uint8_t SHIP_RST_EN_PUSH_MASK = 0x01U;
constexpr uint8_t SHIP_RST_EN_PUSH_SHIFT = 0U;
constexpr uint8_t SHIP_RST_RESET = 0x11U;
enum class ResetShipAction : uint8_t { None = 0U, Shutdown = 1U, ShipMode = 2U, HardwareReset = 3U };
enum class PushbuttonLongPressAction : uint8_t { None = 0U, HardwareReset = 1U, ShipMode = 2U, Shutdown = 3U };

// SYS_REG (0x0A), RW, reset 0x42.
constexpr uint8_t SYS_REG_CTRL_MASK = 0xE0U;
constexpr uint8_t SYS_REG_CTRL_SHIFT = 5U;
constexpr uint8_t SYS_REG_PG_GPO_MASK = 0x10U;
constexpr uint8_t SYS_REG_PG_GPO_SHIFT = 4U;
constexpr uint8_t SYS_REG_MODE_MASK = 0x0CU;
constexpr uint8_t SYS_REG_MODE_SHIFT = 2U;
constexpr uint8_t SYS_REG_WATCHDOG_15S_MASK = 0x02U;
constexpr uint8_t SYS_REG_WATCHDOG_15S_SHIFT = 1U;
constexpr uint8_t SYS_REG_VDPPM_DIS_MASK = 0x01U;
constexpr uint8_t SYS_REG_VDPPM_DIS_SHIFT = 0U;
constexpr uint8_t SYS_REG_RESET = 0x42U;
enum class SysRegulation : uint8_t { BatteryTracking = 0U, Volts4_4 = 1U, Volts4_5 = 2U, Volts4_6 = 3U, Volts4_7 = 4U, Volts4_8 = 5U, Volts4_9 = 6U, PassThroughOr5_5V = 7U };
enum class SysMode : uint8_t { VinOrBattery = 0U, BatteryOnly = 1U, DisconnectedFloating = 2U, DisconnectedPulldown = 3U };
enum class PgGpoState : uint8_t { HighImpedance = 0U, Low = 1U };
enum class DppmDisable : uint8_t { Enabled = 0U, Disabled = 1U };

// TS_CONTROL (0x0B), RW, reset 0x00.
constexpr uint8_t TS_CONTROL_TS_HOT_MASK = 0xC0U;
constexpr uint8_t TS_CONTROL_TS_HOT_SHIFT = 6U;
constexpr uint8_t TS_CONTROL_TS_COLD_MASK = 0x30U;
constexpr uint8_t TS_CONTROL_TS_COLD_SHIFT = 4U;
constexpr uint8_t TS_CONTROL_TS_WARM_MASK = 0x08U;
constexpr uint8_t TS_CONTROL_TS_WARM_SHIFT = 3U;
constexpr uint8_t TS_CONTROL_TS_COOL_MASK = 0x04U;
constexpr uint8_t TS_CONTROL_TS_COOL_SHIFT = 2U;
constexpr uint8_t TS_CONTROL_TS_ICHG_MASK = 0x02U;
constexpr uint8_t TS_CONTROL_TS_ICHG_SHIFT = 1U;
constexpr uint8_t TS_CONTROL_TS_VRCG_MASK = 0x01U;
constexpr uint8_t TS_CONTROL_TS_VRCG_SHIFT = 0U;
constexpr uint8_t TS_CONTROL_RESET = 0x00U;
enum class TsHotThreshold : uint8_t { Celsius60 = 0U, Celsius65 = 1U, Celsius50 = 2U, Celsius45 = 3U };
enum class TsColdThreshold : uint8_t { Celsius0 = 0U, Celsius3 = 1U, Celsius5 = 2U, CelsiusMinus3 = 3U };

// MASK_ID (0x0C), mixed RW masks and RO device ID; reset 0x40.
constexpr uint8_t MASK_ID_TS_INT_MASK = 0x80U;
constexpr uint8_t MASK_ID_TS_INT_SHIFT = 7U;
constexpr uint8_t MASK_ID_TREG_INT_MASK = 0x40U;
constexpr uint8_t MASK_ID_TREG_INT_SHIFT = 6U;
constexpr uint8_t MASK_ID_BAT_INT_MASK = 0x20U;
constexpr uint8_t MASK_ID_BAT_INT_SHIFT = 5U;
constexpr uint8_t MASK_ID_PG_INT_MASK = 0x10U;
constexpr uint8_t MASK_ID_PG_INT_SHIFT = 4U;
constexpr uint8_t MASK_ID_DEVICE_ID_MASK = 0x0FU;
constexpr uint8_t MASK_ID_DEVICE_ID_SHIFT = 0U;
constexpr uint8_t MASK_ID_RESET = 0x40U;
constexpr uint8_t MASK_ID_EXPECTED_DEVICE_ID = 0x01U;
// TI Rev. A lists whole-register reset 0x40, while Table 6-22 gives the RO
// Device_ID field reset as 0x1; do not derive a different reset byte from it.

} // namespace BQ25186

#endif // BQ25186_REGISTERS_H
