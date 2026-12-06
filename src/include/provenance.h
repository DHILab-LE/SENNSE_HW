#ifndef PROVENANCE_H
#define PROVENANCE_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file provenance.h
 * @brief Provenance metadata of the telemetry record v2: configuration hash and sensor modules.
 */
namespace Provenance
{
/**
 * @brief Writes the canonical configuration string hashed by configCrc32().
 *
 * Settings that change what is measured or how it is aggregated, in this
 * order, as key=value pairs separated by ';' (booleans true/false, integers
 * in decimal, bsecConfigCrc32 as 8 lowercase hexadecimal digits):
 *
 *     externalSensorsEnabled=false;baseIntervalSeconds=300;dataSendEvery=2;bsecConfigCrc32=0123abcd
 */
size_t canonicalConfig(char *output, size_t capacity);

/** @brief CRC-32 (IEEE 802.3, as zlib) of canonicalConfig() (attribute cfgCrc32). */
uint32_t configCrc32();

/** @brief Low 16 bits of configCrc32() (record field data_cfgHash). */
inline uint16_t configHash()
{
    return static_cast<uint16_t>(configCrc32() & 0xFFFFU);
}

/**
 * @brief Writes the sensorModules attribute: a JSON array with one entry per
 *        port where something answered since the last restart.
 *
 * A sensor that stops answering stays listed as "not_responding" (with its
 * last bme688Id) until the next restart.
 * Example: [{"port":"int","bme688":"present","bme688Id":"1a2b3c4d","opt3004":"present"},
 *           {"port":"e0","bme688":"not_responding","bme688Id":"5e6f7a8b"}]
 * @return Length written, 0 on error.
 */
size_t sensorModulesJson(char *output, size_t capacity);
} // namespace Provenance

#endif // PROVENANCE_H
