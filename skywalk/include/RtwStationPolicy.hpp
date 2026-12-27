#pragma once

#include <stddef.h>
#include <stdint.h>
#include "RtwStationRules.hpp"

// Passive discovery. Association also requires local policy and board power data.
namespace RtwStationPolicy {
constexpr uint8_t Channels[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
                                36, 40, 44, 48, 149, 153, 157, 161, 165};
inline bool allows(uint32_t channel) {
    for (auto ch : Channels) if (ch == channel) return true;
    return false;
}
inline bool qualifiedSilicon(uint32_t version) {
    return version != UINT32_MAX && !(version & (1U << 23)) && ((version >> 12) & 15U) == 3 && (version & (1U << 27));
}
constexpr uint16_t code(uint8_t a, uint8_t b) { return static_cast<uint16_t>(a | (uint32_t(b) << 8)); }
constexpr uint16_t World = code('0','0');
inline uint16_t normalize(uint8_t a, uint8_t b) {
    if (a >= 'a' && a <= 'z') a -= 32;
    if (b >= 'a' && b <= 'z') b -= 32;
    return code(a,b);
}
inline const RtwStationRules::Country *profile(uint16_t value) {
    if (!value) value = World;
    for (const auto &entry : RtwStationRules::Countries)
        if (code(uint8_t(entry.cc[0]),uint8_t(entry.cc[1])) == value) return &entry;
    return nullptr;
}
inline bool knownCountry(uint16_t value) { return value && value != World && profile(value); }
// airportd may compute a country without issuing a device SET. A board
// hint is used only when the builder did not choose an explicit region.
inline uint16_t fallbackCountry(uint16_t configured, uint16_t board) {
    if (configured) return profile(configured) ? configured : World;
    return knownCountry(board) ? board : code('U','S');
}
inline unsigned slot(unsigned ch, unsigned bw = 0) {
    if (!bw) {
        for (unsigned i = 0; i < sizeof(Channels); ++i) if (Channels[i] == ch) return i;
    } else if (bw == 1) {
        if (ch >= 3 && ch <= 11) return ch - 3;
        if (ch == 38 || ch == 46) return ch == 38 ? 9 : 10;
        if (ch == 151 || ch == 159) return ch == 151 ? 11 : 12;
    } else if (bw == 2 && (ch == 42 || ch == 155)) return ch == 42 ? 0 : 1;
    return 255;
}
inline uint8_t rule(unsigned center, unsigned bw, uint16_t local) {
    const auto *p = profile(local);
    const auto i = slot(center,bw);
    if (!p || i == 255) return 0;
    return RtwStationRules::Rules[p->row][i + (bw == 1 ? 22 : bw == 2 ? 35 : 0)];
}
inline uint8_t ceiling(unsigned center, unsigned bw, uint16_t local) {
    return rule(center,bw,local) & 0x3f;
}
inline bool etsiWmm(unsigned ch, uint16_t local) { return rule(ch,0,local) & 0x40; }
inline bool indoorOnly(unsigned ch, uint16_t local) { return rule(ch,0,local) & 0x80; }
inline bool fiveGHzTx(uint32_t ch, uint16_t local) {
    return ch > 14 && ceiling(ch,0,local);
}
inline bool countryChannel(uint8_t ch, uint16_t requested, uint16_t local) {
    return ceiling(ch,0,requested) && ceiling(ch,0,local);
}
// Passive observations are also how airportd learns a country at startup.
inline bool visible(uint8_t ch, uint16_t local) {
    return (!local || local == World) ? allows(ch) : ceiling(ch,0,local) != 0;
}
struct Width {
    uint8_t center = 0, bw = 0, index = 0;
    uint8_t secondaryCenter() const {
        if (bw != 2) return center;
        return (index == 1 || index == 3) ? center + 4 : center - 4;
    }
    bool valid(unsigned primary) const {
        if (slot(center,bw) == 255 || !allows(primary)) return false;
        if (!bw) return center == primary && !index;
        if (!index || index > (1U << bw)) return false;
        return int(primary) == int(center) + (index == 1 ? 2 : index == 2 ? -2 : index == 3 ? 6 : -6);
    }
    bool allowed(unsigned primary, uint16_t local) const {
        if (!valid(primary) || !ceiling(center,bw,local)) return false;
        if (bw == 2 && !ceiling(secondaryCenter(),1,local)) return false;
        for (unsigned i = 0; i < (1U << bw); ++i)
            if (!ceiling(center - 2*((1U << bw)-1) + 4*i,0,local)) return false;
        return true;
    }
    // ChanSpecGetPrimaryChannel uses the low channel of the block plus
    // four times the zero-based sideband. RTL8822C uses a different order.
    uint16_t appleSpec() const {
        const unsigned side = !bw ? 0 : bw == 1 ? (index == 1 ? 1 : 0) :
            index == 4 ? 0 : index == 2 ? 1 : index == 1 ? 2 : 3;
        return uint16_t((center > 14 ? 0xc000U : 0U) | ((2U+bw)<<11) | (side<<8) | center);
    }
    uint8_t dataSC() const {
        return index | (bw != 2 ? 0 : (index == 1 || index == 3) ? 0x90 : 0xa0);
    }
};

// Keep 20 MHz primaries first. Wider entries describe each usable
// primary/sideband combination. World discovery is passive only on 5 GHz.
template<class Emit> inline void channelInfo(uint16_t local, Emit emit) {
    for (auto ch : Channels) if (visible(ch,local)) emit(ch,Width{ch,0,0});
    for (auto ch : Channels) {
        for (uint8_t idx=1; idx<=2; ++idx) {
            Width pair{uint8_t(idx == 1 ? ch-2 : ch+2),1,idx};
            if (pair.allowed(ch,local)) emit(ch,pair);
        }
        if (ch <= 14) continue;
        for (uint8_t idx=1; idx<=4; ++idx) {
            Width block{uint8_t(ch<100 ? 42 : 155),2,idx};
            if (block.allowed(ch,local)) emit(ch,block);
        }
    }
}

// IEEE 802.11 Country String octet 3 can select the global operating class
// table (Annex E). It need not be an ASCII environment character.
inline bool recognizedEnvironment(uint8_t value) {
    constexpr uint8_t globalOperatingClasses = 0x04;
    return value == ' ' || value == 'I' || value == 'O' || value == globalOperatingClasses;
}

// An AP can narrow admission within the passive station plan. Its country IE
// never sets the system/board country or enables an extra channel. Reject a
// malformed, duplicate or contradictory IE even after a usable first triplet.
inline bool admitsBSS(const uint8_t *ies, size_t bytes, uint8_t channel, uint16_t localCountry,
                      uint8_t *apLimit = nullptr) {
    if (!ies || !bytes || !ceiling(channel,0,localCountry)) return false;
    unsigned limit = 127, constraint = 0;
    bool constrained = false;
    bool seen = false, included = false;
    for (size_t at = 0; at < bytes;) {
        if (bytes - at < 2) return false;
        const size_t size = ies[at + 1];
        const auto *body = ies + at + 2;
        if (size > bytes - at - 2) return false;
        if (ies[at] == 32) {
            if (size != 1 || constrained) return false;
            constrained = true;
            constraint = body[0];
        }
        const bool country = ies[at] == 7;
        at += size + 2;
        if (!country) continue;
        if (seen || size < 6) return false;
        if (!recognizedEnvironment(body[2])) return false;
        // The AP's label is advisory. Non-ISO labels (including DB) never
        // select a local table, and cannot expand the allowed spectrum.
        for (unsigned i = 0; i < 2; ++i)
            if (body[i] < 0x20 || body[i] > 0x7e) return false;
        if (indoorOnly(channel,localCountry) && body[2] == 'O') return false;
        const size_t tail = (size - 3) % 3;
        if (tail > 1 || (tail && body[size - 1] != 0)) return false;
        seen = true;
        for (size_t off = 3; off + 3 <= size; off += 3) {
            const unsigned first = body[off], count = body[off + 1];
            if (first >= 201) continue; // Regulatory extension, not a channel range.
            if (!first || !count) return false;
            const unsigned step = first <= 14 ? 1 : 4;
            const unsigned last = first + (count - 1) * step;
            if (last > (first <= 14 ? 14U : 200U)) return false;
            if (channel >= first && channel <= last && (channel - first) % step == 0) {
                if (body[off + 2] > 127) return false;
                if (body[off + 2] < limit) limit = body[off + 2];
                included = true;
            }
        }
    }
    if (seen && (!included || limit <= constraint)) return false;
    if (!seen && constraint) {
        limit = ceiling(channel,0,localCountry);
        if (limit <= constraint) return false;
    }
    if (apLimit) *apLimit = static_cast<uint8_t>(limit - constraint);
    return true;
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
