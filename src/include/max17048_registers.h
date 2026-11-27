#ifndef MAX17048_REGISTERS_H
#define MAX17048_REGISTERS_H

#include <stdint.h>

/**
 * @file max17048_registers.h
 * @brief MAX17048/MAX17049 register map from Analog Devices datasheet Rev. 7.
 *
 * Register addresses identify the first (MSB) byte. Multi-byte values are
 * transferred MSB first. This file contains definitions only; it performs no
 * I2C access and introduces no mutable state.
 */
namespace MAX17048
{
// 7-bit value from the datasheet's 0110110 address row. The prose also prints
// 0x6C/0x6D, which are the address byte values after shifting/adding R/W.
constexpr uint8_t I2C_ADDRESS_7BIT = 0x36U;
constexpr float VCELL_LSB_VOLTS = 78.125e-6F;
constexpr float SOC_LSB_PERCENT = 1.0F / 256.0F;
constexpr float CRATE_LSB_PERCENT_PER_HOUR = 0.208F;
constexpr float HIBRT_ACT_THR_LSB_MILLIVOLTS = 1.25F;
constexpr float HIBRT_HIB_THR_LSB_PERCENT_PER_HOUR = 0.208F;
constexpr float VALRT_LSB_MILLIVOLTS = 20.0F;
constexpr float VRESET_LSB_MILLIVOLTS = 40.0F;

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

/**
 * @brief Documented register addresses (byte addresses, MSB first).
 *
 * TABLE is a documented address window; its individual model words are not
 * described by Rev. 7. The two table unlock key addresses are included because
 * their key writes are explicitly documented with the TABLE access procedure.
 */
enum class Register : uint8_t
{
    Vcell = 0x02U,       ///< VCELL, 16-bit RO voltage ADC; SENNSE: READ.
    Soc = 0x04U,         ///< SOC, 16-bit RO percent estimate; SENNSE: READ.
    Mode = 0x06U,        ///< MODE, 16-bit command with HibStat RO; default 0x0000; SENNSE: not used by the application.
    Version = 0x08U,     ///< VERSION, 16-bit RO production ID; default family 0x001_; SENNSE: READ.
    Hibrt = 0x0AU,       ///< HIBRT, 16-bit RW hibernate thresholds; reset 0x8030; SENNSE: not used by the application.
    Config = 0x0CU,      ///< CONFIG, 16-bit RW compensation/alerts; reset 0x971C; SENNSE: not used by the application.
    Valrt = 0x14U,       ///< VALRT, 16-bit RW voltage alert limits; reset 0x00FF; SENNSE: not used by the application.
    Crate = 0x16U,       ///< CRATE, signed 16-bit RO SOC rate; SENNSE: READ.
    VresetId = 0x18U,    ///< VRESET/ID, RW threshold + RO factory ID; reset 0x96__; SENNSE: not used by the application.
    Status = 0x1AU,      ///< STATUS, 16-bit RW alert/status flags; reset 0x01__; SENNSE: READ.
    TableUnlockKeyLow = 0x3EU,  ///< TABLE unlock/relock key byte; not a data register.
    TableUnlockKeyHigh = 0x3FU, ///< TABLE unlock/relock key byte; not a data register.
    TableFirst = 0x40U,   ///< TABLE window 0x40-0x7F, write-only; model data unspecified; SENNSE: not used by the application.
    TableLast = 0x7FU,    ///< TABLE window end; individual fields/defaults are undocumented.
    Command = 0xFEU       ///< CMD, 16-bit RW POR command; reset 0xFFFF; SENNSE: not used by the application.
};

/** @brief Register-level access metadata; mixed/special procedures need datasheet review. */
inline Access registerAccess(Register reg)
{
    switch (reg)
    {
    case Register::Vcell:
    case Register::Soc:
    case Register::Version:
    case Register::Crate:
        return Access::ReadOnly;
    case Register::Mode:
    case Register::VresetId:
    case Register::Status:
        return Access::Mixed;
    case Register::Hibrt:
    case Register::Config:
    case Register::Valrt:
    case Register::Command:
        return Access::ReadWrite;
    case Register::TableUnlockKeyLow:
    case Register::TableUnlockKeyHigh:
    case Register::TableFirst:
    case Register::TableLast:
        return Access::WriteOnly;
    }
    return Access::Reserved;
}

constexpr uint8_t REGISTER_BYTES = 2U;
constexpr uint8_t TABLE_UNLOCK_KEY_LOW = 0x4AU;  // Address 0x3E.
constexpr uint8_t TABLE_UNLOCK_KEY_HIGH = 0x57U; // Address 0x3F.
constexpr uint8_t TABLE_RELOCK_KEY = 0x00U;
constexpr uint16_t CMD_POR_VALUE = 0x5400U;

// VCELL (0x02): ADC reading, raw * VCELL_LSB_VOLTS gives volts per cell.
constexpr uint16_t VCELL_VALUE_MASK = 0xFFFFU;
constexpr uint8_t VCELL_VALUE_SHIFT = 0U;

// SOC (0x04): unsigned SOC percentage in 1/256 percent increments.
constexpr uint16_t SOC_VALUE_MASK = 0xFFFFU;
constexpr uint8_t SOC_VALUE_SHIFT = 0U;

// MODE (0x06): bit fields are in the MSB byte; HibStat is read-only.
constexpr uint16_t MODE_QUICK_START_MASK = 0x4000U;
constexpr uint8_t MODE_QUICK_START_SHIFT = 14U;
constexpr uint16_t MODE_EN_SLEEP_MASK = 0x2000U;
constexpr uint8_t MODE_EN_SLEEP_SHIFT = 13U;
constexpr uint16_t MODE_HIB_STAT_MASK = 0x1000U;
constexpr uint8_t MODE_HIB_STAT_SHIFT = 12U;

// VERSION (0x08): production version, 16-bit read-only. Default 0x001_ per DS.
constexpr uint16_t VERSION_VALUE_MASK = 0xFFFFU;
constexpr uint8_t VERSION_VALUE_SHIFT = 0U;
constexpr uint16_t VERSION_FAMILY_MASK = 0xFFF0U;
constexpr uint16_t VERSION_FAMILY_VALUE = 0x0010U;

// HIBRT (0x0A): HibThr is MSB, ActThr is LSB.
constexpr uint16_t HIBRT_HIB_THR_MASK = 0xFF00U;
constexpr uint8_t HIBRT_HIB_THR_SHIFT = 8U;
constexpr uint16_t HIBRT_ACT_THR_MASK = 0x00FFU;
constexpr uint8_t HIBRT_ACT_THR_SHIFT = 0U;
constexpr uint16_t HIBRT_RESET = 0x8030U;

// CONFIG (0x0C): RCOMP is MSB; control/alert fields are in the LSB.
constexpr uint16_t CONFIG_RCOMP_MASK = 0xFF00U;
constexpr uint8_t CONFIG_RCOMP_SHIFT = 8U;
constexpr uint16_t CONFIG_SLEEP_MASK = 0x0080U;
constexpr uint8_t CONFIG_SLEEP_SHIFT = 7U;
constexpr uint16_t CONFIG_ALSC_MASK = 0x0040U;
constexpr uint8_t CONFIG_ALSC_SHIFT = 6U;
constexpr uint16_t CONFIG_ALRT_MASK = 0x0020U;
constexpr uint8_t CONFIG_ALRT_SHIFT = 5U;
constexpr uint16_t CONFIG_ATHD_MASK = 0x001FU;
constexpr uint8_t CONFIG_ATHD_SHIFT = 0U;
constexpr uint16_t CONFIG_RESET = 0x971CU;

// VALRT (0x14): MIN is MSB and MAX is LSB; each code has a 20mV step.
constexpr uint16_t VALRT_MIN_MASK = 0xFF00U;
constexpr uint8_t VALRT_MIN_SHIFT = 8U;
constexpr uint16_t VALRT_MAX_MASK = 0x00FFU;
constexpr uint8_t VALRT_MAX_SHIFT = 0U;
constexpr uint16_t VALRT_RESET = 0x00FFU;

// CRATE (0x16): signed two's-complement rate, not a current measurement.
constexpr uint16_t CRATE_VALUE_MASK = 0xFFFFU;
constexpr uint8_t CRATE_VALUE_SHIFT = 0U;

// VRESET/ID (0x18): high byte threshold, low byte one-time factory ID.
constexpr uint16_t VRESET_THRESHOLD_MASK = 0xFE00U;
constexpr uint8_t VRESET_THRESHOLD_SHIFT = 9U;
constexpr uint16_t VRESET_DISABLE_COMPARATOR_MASK = 0x0100U;
constexpr uint8_t VRESET_DISABLE_COMPARATOR_SHIFT = 8U;
constexpr uint16_t VRESET_ID_MASK = 0x00FFU;
constexpr uint8_t VRESET_ID_SHIFT = 0U;

// STATUS (0x1A): low byte and selected high-byte bits are reserved/unused.
constexpr uint16_t STATUS_EN_VR_MASK = 0x4000U;
constexpr uint8_t STATUS_EN_VR_SHIFT = 14U;
constexpr uint16_t STATUS_SC_MASK = 0x2000U;
constexpr uint8_t STATUS_SC_SHIFT = 13U;
constexpr uint16_t STATUS_HD_MASK = 0x1000U;
constexpr uint8_t STATUS_HD_SHIFT = 12U;
constexpr uint16_t STATUS_VR_MASK = 0x0800U;
constexpr uint8_t STATUS_VR_SHIFT = 11U;
constexpr uint16_t STATUS_VL_MASK = 0x0400U;
constexpr uint8_t STATUS_VL_SHIFT = 10U;
constexpr uint16_t STATUS_VH_MASK = 0x0200U;
constexpr uint8_t STATUS_VH_SHIFT = 9U;
constexpr uint16_t STATUS_RI_MASK = 0x0100U;
constexpr uint8_t STATUS_RI_SHIFT = 8U;
constexpr uint16_t STATUS_FLAG_MASK = STATUS_SC_MASK | STATUS_HD_MASK | STATUS_VR_MASK |
                                      STATUS_VL_MASK | STATUS_VH_MASK | STATUS_RI_MASK;
constexpr uint16_t STATUS_DEFINED_MASK = 0x7F00U;
constexpr uint16_t STATUS_RESERVED_MASK = 0x80FFU;

// TABLE (0x40-0x7F): writable battery-model window. Values/layout are not
// specified in this datasheet; do not infer per-word fields or write values.
constexpr uint8_t TABLE_ADDRESS_FIRST = 0x40U;
constexpr uint8_t TABLE_ADDRESS_LAST = 0x7FU;

// CMD (0xFE): writing CMD_POR_VALUE causes a full POR-like reset; no ACK follows.
constexpr uint16_t CMD_VALUE_MASK = 0xFFFFU;
constexpr uint8_t CMD_VALUE_SHIFT = 0U;
constexpr uint16_t CMD_RESET = 0xFFFFU;

} // namespace MAX17048

#endif // MAX17048_REGISTERS_H
