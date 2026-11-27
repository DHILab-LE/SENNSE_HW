#ifndef SD_CARD_H
#define SD_CARD_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file sd_card.h
 * @brief microSD card access: power, mount and basic file operations.
 *
 * The card shares the SPI bus with the LoRa radio. It is powered and mounted
 * only for the duration of a logging session (sdInitOnDemand / sdDeinit).
 * The file formats are defined in sd_log.h.
 */

/** @brief Powers and mounts the card. Returns true when the card is ready. */
bool sdInitOnDemand();

/** @brief Unmounts the card and removes its power. */
void sdDeinit();

/** @brief Boot-time presence check: mounts and unmounts the card once. */
void sdCardSetup();

/** @brief True while the card is mounted. */
bool sdIsMounted();

/** @brief Card capacity and used space in bytes. False when not mounted or not readable. */
bool sdReadUsage(uint64_t &totalBytes, uint64_t &usedBytes);

/** @brief Creates a directory if it does not exist. */
bool sdEnsureDirectory(const char *path);

/**
 * @brief Appends a line to a file, creating it if needed.
 *
 * @param header Written first when the file is empty (may be nullptr).
 * @param line   Text to append, including the line terminator.
 * @return false when the file cannot be opened or the write is incomplete.
 */
bool sdAppendLine(const char *path, const char *header, const char *line);

#endif // SD_CARD_H
