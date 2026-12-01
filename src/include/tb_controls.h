#ifndef TB_CONTROLS_H
#define TB_CONTROLS_H

void syncSharedAttributes();
/** @brief Publishes the device attributes in one message, only when they changed. */
void publishConfigAttributes();
/** @brief True if the server assigned another firmware version, or did not answer. */
bool firmwareUpdateOffered();
/** @brief Reports the running firmware (current_fw_*, fw_state) when no OTA check runs. */
void reportFirmwareUpToDate();

#endif // TB_CONTROLS_H
