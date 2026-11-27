#ifndef SENSORS_H
#define SENSORS_H

#include <Data.h>

extern bool sensorsInitializationOk;

void checkBmeStatus();
void saveBsecConfig();
void sensorSetup();
Data sensorRead();


#endif // SENSORS_H
