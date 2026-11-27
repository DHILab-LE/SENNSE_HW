#include "opt3004_driver.h"

namespace
{
constexpr uint8_t reg(OPT3004::Register r)
{
    return static_cast<uint8_t>(r);
}

constexpr uint32_t CONVERSION_POLL_INTERVAL_MS = 10U;
} // namespace

class Opt3004Driver::InternalBus final : public Opt3004Driver::RegisterBus
{
public:
    bool read16(uint8_t r, uint16_t &value) override
    {
        return BoardI2C::read16BE(Opt3004Driver::ADDRESS, r, value);
    }

    bool write16(uint8_t r, uint16_t value) override
    {
        return BoardI2C::write16BE(Opt3004Driver::ADDRESS, r, value);
    }
};

class Opt3004Driver::ExternalBus final : public Opt3004Driver::RegisterBus
{
public:
    explicit ExternalBus(BoardI2C::ExternalOpt3004Access &access) : access_(access) {}

    bool read16(uint8_t r, uint16_t &value) override
    {
        return access_.read16BE(r, value);
    }

    bool write16(uint8_t r, uint16_t value) override
    {
        return access_.write16BE(r, value);
    }

private:
    BoardI2C::ExternalOpt3004Access &access_;
};

bool Opt3004Driver::begin()
{
    uint16_t manufacturer = 0U;
    return BoardI2C::read16BE(ADDRESS, reg(OPT3004::Register::ManufacturerId), manufacturer) &&
           manufacturer == OPT3004::MANUFACTURER_ID;
}

bool Opt3004Driver::readLux(float &lux, uint32_t timeoutMs)
{
    InternalBus bus;
    return measureLux(bus, lux, timeoutMs);
}

bool Opt3004Driver::readExternalIds(BoardI2C::ExternalOpt3004Access &access,
                                    uint16_t &manufacturer, uint16_t &device)
{
    return access.read16BE(reg(OPT3004::Register::ManufacturerId), manufacturer) &&
           access.read16BE(reg(OPT3004::Register::DeviceId), device);
}

bool Opt3004Driver::readLuxExternal(BoardI2C::ExternalOpt3004Access &access,
                                    float &lux, uint32_t timeoutMs)
{
    ExternalBus bus{access};
    return measureLux(bus, lux, timeoutMs);
}

bool Opt3004Driver::measureLux(RegisterBus &bus, float &lux, uint32_t timeoutMs)
{
    if (!bus.write16(reg(OPT3004::Register::Configuration),
                     OPT3004::CONFIG_SINGLE_SHOT_AUTO_RANGE_100MS))
        return false;

    // Poll the conversion-ready flag; a single-shot conversion takes ~100 ms.
    const uint32_t start = millis();
    uint16_t config = 0U;
    do
    {
        delay(CONVERSION_POLL_INTERVAL_MS);
        if (!bus.read16(reg(OPT3004::Register::Configuration), config))
            return false;
    } while ((config & OPT3004::CONFIG_CONVERSION_READY) == 0U &&
             millis() - start < timeoutMs);

    if ((config & OPT3004::CONFIG_CONVERSION_READY) == 0U ||
        (config & OPT3004::CONFIG_OVERFLOW) != 0U)
        return false;

    uint16_t raw = 0U;
    if (!bus.read16(reg(OPT3004::Register::Result), raw))
        return false;
    lux = OPT3004::resultToLux(raw);
    return true;
}
