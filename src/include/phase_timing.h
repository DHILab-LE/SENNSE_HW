#ifndef SENNSE_PHASE_TIMING_H
#define SENNSE_PHASE_TIMING_H

/**
 * @file phase_timing.h
 * @brief Measurement points of the acquisition cycle.
 *
 * The firmware marks the start and end of each activity of the cycle
 * (sensor acquisition, microSD access, network bring-up, transmission,
 * shutdown). The marks are used by the bench power-profile build to time each
 * activity against a current measurement.
 *
 * In every other build the macros below expand to nothing: no code, no data
 * and no timing difference.
 */

#if defined(SENNSE_PHASE_TIMING)

#include <stdint.h>

namespace PhaseTiming
{
/** Activities of the acquisition cycle. */
enum class Id : uint8_t
{
    Cycle,
    BoardInit,
    ConfigLoad,
    ServicesInit,
    SensorAcquisition,
    SensorInternal,
    SensorExternal0,
    SensorExternal1,
    SdLog,
    SdMount,
    SdWrite,
    SdUnmount,
    QueueWrite,
    Transmission,
    Ethernet,
    EthernetLink,
    EthernetStop,
    WiFi,
    WiFiAssociate,
    WiFiStop,
    CloudConnect,
    CloudSend,
    OtaCheck,
    LoRa,
    LoRaInit,
    LoRaJoin,
    LoRaUplink,
    LoRaStop,
    DeliveryLog,
    BsecStateSave,
    SleepPrepare,
    Count
};

/** Marks the start of an activity; activities may be nested. */
void begin(Id id);

/** Marks the end of the most recent activity with the same id. */
void end(Id id);

/** Ends the cycle, prints the timing report and returns before deep sleep. */
void finishCycle(uint32_t sleepSeconds);

/** Ends the enclosing activity when the scope is left. */
class Scope
{
public:
    explicit Scope(Id id) : id_(id) { begin(id_); }
    ~Scope() { end(id_); }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

private:
    Id id_;
};
} // namespace PhaseTiming

#define SENNSE_PHASE_JOIN_(a, b) a##b
#define SENNSE_PHASE_NAME_(line) SENNSE_PHASE_JOIN_(phaseScope_, line)

#define PHASE_BEGIN(id) PhaseTiming::begin(PhaseTiming::Id::id)
#define PHASE_END(id) PhaseTiming::end(PhaseTiming::Id::id)
#define PHASE_SCOPE(id) PhaseTiming::Scope SENNSE_PHASE_NAME_(__LINE__)(PhaseTiming::Id::id)
#define PHASE_FINISH_CYCLE(sleepSeconds) PhaseTiming::finishCycle(sleepSeconds)

#else

#define PHASE_BEGIN(id) do { } while (0)
#define PHASE_END(id) do { } while (0)
#define PHASE_SCOPE(id) do { } while (0)
#define PHASE_FINISH_CYCLE(sleepSeconds) do { (void)(sleepSeconds); } while (0)

#endif // SENNSE_PHASE_TIMING

/**
 * Transport used by the bench power-profile scenarios:
 * -1 normal fallback (default), 0 no transmission, 1 Ethernet only,
 *  2 Wi-Fi only, 3 LoRaWAN only. Any value other than -1 also transmits
 *  at every cycle, so that each activity is present in every measurement.
 */
#ifndef SENNSE_PROFILE_TRANSPORT
#define SENNSE_PROFILE_TRANSPORT -1
#endif

#endif // SENNSE_PHASE_TIMING_H
