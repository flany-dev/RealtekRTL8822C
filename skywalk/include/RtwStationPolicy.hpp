#pragma once

#include <stddef.h>
#include <stdint.h>

// Common 20 MHz station channels for the initial release. Discovery is passive.
// Country reporting cannot widen the hardware or transmit range.
namespace RtwStationPolicy {
constexpr uint8_t Channels[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
inline bool allows(uint32_t channel) { return channel >= 1 && channel <= sizeof(Channels); }
inline bool qualifiedSilicon(uint32_t version) {
    return version != UINT32_MAX && !(version & (1U << 23)) && ((version >> 12) & 15U) == 3 && (version & (1U << 27));
}
constexpr uint16_t code(uint8_t a, uint8_t b) { return static_cast<uint16_t>(a | (uint32_t(b) << 8)); }
inline bool knownCountry(uint16_t value) {
    switch (value) {
        case code('C','A'): case code('D','E'): case code('F','R'): case code('G','B'):
        case code('J','P'): case code('R','U'): case code('U','S'): return true;
        default: return false;
    }
}

// IEEE 802.11 Country String octet 3 can select the global operating class
// table (Annex E). It need not be an ASCII environment character.
inline bool recognizedEnvironment(uint8_t value) {
    constexpr uint8_t globalOperatingClasses = 0x04;
    return value == ' ' || value == 'I' || value == 'O' || value == globalOperatingClasses;
}

// An AP can narrow admission within the passive 1..11 plan. Its country IE
// never sets the system/board country or enables an extra channel. Reject a
// malformed, duplicate or contradictory IE even after a usable first triplet.
inline bool admitsBSS(const uint8_t *ies, size_t bytes, uint8_t channel, uint16_t localCountry) {
    if (!ies || !bytes || !allows(channel) || (localCountry && !knownCountry(localCountry))) return false;
    bool seen = false, included = false;
    for (size_t at = 0; at < bytes;) {
        if (bytes - at < 2) return false;
        const size_t size = ies[at + 1];
        const auto *body = ies + at + 2;
        if (size > bytes - at - 2) return false;
        const bool country = ies[at] == 7;
        at += size + 2;
        if (!country) continue;
        if (seen || size < 6 || !knownCountry(code(body[0], body[1]))) return false;
        if (!recognizedEnvironment(body[2])) return false;
        const size_t tail = (size - 3) % 3;
        if (tail > 1 || (tail && body[size - 1] != 0)) return false;
        seen = true;
        for (size_t off = 3; off + 3 <= size; off += 3) {
            const unsigned first = body[off], count = body[off + 1];
            if (first > 14) continue; // Another band or a regulatory extension.
            if (!first || !count || first + count > 15) return false;
            if (channel >= first && channel < first + count) included = true;
        }
    }
    return seen ? included : localCountry != 0;
}

// Serialized by the native WLAN queue. A system transition never overwrites
// the last explicit Wi-Fi preference.
struct Power {
    bool awake = true;
    bool requested = true;
    bool wantsRadio(bool stopping) const { return awake && requested && !stopping; }
};

// IOPM serializes requests until acknowledgement. Startup and teardown can
// also schedule the deferred call, but only a claimed request owes an ack.
class PendingPower {
public:
    enum Request : uint32_t { None, Down, Up };
    void post(bool up) { __atomic_store_n(&_pending, up ? Up : Down, __ATOMIC_RELEASE); }
    bool pending() const { return __atomic_load_n(&_pending, __ATOMIC_ACQUIRE) != None; }
    Request take(bool ready, bool stopped) {
        if (!ready && !stopped) return None;
        return static_cast<Request>(__atomic_exchange_n(&_pending, None, __ATOMIC_ACQ_REL));
    }
private:
    uint32_t _pending = None;
};
}
