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


#endif // SENSORS_H
