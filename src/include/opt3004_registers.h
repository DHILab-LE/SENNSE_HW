#ifndef OPT3004_REGISTERS_H
#define OPT3004_REGISTERS_H

#include <stdint.h>

/**
 * @file opt3004_registers.h
 * @brief OPT3004 ambient light sensor register map (Texas Instruments
 *        datasheet SBOS929A).
 *
 * Definitions only: no I2C operations or runtime state. All registers are
 * 16 bits wide and transferred most significant byte first.
 */
namespace OPT3004
{
/** @brief 7-bit addresses selected by the ADDR pin. */
constexpr uint8_t I2C_ADDRESS_ADDR_GND = 0x44U; ///< SENNSE internal sensor and port E0.
constexpr uint8_t I2C_ADDRESS_ADDR_VDD = 0x45U; ///< SENNSE port E1.
constexpr uint8_t I2C_ADDRESS_ADDR_SDA = 0x46U;
constexpr uint8_t I2C_ADDRESS_ADDR_SCL = 0x47U;

enum class Register : uint8_t
{
    Result = 0x00U,         ///< Conversion result, read-only. Exponent [15:12], mantissa [11:0].
    Configuration = 0x01U,  ///< Configuration and status, read/write. Reset 0xC810.
    LowLimit = 0x02U,       ///< Interrupt low limit, read/write, same format as Result. Reset 0x0000.
    HighLimit = 0x03U,      ///< Interrupt high limit, read/write, same format as Result. Reset 0xBFFF.
    ManufacturerId = 0x7EU, ///< Manufacturer ID, read-only.
    DeviceId = 0x7FU        ///< Device ID, read-only.
};

enum class Access : uint8_t { Reserved, ReadOnly, ReadWrite };

/** @brief Access permissions for the documented 16-bit registers. */
inline Access registerAccess(Register reg)
{
    switch (reg)
    {
    case Register::Result:
    case Register::ManufacturerId:
    case Register::DeviceId:
        return Access::ReadOnly;
    case Register::Configuration:
    case Register::LowLimit:
    case Register::HighLimit:
        return Access::ReadWrite;
    }
    return Access::Reserved;
}

constexpr uint16_t MANUFACTURER_ID = 0x5449U; ///< "TI" in ASCII.
constexpr uint16_t DEVICE_ID = 0x3001U;

/** @brief Result and limit register fields. */
constexpr uint16_t RESULT_EXPONENT_MASK = 0xF000U;
constexpr uint8_t RESULT_EXPONENT_SHIFT = 12U;
constexpr uint16_t RESULT_MANTISSA_MASK = 0x0FFFU;
/** @brief Lux per LSB at exponent 0: lux = 0.01 * 2^exponent * mantissa. */
constexpr float LUX_PER_LSB = 0.01f;

/** @brief Configuration register fields. */
constexpr uint16_t CONFIG_RANGE_MASK = 0xF000U;         ///< RN[3:0]: full-scale range.
constexpr uint8_t CONFIG_RANGE_SHIFT = 12U;
constexpr uint16_t CONFIG_RANGE_AUTOMATIC = 0xC000U;    ///< RN = 1100b: automatic full-scale range.
constexpr uint16_t CONFIG_CONVERSION_TIME_800MS = 0x0800U; ///< CT: 1 = 800 ms, 0 = 100 ms.
constexpr uint16_t CONFIG_MODE_MASK = 0x0600U;          ///< M[1:0]: conversion mode.
constexpr uint16_t CONFIG_MODE_SHUTDOWN = 0x0000U;
constexpr uint16_t CONFIG_MODE_SINGLE_SHOT = 0x0200U;
constexpr uint16_t CONFIG_MODE_CONTINUOUS = 0x0400U;
constexpr uint16_t CONFIG_OVERFLOW = 0x0100U;           ///< OVF: measurement exceeded the selected range.
constexpr uint16_t CONFIG_CONVERSION_READY = 0x0080U;   ///< CRF: conversion completed.
constexpr uint16_t CONFIG_FLAG_HIGH = 0x0040U;          ///< FH: result above the high limit.
constexpr uint16_t CONFIG_FLAG_LOW = 0x0020U;           ///< FL: result below the low limit.
constexpr uint16_t CONFIG_LATCH = 0x0010U;              ///< L: latched window-comparison interrupt.
constexpr uint16_t CONFIG_POLARITY = 0x0008U;           ///< POL: INT pin active high when set.
constexpr uint16_t CONFIG_MASK_EXPONENT = 0x0004U;      ///< ME: forces the exponent field to zero.
constexpr uint16_t CONFIG_FAULT_COUNT_MASK = 0x0003U;   ///< FC[1:0]: consecutive faults before INT (1, 2, 4, 8).

constexpr uint16_t CONFIG_RESET_VALUE = 0xC810U;

/** @brief Automatic range, 100 ms conversion, single-shot: the setting used by SENNSE. */
constexpr uint16_t CONFIG_SINGLE_SHOT_AUTO_RANGE_100MS =
    static_cast<uint16_t>(CONFIG_RANGE_AUTOMATIC | CONFIG_MODE_SINGLE_SHOT);

/** @brief Converts a Result (or limit) register value to lux. */
inline float resultToLux(uint16_t raw)
{
    const uint8_t exponent = static_cast<uint8_t>((raw & RESULT_EXPONENT_MASK) >> RESULT_EXPONENT_SHIFT);
    const uint16_t mantissa = static_cast<uint16_t>(raw & RESULT_MANTISSA_MASK);
    return LUX_PER_LSB * static_cast<float>(1UL << exponent) * static_cast<float>(mantissa);
}
} // namespace OPT3004

#endif // OPT3004_REGISTERS_H
