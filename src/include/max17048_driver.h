#ifndef MAX17048_DRIVER_H
#define MAX17048_DRIVER_H

#include <stdint.h>
#include "max17048_registers.h"

struct FuelGaugeReading
{
    bool valid = false;
    float voltage = 0.0f;
    float stateOfCharge = 0.0f;
    float ratePercentPerHour = 0.0f;
    uint16_t status = 0;
};

/** @brief Decoded read-only snapshot of MAX17048 status and alert flags. */
struct Max17048Status
{
    bool voltageResetAlertEnabled = false;
    bool socChangeAlert = false;
    bool hibernate = false;
    bool voltageResetAlert = false;
    bool voltageLowAlert = false;
    bool voltageHighAlert = false;
    bool resetIndicator = false;
};

/** @brief Writable-to-clear STATUS flags supported by clearStatusFlag(). */
enum class Max17048StatusFlag : uint16_t
{
    SocChange = MAX17048::STATUS_SC_MASK,
    Hibernate = MAX17048::STATUS_HD_MASK,
    VoltageReset = MAX17048::STATUS_VR_MASK,
    VoltageLow = MAX17048::STATUS_VL_MASK,
    VoltageHigh = MAX17048::STATUS_VH_MASK,
    ResetIndicator = MAX17048::STATUS_RI_MASK
};

/** @brief Transport outcome for commands whose device-side completion is not observable. */
enum class Max17048CommandResult : uint8_t
{
    TransportError,
    AcknowledgedExecutionUnverified,
    NoAckAfterCommandExecutionUnverified
};

class Max17048Driver
{
public:
    static constexpr uint8_t ADDRESS = MAX17048::I2C_ADDRESS_7BIT;

    bool begin();
    bool read(FuelGaugeReading &reading);

    /** @brief Read cell voltage in volts (VCELL, 0 to about 5.12 V). */
    bool readVoltageVolts(float &volts);

    /** @brief Read state of charge in percent (SOC, approximately 0 to 256%). No clamp is applied. */
    bool readStateOfChargePercent(float &percent);

    /** @brief Read signed charge/discharge rate in percent per hour (CRATE, approximately -6815.744 to +6815.536%/h). */
    bool readRatePercentPerHour(float &percentPerHour);

    /** @brief Read the raw 16-bit production version code from VERSION. */
    bool readDeviceVersion(uint16_t &version);

    /** @brief Read and decode STATUS alert flags without clearing them. */
    bool readStatus(Max17048Status &status);

    /**
     * @brief Configure the low-SOC alert threshold in whole percent (1 to 32%).
     * @return false for an invalid threshold or I2C failure; invalid input causes no write.
     * @note Updates CONFIG.ATHD with read-modify-write and preserves the other fields.
     */
    bool setLowSocAlertThresholdPercent(uint8_t thresholdPercent);

    /**
     * @brief Configure both VCELL voltage-alert thresholds in millivolts (0 to 5100 mV, 20 mV steps).
     * @return false for invalid values or I2C failure; invalid input causes no write.
     * @note Updates VALRT.MIN/MAX together and preserves no unrelated register fields (the register contains only these thresholds).
     */
    bool setVoltageAlertThresholdsMillivolts(uint16_t lowMillivolts, uint16_t highMillivolts);

    /**
     * @brief Enable/disable VRESET alert reporting through STATUS.EN_VR.
     * @return false on I2C failure.
     * @note STATUS alert flags are written as ones so this update preserves pending flags.
     */
    bool setVresetAlertEnabled(bool enabled);

    /**
     * @brief Set VRESET threshold in millivolts (2280 to 3480 mV, 40 mV steps).
     * @return false for invalid values or I2C failure; invalid input causes no write.
     * @note Read-modify-write preserves comparator configuration and the factory ID byte.
     */
    bool setVresetThresholdMillivolts(uint16_t millivolts);

    /**
     * @brief Set CONFIG.RCOMP (model compensation), preserving the alert/sleep fields.
     * @param changed set to true only when a write was needed.
     * @return false on I2C failure.
     * @note The register is written only when the value differs; a gauge POR restores 0x97.
     */
    bool setRcomp(uint8_t rcomp, bool &changed);

    /**
     * @brief Enable/disable the VRESET analog comparator (VRESET/ID.DIS).
     * @return false on I2C failure.
     * @note Read-modify-write preserves the threshold and factory ID byte.
     */
    bool setVresetComparatorEnabled(bool enabled);

    /** @brief Enable/disable SOC-change alerts through CONFIG.ALSC; false indicates I2C failure. */
    bool setSocChangeAlertEnabled(bool enabled);

    /**
     * @brief Clear the CONFIG.ALRT output latch.
     * @return false on I2C failure.
     * @note Read-modify-write preserves compensation and alert configuration fields.
     */
    bool clearAlertOutput();

    /**
     * @brief Clear exactly one documented STATUS write-zero-to-clear flag.
     * @param flag One supported flag from Max17048StatusFlag.
     * @return false for an unsupported value or I2C failure.
     * @note Other flags are written as ones to preserve pending/concurrent alerts.
     */
    bool clearStatusFlag(Max17048StatusFlag flag);

    /**
     * @brief Configure hibernate entry/exit thresholds.
     * @param entryRatePercentPerHour Entry threshold, 0 to 53.04 %/h in 0.208 %/h steps.
     * @param exitVoltageDifferenceMillivolts IOCV-CELLI exit threshold, 0 to 318.75 mV in 1.25 mV steps.
     * @return false for invalid/unrepresentable values or I2C failure; invalid input causes no write.
     * @note Both zero disables hibernate. Values change only HIBRT threshold fields.
     */
    bool setHibernateThresholds(float entryRatePercentPerHour, float exitVoltageDifferenceMillivolts);

    /**
     * @brief Request a fuel-gauge quick-start by setting MODE.QUICK_START.
     * @return command transport outcome; an ACK does not prove completion.
     * @warning Restarts the SOC estimation from an immediate voltage sample; use only when the cell is relaxed.
     */
    Max17048CommandResult requestQuickStart();

    /**
     * @brief Request the documented POR command (CMD=0x5400).
     * @return distinguishes I2C transport error, ACK, and the expected no-ACK response; reset completion is unverified.
     * @warning Destructive: resets device configuration/state. Reconfigure and reload the battery model as required.
     */
    Max17048CommandResult requestPowerOnReset();

    /**
     * @brief Read a typed MAX17048 register as its raw 16-bit value.
     * @param reg Register-map entry; multi-byte registers are returned MSB first.
     * @param value Receives the unconverted register contents on success.
     * @return true on successful I2C transfer; false for unsupported entries or I2C failure.
     * @note No physical-unit conversion is applied. The TABLE window and key
     *       addresses require a special procedure and are not handled here.
     */
    bool readRegister(MAX17048::Register reg, uint16_t &value);

    /**
     * @brief Write a raw 16-bit value to a normal typed RW register.
     * @param reg Register-map entry.
     * @param value Complete raw register value, transferred MSB first.
     * @return true on successful I2C transfer; false for RO, mixed, special,
     *         reserved/unsupported entries or I2C failure.
     * @warning This writes the complete register. Preserve reserved and
     *          read-only fields according to the datasheet. Command registers
     *          and special table procedures are intentionally not offered here.
     */
    bool writeRegister(MAX17048::Register reg, uint16_t value);

    /**
     * @brief Reads a raw register offset.
     * @param registerAddress Device register offset, not the I2C slave address.
     * @param value Receives the raw 16-bit contents, MSB first.
     * @return true on successful I2C transfer, otherwise false.
     * @warning Reserved/undocumented addresses are not a supported API. This
     *          function performs no access-class validation or conversion.
     */
    bool readRegisterRaw(uint8_t registerAddress, uint16_t &value);

    /**
     * @brief Writes a raw register offset.
     * @param registerAddress Device register offset, not the I2C slave address.
     * @param value Complete raw 16-bit value, MSB first.
     * @return I2C transport acknowledgement status.
     * @warning Reserved/undocumented addresses are not supported and must not
     *          be written. Writes may alter alerts, model state, or reset the
     *          device; reserved bits must not be invented. CMD POR is an
     *          exceptional command for which the datasheet says no ACK follows,
     *          so false is not proof that the command was not executed.
     */
    bool writeRegisterRaw(uint8_t registerAddress, uint16_t value);
};

#endif // MAX17048_DRIVER_H
