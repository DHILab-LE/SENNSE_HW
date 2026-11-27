#ifndef USER_BUTTON_H
#define USER_BUTTON_H

/**
 * @file user_button.h
 * @brief USER button (GPIO15): factory reset on a 5-second press.
 *
 * The button is also the deep-sleep wake source. A press that wakes the
 * device is measured from the wake instant, so holding the button through
 * the wake-up still triggers the factory reset after 5 seconds.
 */
namespace UserButton
{
/**
 * @brief Starts measuring the press that woke the device, if any.
 *
 * Call early in setup(), before any long initialization step.
 */
void armWakeHoldMonitor();

/** @brief Stops the wake-press measurement (for firmware modes without factory reset). */
void cancelWakeHoldMonitor();

/**
 * @brief Configures the button and starts the background task that services it.
 * @return false when the task could not be created.
 */
bool begin();
} // namespace UserButton

#endif // USER_BUTTON_H
