#ifndef RTW_STATION_MAC_HPP
#define RTW_STATION_MAC_HPP

#include <stdint.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

namespace RtwStationMac {
enum class Result : uint32_t {
    Committed, InvalidAddress, PriorMismatch, HardwareMismatch,
    LinkLayerFailure, RollbackFailure
};

inline bool valid(const uint8_t *address) {
    if (!address || (address[0] & 1)) return false;
    uint8_t any = 0;
    for (unsigned i = 0; i < 6; ++i) any |= address[i];
    return any != 0;
}

// Called by a serialized owner with TX drained. Software state is published
// only after hardware and BSD accept the same address. On failure, both sides
// are restored; an uncertain rollback must close the caller's hardware gate.
template <typename IO>
Result change(uint8_t *current, const uint8_t *requested, IO &io) {
    if (!valid(current) || !valid(requested)) return Result::InvalidAddress;
    uint8_t old[6], next[6], readback[6];
    memcpy(old, current, 6);
    memcpy(next, requested, 6); // Also permits input aliasing the current state.
    io.read(readback);
    if (memcmp(old, readback, 6)) return Result::PriorMismatch;
    io.write(next);
    io.read(readback);
    const bool hardwareOK = memcmp(next, readback, 6) == 0;
    const bool published = hardwareOK && io.publish(next);
    if (published) {
        memcpy(current, next, 6);
        return Result::Committed;
    }
    io.write(old);
    io.read(readback);
    const bool hardwareRestored = memcmp(old, readback, 6) == 0;
    // The native helper may have changed IOMACAddress before failing on ifnet.
    const bool bsdRestored = !hardwareOK || io.publish(old);
    if (!hardwareRestored || !bsdRestored) return Result::RollbackFailure;
    return hardwareOK ? Result::LinkLayerFailure : Result::HardwareMismatch;
}
} // namespace RtwStationMac

#endif
