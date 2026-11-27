#ifndef TCA6507_REGISTERS_H
#define TCA6507_REGISTERS_H

#include <stdint.h>

/**
 * @file tca6507_registers.h
 * @brief TCA6507 7-bit LED driver register map (Texas Instruments datasheet
 *        SCPS164D).
 *
 * Definitions only: no I2C operations or runtime state.
 *
 * Each output P6..P0 is controlled by one bit in each of the three Select
 * registers; the 3-bit value (Select2, Select1, Select0) selects the output
 * state. Timing and intensity registers hold two 4-bit fields: the low nibble
 * applies to bank 0 (PWM0) and the high nibble to bank 1 (PWM1).
 */
namespace TCA6507
{
/** @brief Fixed 7-bit address (the device has no address pins). */
constexpr uint8_t I2C_ADDRESS_7BIT = 0x45U;

/** @brief Number of LED outputs (P0..P6). */
constexpr uint8_t OUTPUT_COUNT = 7U;
/** @brief Mask covering all outputs P0..P6. */
constexpr uint8_t ALL_OUTPUTS_MASK = 0x7FU;

/** @brief Register map. Registers 0x00..0x09 are read/write, 0x0A is write-only. */
enum class Register : uint8_t
{
    Select0 = 0x00U,                ///< Output state selection, bit 0 of the state code. Reset 0x00.
    Select1 = 0x01U,                ///< Output state selection, bit 1 of the state code. Reset 0x00.
    Select2 = 0x02U,                ///< Output state selection, bit 2 of the state code. Reset 0x00.
    FadeOnTime = 0x03U,             ///< Fade-on time, bank 1 [7:4], bank 0 [3:0]. Reset 0x44.
    FullyOnTime = 0x04U,            ///< Fully-on time, bank 1 [7:4], bank 0 [3:0]. Reset 0x44.
    FadeOffTime = 0x05U,            ///< Fade-off time, bank 1 [7:4], bank 0 [3:0]. Reset 0x44.
    FirstFullyOffTime = 0x06U,      ///< First fully-off time, bank 1 [7:4], bank 0 [3:0]. Reset 0x44.
    SecondFullyOffTime = 0x07U,     ///< Second fully-off time, bank 1 [7:4], bank 0 [3:0]. Reset 0x44.
    MaximumIntensity = 0x08U,       ///< Maximum intensity, bank 1 [7:4], bank 0 [3:0]. Reset 0xFF.
    OneShotMasterIntensity = 0x09U, ///< One-shot mode and master intensity. Reset 0x0F.
    Initialization = 0x0AU          ///< PWM starting points, write-only.
};

/** @brief Command byte: bit 4 enables register auto-increment, bits 3..0 select the register. */
constexpr uint8_t COMMAND_AUTO_INCREMENT = 0x10U;
constexpr uint8_t COMMAND_REGISTER_MASK = 0x0FU;

/** @brief Output state codes, written as (Select2 << 2) | (Select1 << 1) | Select0. */
enum class OutputState : uint8_t
{
    Off = 0x0U,                 ///< Output high impedance (LED off).
    OffAlternate = 0x1U,        ///< Output high impedance (LED off).
    OnPwm0 = 0x2U,              ///< On at the bank 0 maximum intensity.
    OnPwm1 = 0x3U,              ///< On at the bank 1 maximum intensity.
    FullyOn = 0x4U,             ///< Output driven low (LED fully on); usable as a GPO.
    OnMasterIntensity = 0x5U,   ///< On at the one-shot/master intensity.
    BlinkBank0 = 0x6U,          ///< Blinking with the bank 0 timing.
    BlinkBank1 = 0x7U           ///< Blinking with the bank 1 timing.
};

/**
 * @brief Time codes for the fade and on/off timing registers.
 *
 * The 4-bit code indexes the table below; the value is in milliseconds.
 */
constexpr uint16_t TIME_CODE_MILLISECONDS[16] = {
    0U, 64U, 128U, 192U, 256U, 384U, 512U, 768U,
    1024U, 1536U, 2048U, 3072U, 4096U, 5760U, 8128U, 16320U};
constexpr uint8_t TIME_CODE_MAX = 15U;

/** @brief Intensity codes: 0 = 0 %, 15 = 100 %, linear steps of 1/15. */
constexpr uint8_t INTENSITY_CODE_MAX = 15U;

/** @brief Packs a bank 0 and a bank 1 nibble into one timing/intensity register value. */
constexpr uint8_t packBanks(uint8_t bank0Code, uint8_t bank1Code)
{
    return static_cast<uint8_t>(((bank1Code & 0x0FU) << 4) | (bank0Code & 0x0FU));
}

/** @brief OneShotMasterIntensity (0x09) fields. */
constexpr uint8_t ONE_SHOT_MASTER_INTENSITY_MASK = 0x0FU; ///< Master intensity (ALD) value, 0..15.
constexpr uint8_t ONE_SHOT_PWM0_USES_MASTER = 0x10U;      ///< Bank 0 maximum intensity taken from the master value.
constexpr uint8_t ONE_SHOT_PWM1_USES_MASTER = 0x20U;      ///< Bank 1 maximum intensity taken from the master value.
constexpr uint8_t ONE_SHOT_PWM0_MODE = 0x40U;             ///< Bank 0 runs a single blink cycle.
constexpr uint8_t ONE_SHOT_PWM1_MODE = 0x80U;             ///< Bank 1 runs a single blink cycle.
constexpr uint8_t ONE_SHOT_MASTER_RESET_VALUE = 0x0FU;

/** @brief Initialization (0x0A) fields. */
constexpr uint8_t INIT_PWM0_START_MASK = 0x07U; ///< Bank 0 starting region code.
constexpr uint8_t INIT_PWM0_APPLY = 0x08U;      ///< Applies the bank 0 starting region.
constexpr uint8_t INIT_PWM1_START_SHIFT = 4U;
constexpr uint8_t INIT_PWM1_START_MASK = 0x70U; ///< Bank 1 starting region code.
constexpr uint8_t INIT_PWM1_APPLY = 0x80U;      ///< Applies the bank 1 starting region.

/** @brief Starting regions of a blink cycle, as encoded in the Initialization register. */
enum class StartRegion : uint8_t
{
    FadeOn = 0x0U,            ///< Region A1.
    FullyOn = 0x1U,           ///< Region B1.
    FadeOff = 0x2U,           ///< Region C1.
    FirstFullyOff = 0x3U,     ///< Region D.
    FadeOnRepeat = 0x4U,      ///< Region A2.
    FullyOnRepeat = 0x5U,     ///< Region B2.
    FadeOffRepeat = 0x6U,     ///< Region C2.
    SecondFullyOff = 0x7U     ///< Region E.
};

/** @brief Timing/intensity register reset value (code 4 = 256 ms on both banks). */
constexpr uint8_t TIMING_RESET_VALUE = 0x44U;
constexpr uint8_t MAXIMUM_INTENSITY_RESET_VALUE = 0xFFU;
} // namespace TCA6507

#endif // TCA6507_REGISTERS_H
