/*
 * SENNSE environmental monitoring node — firmware entry point.
 *
 * Hardware: SENNSE mainboard (ESP32-WROOM-32E) with the IO board.
 * The pin map is in pins.h; switched power domains are described in
 * board_power.h; the application cycle is described in application.h.
 */

#include <Arduino.h>
#include "application.h"

// The MQTT-over-TLS handshake (mbedTLS) runs in the loop task at the end of a
// deep call chain (application -> transmission -> network -> MQTT client ->
// TLS client). The default 8 KB leaves too little margin; the stack comes from
// the heap, so this costs 8 KB of heap permanently.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup()
{
    Application::setup();
}

void loop()
{
    Application::loop();
}
