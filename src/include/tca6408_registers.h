#ifndef TCA6408_REGISTERS_H
#define TCA6408_REGISTERS_H

#include <stdint.h>

/**
 * @file tca6408_registers.h
 * @brief TCA6408A 8-bit I2C I/O expander register map (Texas Instruments
 *        datasheet SCPS192).
 *
 * Definitions only: no I2C operations or runtime state. On the SENNSE
 * mainboard the expander drives the enable lines of the switched power
 * domains; see board_power.h for the port assignment.
 */
namespace TCA6408
{
/** @brief 7-bit address with ADDR tied to GND. */
constexpr uint8_t I2C_ADDRESS_ADDR_LOW = 0x20U;
/** @brief 7-bit address with ADDR tied to VCCI (SENNSE mainboard). */
constexpr uint8_t I2C_ADDRESS_ADDR_HIGH = 0x21U;

/** @brief Register map. All registers are one byte wide. */
enum class Register : uint8_t
{
    Input = 0x00U,         ///< Input port, read-only: logic level present on P7..P0.
    Output = 0x01U,        ///< Output port, read/write: level driven on pins configured as outputs. Reset 0xFF.
    Polarity = 0x02U,      ///< Polarity inversion, read/write: 1 inverts the corresponding Input bit. Reset 0x00.
    Configuration = 0x03U  ///< Configuration, read/write: 1 = input (high impedance), 0 = output. Reset 0xFF.
};

/** @brief Power-on reset values. */
constexpr uint8_t OUTPUT_RESET_VALUE = 0xFFU;
constexpr uint8_t POLARITY_RESET_VALUE = 0x00U;
constexpr uint8_t CONFIGURATION_RESET_VALUE = 0xFFU;

/** @brief Configuration register bit value selecting the input direction. */
constexpr uint8_t CONFIGURATION_INPUT = 1U;
/** @brief Configuration register bit value selecting the output direction. */
constexpr uint8_t CONFIGURATION_OUTPUT = 0U;

/** @brief Bit mask of port pin @p pin (0..7). */
constexpr uint8_t pinMask(uint8_t pin)
{
    return pin < 8U ? static_cast<uint8_t>(1U << pin) : 0U;
}
} // namespace TCA6408

#endif // TCA6408_REGISTERS_H
