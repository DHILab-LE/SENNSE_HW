#ifndef OTA_H
#define OTA_H

#include <IAPI_Implementation.h>

// Registered with the ThingsBoard client in thingsboard_client.cpp.
IAPI_Implementation *otaGetThingsBoardApi();

void handleOTASetup();
bool otaIsInProgress();
void otaStopFirmwareUpdate();

#endif // OTA_H
