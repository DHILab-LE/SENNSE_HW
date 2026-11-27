/*
 * SENNSE environmental monitoring node — firmware entry point.
 *
 * Hardware: SENNSE mainboard (ESP32-WROOM-32E) with the IO board.
 * The pin map is in pins.h; switched power domains are described in
 * board_power.h; the application cycle is described in application.h.
 */

#include <Arduino.h>
#include "application.h"

void setup()
{
    Application::setup();
}

void loop()
{
    Application::loop();
}
