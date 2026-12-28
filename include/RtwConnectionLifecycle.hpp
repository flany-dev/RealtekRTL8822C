// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <stdint.h>

namespace RtwConnectionLifecycle {
// XNU IOPMSystemCapabilityGraphics. The adapter checks the value against
// the target SDK. A capability loss takes effect before powering down.
constexpr uint32_t graphics = 2;
inline bool allowWake(uint32_t from, uint32_t to, bool willChange) {
    return (to & graphics) && (!willChange || (from & graphics));
}

// Credentials live in the controller. Only an authorized profile can be
// armed. A second sleep during Auth or M1 can reuse that profile, but
// consuming the pending request prevents a second join on the same wake.
struct WakeProfile {
    bool valid, pending, scanning, triedFullSweep;
    void arm(bool disabled) {
        pending = valid && !disabled;
        scanning = triedFullSweep = false;
    }
    void consume() { pending = scanning = triedFullSweep = false; }
    bool canScan(bool enabled, bool suspended) const {
        return pending && !scanning && enabled && !suspended;
    }
};

// Descriptors completed before a retune or a CAM change may be delivered
// in a later timer slice. Count all descriptors across ring wraparound.
struct RxBoundary {
    uint64_t first;
    bool capture(uint64_t consumed, unsigned rp, uint32_t rxbd) {
        const unsigned wp = (rxbd >> 16) & 0xfff;
        if (wp >= 512 || rp >= 512) return false;
        first = consumed + ((wp + 512 - rp) % 512);
        return true;
    }
    bool reached(uint64_t consumed) const { return consumed >= first; }
};

// Follow rtw88 check_hw_ready() for the fast path. Allow slow PCI
// resumes a further 100 one-millisecond sleeps, with a final read.
template<class Read, class Delay, class Sleep>
bool waitFirmwareReady(Read read, Delay delay, Sleep sleep) {
    for (unsigned poll = 0; ; ++poll) {
        if ((read() & 0xcfffU) == 0xc078U) return true;
        if (poll < 1000) delay(10);
        else if (poll < 1100) sleep(1);
        else return false;
    }
}

// The scan stops the queue. Rekey only stalls output. Whichever ends
// last must restart a stopped queue exactly once on an authorized link.
struct OutputRestart {
    bool deferred;
    bool scanEnded(bool rekeying) {
        deferred = rekeying;
        return !deferred;
    }
    bool keysReady() {
        const bool start = deferred;
        deferred = false;
        return start;
    }
};

// A queued request belongs to one sweep. Advancing through authentication,
// association and EAPOL must never extend its overall time budget.
constexpr uint64_t scanBudget = 16000000000ULL;
constexpr uint64_t attemptBudget = 30000000000ULL;
constexpr uint64_t scanPublishInterval = 200000000ULL;

// Favor stronger observations at capacity, while letting quiet entries age out.
inline int scanCachePriority(int rssi, uint64_t ageNs) {
    const uint64_t penalty = ageNs / 2000000000ULL;
    return rssi - int(penalty < 150 ? penalty : 150);
}

// Only completed full sweeps count against a BSS. A single missed beacon
// should not remove it from the menu.
inline bool scanEntryExpired(uint64_t seen, uint64_t sweepStart, uint8_t& missedSweeps) {
    if (seen >= sweepStart) missedSweeps = 0;
    else ++missedSweeps;
    return missedSweeps >= 2;
}

inline bool attemptExpired(uint64_t age, bool queued, bool scanning, bool joining) {
    if (age >= attemptBudget) return true;
    return queued ? (!scanning || age >= scanBudget) : !joining;
}
}
