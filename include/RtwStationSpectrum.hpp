// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2018-2019 Realtek Corporation. Portions derived from rtw88.
#pragma once
#include "RtwRegulatoryPolicy.hpp"
#include <stddef.h>

namespace RtwRegulatoryPolicy {

inline uint8_t center80(unsigned primary) {
    static const uint8_t centers[] = {42,58,106,122,138,155};
    for (auto center : centers) {
        if (primary+6 >= center && primary <= unsigned(center)+6 &&
            ((primary+6-center)%4 == 0)) return center;
    }
    return 0;
}

// An AP may narrow the locally selected limits. Its Country String never
// selects a different jurisdiction. Keep a cap for each occupied 20 MHz slot.
struct ApPower {
    uint8_t dbm, constraint;
    bool outdoor;
    uint8_t first = 0, slots[4] = {};
};

inline bool parsePower(const uint8_t* ies, size_t size, unsigned channel, ApPower& power) {
    power = {127, 0, false};
    bool seenCountry = false, seenConstraint = false, included = false;
    for (size_t at = 0; at < size;) {
        if (size - at < 2 || ies[at+1] > size-at-2) return false;
        const unsigned id = ies[at], n = ies[at+1];
        const auto* p = ies + at + 2;
        at += 2+n;
        if (id == 32) {
            if (seenConstraint || n != 1) return false;
            seenConstraint = true;
            power.constraint = p[0];
        }
        if (id != 7) continue;
        if (seenCountry || n < 6 || n%3 == 2 || (n%3 && p[n-1]) ||
            (p[2] != ' ' && p[2] != 'I' && p[2] != 'O' && p[2] != 4)) return false;
        seenCountry = true;
        power.outdoor = p[2] == 'O';
        const auto center = center80(channel);
        power.first = center ? center-6 : uint8_t(channel);
        for (unsigned i = 3; i+3 <= n; i += 3) {
            const unsigned first = p[i], count = p[i+1], step = first <= 14 ? 1 : 4;
            if (first >= 201) continue;
            if (!first || !count || first + step*(count-1) > (first <= 14 ? 14U : 200U)) return false;
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned ch = power.first + 4*j;
                if (ch < first || ch >= first + step*count || (ch-first)%step) continue;
                if (p[i+2] > 127 || !p[i+2]) return false;
                auto& limit = power.slots[j];
                if (!limit || limit > p[i+2]) limit = p[i+2];
            }
            if (channel < first || channel >= first + step*count || (channel-first)%step) continue;
            if (p[i+2] < power.dbm) power.dbm = p[i+2];
            included = true;
        }
    }
    return (!seenCountry || included) && power.dbm > power.constraint;
}

inline bool applyPower(const ApPower& ap, ChannelPlan& plan) {
    if ((plan.indoor && ap.outdoor) || ap.dbm <= ap.constraint || plan.dbm <= ap.constraint)
        return false;
    unsigned cap = ap.dbm < plan.dbm ? ap.dbm : plan.dbm;
    if (ap.first) {
        if (plan.bandwidth > 2) return false;
        const unsigned count = 1U << plan.bandwidth;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned ch = plan.center - 2*(count-1) + i*4;
            const unsigned delta = ch - ap.first;
            if (delta > 12 || delta%4 || ap.slots[delta/4] <= ap.constraint) return false;
            if (ap.slots[delta/4] < cap) cap = ap.slots[delta/4];
        }
    }
    plan.dbm = uint8_t(cap-ap.constraint);
    for (unsigned i = 0; i < 5; ++i) {
        const int limit = 4*plan.dbm - (i ? 64 : 68);
        if (limit < plan.limits[i]) plan.limits[i] = int8_t(limit);
    }
    return true;
}

// Station switch announcements from IEEE 802.11 spectrum management,
// extended CSA and Channel Switch Wrapper. The new beacon determines the
// final operating width. No transmission is permitted on a CSA alone.
struct Switch {
    uint8_t channel, count, mode, opClass, secondary, width, center;
    bool present, extended, wide, hasSecondary;
    bool accept(uint8_t m, uint8_t ch, uint8_t n) {
        if (m > 1 || !ch || (present && (channel != ch || mode != m || count != n))) return false;
        channel = ch;
        mode = m;
        count = n;
        present = true;
        return true;
    }
    bool parse(const uint8_t* ies, size_t bytes, bool wrapper = false) {
        for (size_t at = 0; at < bytes;) {
            const unsigned id = ies[at];
            if (bytes-at < 2 || ies[at+1] > bytes-at-2) {
                if (id == 37 || id == 60) present = true;
                return false;
            }
            const unsigned n = ies[at+1];
            const auto* p = ies+at+2;
            at += n+2;
            if (!wrapper && (id == 37 || id == 60)) {
                if (n != (id == 37 ? 3U : 4U) || !accept(p[0], p[n-2], p[n-1])) {
                    present = true;
                    return false;
                }
                if (id == 60) {
                    if (extended && opClass != p[1]) return false;
                    extended = true;
                    opClass = p[1];
                }
            } else if (!wrapper && id == 62) {
                if (n != 1 || p[0] == 2 || p[0] > 3 || (hasSecondary && secondary != p[0]))
                    return false;
                hasSecondary = true;
                secondary = p[0];
            } else if (id == 194) {
                if (wide || n != 3 || p[0] > 1 || p[2]) return false;
                wide = true;
                width = p[0];
                center = p[1];
            } else if (!wrapper && id == 196 && !parse(p,n,true)) return false;
        }
        return true;
    }
    unsigned requiredOffset() const {
        if (!extended) return 0;
        return opClass == 116 || opClass == 119 || opClass == 122 || opClass == 126 ? 1 :
               opClass == 117 || opClass == 120 || opClass == 123 || opClass == 127 ? 3 : 0;
    }
    bool allowed(const CountryProfile& region, unsigned rfe) const {
        if (!present || !channel) return false;
        ChannelPlan plan = {};
        if (!plan5GHz(region,channel,channel,0,rfe,0,plan)) return false;
        // Global 5 GHz operating classes (IEEE 802.11 Annex E).
        unsigned direction = secondary;
        if (extended) {
            if (opClass < 115 || opClass > 128 ||
                (opClass <= 117 && (channel < 36 || channel > 48)) ||
                (opClass >= 118 && opClass <= 120 && (channel < 52 || channel > 64)) ||
                (opClass >= 121 && opClass <= 123 && (channel < 100 || channel > 144)) ||
                (opClass >= 124 && opClass <= 127 && channel < 149) ||
                (opClass == 124 && channel > 161)) return false;
            const unsigned required = requiredOffset();
            if (required && hasSecondary && secondary != required) return false;
            if (required) direction = required;
            if (opClass == 128 && wide && width != 1) return false;
        }
        const unsigned half = direction == 1 ? channel+2U : channel-2U;
        if (direction && !plan5GHz(region,channel,half,1,rfe,0,plan)) return false;
        if (!width && !(extended && opClass == 128))
            return !wide || !center || (direction && center == half);
        const unsigned wideCenter = wide ? center : center80(channel);
        if ((hasSecondary && !direction) || !plan5GHz(region,channel,wideCenter,2,rfe,0,plan)) return false;
        return !direction || half == (channel < wideCenter ? wideCenter-4U : wideCenter+4U);
    }
    bool matches(uint8_t primary, uint8_t htOperation, uint8_t vhtWidth, uint8_t vhtCenter) const {
        if (!present || primary != channel) return false;
        const unsigned offset = htOperation & 3;
        if ((hasSecondary && offset != secondary) || (requiredOffset() && offset != requiredOffset()))
            return false;
        if (width || (extended && opClass == 128)) {
            const unsigned expected = wide ? center : center80(channel);
            if (!expected || vhtWidth != 1 || vhtCenter != expected || !(htOperation & 4)) return false;
            return offset == ((unsigned(primary)+6-expected)%8 == 0 ? 1U : 3U);
        }
        return !wide || !vhtWidth;
    }
};

// A station can wait for an AP completing a ten-minute weather-radar CAC.
// Keep firmware scan transactions short and TX paused throughout the wait.
inline bool waitForDestination(bool dfs, uint64_t elapsedNs) {
    return elapsedNs < (dfs ? 610000000000ULL : 5000000000ULL);
}

// Convert TBTT counts to a bounded relative deadline. A later announcement
// can shorten a pending wait. It can never keep the radio waiting forever.
inline uint64_t switchDeadline(unsigned interval, unsigned count, uint64_t elapsed,
                               uint64_t current = 30000000001ULL) {
    if (!interval || interval > 1000 || count > 255 || elapsed > 30000000000ULL) return 0;
    const uint64_t proposed = elapsed + uint64_t(interval)*count*1024000ULL;
    const uint64_t deadline = proposed < current ? proposed : current;
    return deadline > 30000000000ULL ? 0 : deadline;
}

inline bool fifoEmpty(uint32_t pages) {
    return pages && pages != UINT32_MAX && (pages & 0xffff) == (pages >> 16);
}

inline void constrainEdca(unsigned ac, uint8_t& aifsn, uint8_t& ecwMin,
                          uint8_t& ecwMax, uint16_t& txop) {
    // wireless-regdb ETSI client parameters. TXOP is expressed in 32 us units.
    static const uint8_t floorAifs[] = {3,7,2,2};
    static const uint8_t floorMin[] = {4,4,3,2}, floorMax[] = {10,10,4,3};
    static const uint16_t maxTxop[] = {187,187,125,62};
    if (ac >= 4) return;
    if (aifsn < floorAifs[ac]) aifsn = floorAifs[ac];
    if (ecwMin < floorMin[ac]) ecwMin = floorMin[ac];
    if (ecwMax < floorMax[ac]) ecwMax = floorMax[ac];
    if (ecwMax < ecwMin) ecwMax = ecwMin;
    if (txop > maxTxop[ac]) txop = maxTxop[ac];
}

// RTL8822C logical EFUSE and type-0 PG. Signed four-bit deltas use
// txgi_factor as a multiplier. The regulatory caps already use TXGI units.
struct PowerTable {
    uint8_t reference[2], diff[44];
    static int nibble(unsigned v) { return int((v & 15U) ^ 8U) - 8; }
    bool calculate(const ChannelPlan& plan, const uint8_t* efuse, unsigned paths) {
        if (!efuse || !paths || paths > 2 || plan.group > 12 || plan.bandwidth > 2 || !plan.dbm)
            return false;
        const int byRate[][10] = {{20,20,20,16,12,8,4,0}, {24,24,20,16,12,8,4,0,-4,-8}};
        int8_t common[44] = {};
        for (unsigned path = 0; path < paths; ++path) {
            const auto* p = efuse + (path ? 0x4c : 0x22);
            const int base = p[plan.group];
            if (!base || base > 127 || p[14] == 255 || (paths == 2 && p[15] == 255)) return false;
            int one = base + (plan.bandwidth ? 0 : 2*nibble(p[14] >> 4));
            int two = one + 2*nibble(plan.bandwidth ? p[15] >> 4 : p[15]);
            if (plan.bandwidth == 2) {
                const int upper = p[plan.group + 1];
                if (!upper || upper > 127 || p[20] == 255 || (paths == 2 && p[21] == 255)) return false;
                one = (base + upper)/2 + 2*nibble(p[20] >> 4);
                two = one + 2*nibble(p[21] >> 4);
            }
            const int ref = one + (plan.limits[3] < 0 ? plan.limits[3] : 0);
            if (ref < 0 || ref > 127) return false;
            reference[path] = uint8_t(ref);
            const int sectionBase[] = {base + 2*nibble(p[14]), one, two, one, two};
            for (unsigned i = 0; i < 44; ++i) {
                unsigned section = i < 24 ? i/8 : 3+(i-24)/10;
                if (paths == 1 && (section == 2 || section == 4)) continue;
                const int mcs = i < 24 ? i%8 : (i-24)%10;
                const int by = byRate[section != 0][mcs], limit = plan.limits[section];
                const int power = sectionBase[section] + (by < limit ? by : limit) - (mcs < 2 ? 12 : 0);
                const int d = power - ref;
                if (power < 0 || power > 127 || d < -64 || d > 63) return false;
                if (!path || d < common[i]) common[i] = int8_t(d);
            }
        }
        for (unsigned i = 0; i < 44; ++i) {
            for (unsigned path = 0; path < paths; ++path)
                if (reference[path] + common[i] < 0) return false;
            diff[i] = common[i] & 127;
        }
        return true;
    }
};
} // namespace RtwRegulatoryPolicy
