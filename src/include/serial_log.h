#ifndef SERIAL_LOG_H
#define SERIAL_LOG_H

#include <Arduino.h>
#include "Data.h"

/** @brief Prints a human-readable summary of @p data on the serial console. */
void printToSerial(const Data &data);

#endif // SERIAL_LOG_H
