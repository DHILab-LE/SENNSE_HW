#ifndef EXTERNAL_SENSOR_PORTS_H
#define EXTERNAL_SENSOR_PORTS_H

#include <Arduino.h>
#include "board_power.h"

namespace ExternalSensorPorts
{
enum class Port : uint8_t { INTERNAL, E0, E1 };

inline bool select(Port port)
{
    const char *portName = port == Port::INTERNAL ? "INTERNAL" : (port == Port::E0 ? "E0" : "E1");
    // Attempt every disable, then refuse to enable a target unless all rail
    // transitions were confirmed. E0 and E1 are mutually exclusive.
    const bool internalOff = BoardPower::set(BoardPower::Domain::SENSOR_INTERNAL, false);
    const bool e0Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_0, false);
    const bool e1Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_1, false);
    const bool offOk = internalOff && e0Off && e1Off;
    if (!offOk)
    {
        Serial.printf("[SENSORS][POWER] Port selection failed port=%s phase=PRELIMINARY_OFF INTERNAL=%s E0=%s E1=%s\n",
                      portName, internalOff ? "OK" : "FAILED",
                      e0Off ? "OK" : "FAILED", e1Off ? "OK" : "FAILED");
        return false;
    }
    delay(2);

    BoardPower::Domain domain = BoardPower::Domain::SENSOR_INTERNAL;
    if (port == Port::E0)
        domain = BoardPower::Domain::SENSOR_EXTERNAL_0;
    else if (port == Port::E1)
        domain = BoardPower::Domain::SENSOR_EXTERNAL_1;

    // Only proceed to enable the requested domain if disables were confirmed.
    if (!BoardPower::set(domain, true))
    {
        Serial.printf("[SENSORS][POWER] Port selection failed port=%s phase=TARGET_ON domain=%s\n",
                      portName, portName);
        return false;
    }
    if ((port == Port::E0 && BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_1)) ||
        (port == Port::E1 && BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_0)))
    {
        Serial.printf("[SENSORS][POWER] Port selection failed port=%s phase=POST_ON_INTERLOCK other_external_rail_still_enabled\n",
                      portName);
        BoardPower::set(domain, false);
        return false;
    }
    delay(20);
    return true;
}

inline bool off(const char *logLabel = nullptr)
{
    const bool internalOff = BoardPower::set(BoardPower::Domain::SENSOR_INTERNAL, false);
    const bool e0Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_0, false);
    const bool e1Off = BoardPower::set(BoardPower::Domain::SENSOR_EXTERNAL_1, false);
    const bool ok = internalOff && e0Off && e1Off;
    if (!ok && logLabel != nullptr)
        Serial.printf("[SENSORS][POWER] %s shutdown failed INTERNAL=%s E0=%s E1=%s stateValid=%u\n",
                      logLabel, internalOff ? "OK" : "FAILED",
                      e0Off ? "OK" : "FAILED", e1Off ? "OK" : "FAILED",
                      BoardPower::isShadowValid() ? 1U : 0U);
    return ok && !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_0) &&
           !BoardPower::isEnabled(BoardPower::Domain::SENSOR_EXTERNAL_1);
}
} // namespace ExternalSensorPorts

#endif // EXTERNAL_SENSOR_PORTS_H
