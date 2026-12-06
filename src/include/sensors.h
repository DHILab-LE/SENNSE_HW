#ifndef SENSORS_H
#define SENSORS_H

#include <Data.h>

extern bool sensorsInitializationOk;

void checkBmeStatus();
void saveBsecConfig();
void sensorSetup();
Data sensorRead();

/** @brief Battery snapshot for the setup portal, which runs before sensorSetup(). */
struct PortalPowerStatus
{
    bool batteryValid = false;
    float stateOfChargePercent = 0.0f;
    float voltage = 0.0f;
    bool chargerValid = false;
    bool externalPower = false;
    bool charging = false;
};
PortalPowerStatus readPortalPowerStatus();

/** @brief Ports of the sensor modules: index of sensorModuleInfo(). */
enum SensorPort : uint8_t
{
    SENSOR_PORT_INTERNAL = 0U,
    SENSOR_PORT_E0 = 1U,
    SENSOR_PORT_E1 = 2U
};

/**
 * @brief Sensors seen on one port since the last restart (sensorModules attribute).
 *
 * A sensor enters as soon as it answers and stays, marked not responding,
 * when it stops answering: only a restart (not a deep-sleep wake-up) clears
 * it. A transient fault therefore never looks like a module replacement.
 */
struct SensorModuleInfo
{
    bool bme688Seen = false;        ///< BME688 answered since the last restart.
    bool bme688Responding = false;  ///< BME688 answered in the last acquisition.
    uint32_t bme688Id = 0U;         ///< Last Bme68x::getUniqueId(); 0 when unknown.
    bool opt3004Seen = false;       ///< OPT3004 answered since the last restart.
    bool opt3004Responding = false; ///< OPT3004 answered in the last acquisition.
};
SensorModuleInfo sensorModuleInfo(uint8_t port);

/** @brief CRC-32 (IEEE 802.3) of the BSEC2 configuration blob in use. */
uint32_t bsecConfigCrc32();

/** @brief BSEC2 library version and configuration name, for example "2.6.1.0/bme688_sel_33v_300s_4d". */
const char *bsecVersionText();


#endif // SENSORS_H
