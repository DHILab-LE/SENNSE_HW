#ifndef PROVISIONING_H
#define PROVISIONING_H

/**
 * @file provisioning.h
 * @brief Configuration over the USB serial port (docs/specs/serial-provisioning.md).
 *
 * After a power-on or reset the node listens briefly for a host on the
 * serial port. The host can read the node's identity and write its complete
 * configuration; the node then restarts with it.
 */
namespace Provisioning
{
/**
 * @brief Serves a provisioning host during the start-up window.
 *
 * Does nothing after a deep-sleep wake-up. Returns normally when no host
 * asked for the node; after a configuration is saved the node restarts and
 * the call does not return.
 *
 * @param configured The configuration loaded at start-up is valid.
 */
void serviceAtBoot(bool configured);
} // namespace Provisioning

#endif // PROVISIONING_H
