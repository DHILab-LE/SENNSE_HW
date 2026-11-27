#ifndef BOARD_SUPPORT_H
#define BOARD_SUPPORT_H

#include <Arduino.h>

namespace BoardSupport
{
void chargerIsr();
bool takeChargerInterruptPending();
void restoreChargerInterruptPending();
bool begin(bool verbose = true);
bool enableInternalSensors();
void showPowerState(bool chargerValid, bool chargerFault,
                    bool externalPowerPresent, uint8_t chargeState);
void stopPoeMps();
void startPoeMps(uint32_t frequencyHz = 10U, uint8_t dutyPercent = 10U);
bool prepareForDeepSleep();
} // namespace BoardSupport

#endif // BOARD_SUPPORT_H
