#ifndef TRANSMISSION_H
#define TRANSMISSION_H

#include "Data.h"

/**
 * @file transmission.h
 * @brief Delivery of samples to ThingsBoard over Ethernet, Wi-Fi or LoRaWAN.
 *
 * Each transport is powered only for the duration of its attempt. Ethernet
 * is always tried first; Wi-Fi and LoRaWAN follow in the order selected by
 * DeviceConfig::connectionPriority. LoRaWAN is skipped when disabled.
 */
namespace Transmission
{
/**
 * @brief Sends the buffered samples and, when applicable, the current one.
 *
 * @param sample             Current sample.
 * @param sampleBuffered     The current sample is already in the buffer and
 *                           is sent with the other buffered samples.
 * @param currentSampleValid The current sample may be sent; false sends
 *                           buffered samples only.
 * @return true when a transport delivered the data.
 */
bool sendWithFallback(const Data &sample, bool sampleBuffered, bool currentSampleValid);
} // namespace Transmission

#endif // TRANSMISSION_H
