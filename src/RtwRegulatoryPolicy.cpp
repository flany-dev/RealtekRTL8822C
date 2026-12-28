// SPDX-License-Identifier: BSD-3-Clause

// Copyright (c) 2018-2019 Realtek Corporation. Portions derived from rtw88.
#include "RtwRegulatoryPolicy.hpp"

namespace RtwRegulatoryPolicy {
namespace {

struct RegionEntry {
    char code[3];
    uint8_t low, high;
    DfsRegion region;
    uint16_t first;
    uint8_t count;
};
struct BandRule {
    uint16_t low, high, width;
    uint8_t dbm;
    bool dfs, indoor, etsiWmm;
};
} // namespace
} // namespace RtwRegulatoryPolicy

#include "RtwEthernetRules.hpp"

namespace RtwRegulatoryPolicy {
namespace {
static bool isUpperAlpha2(const char* alpha2) {
    if (!alpha2 || !alpha2[0] || !alpha2[1] || alpha2[2] != '\0') return false;
    // Linux wireless-regdb uses 00 for the worldwide fallback. It is a
    // well-formed policy input, but this driver deliberately has no TX
    // profile for it and lookupCountry() therefore returns UnsupportedRegion.
    if (alpha2[0] == '0' && alpha2[1] == '0') return true;
    return alpha2[0] >= 'A' && alpha2[0] <= 'Z' &&
           alpha2[1] >= 'A' && alpha2[1] <= 'Z';
}

static Evaluation denied(LookupResult result, TxDisposition disposition) {
    return {result, ChannelClass::Unsupported, PowerDomain::Unknown,
            DfsRegion::Unset, disposition};
}

} // namespace

LookupResult lookupCountry(const char* alpha2, CountryProfile* profile) {
    if (profile) *profile = {{}, PowerDomain::Unknown, PowerDomain::Unknown,
                             DfsRegion::Unset, 0, 0};
    if (!isUpperAlpha2(alpha2)) return LookupResult::InvalidCode;

    for (const auto& candidate : kRegions) {
        if (candidate.code[0] == alpha2[0] &&
            candidate.code[1] == alpha2[1]) {
            if (profile) *profile = {{alpha2[0], alpha2[1], 0},
                PowerDomain(candidate.low), PowerDomain(candidate.high),
                candidate.region, candidate.first, candidate.count};
            return LookupResult::Supported;
        }
    }
    return LookupResult::UnsupportedRegion;
}

ChannelClass classifyChannel(uint16_t channel) {
    if (channel >= 1 && channel <= 13) return ChannelClass::TwoGHz;

    switch (channel) {
        case 36: case 40: case 44: case 48:
        case 149: case 153: case 157: case 161: case 165:
            return ChannelClass::FiveGHzNonDfs;
        case 52: case 56: case 60: case 64:
        case 100: case 104: case 108: case 112:
        case 116: case 120: case 124: case 128:
        case 132: case 136: case 140: case 144:
            return ChannelClass::FiveGHzDfs;
        default:
            return ChannelClass::Unsupported;
    }
}

bool requiresDfs(uint16_t channel) {
    return classifyChannel(channel) == ChannelClass::FiveGHzDfs;
}

Evaluation evaluate(const char* alpha2, uint16_t channel) {
    CountryProfile profile = {};
    const LookupResult lookup = lookupCountry(alpha2, &profile);
    if (lookup != LookupResult::Supported) {
        return denied(lookup, TxDisposition::DeniedUnknownRegion);
    }

    const ChannelClass channelClass = classifyChannel(channel);
    if (channelClass == ChannelClass::Unsupported) {
        return {lookup, channelClass, PowerDomain::Unknown, profile.dfsRegion,
                TxDisposition::DeniedUnsupportedChannel};
    }

    const PowerDomain powerDomain = channelClass == ChannelClass::TwoGHz ?
        profile.powerDomain2GHz : profile.powerDomain5GHz;
    ChannelPlan plan = {};
    if (channel == 12 || channel == 13 || (channel > 14 &&
        !plan5GHz(profile, channel, channel, 0, 0, 0, plan))) {
        return {lookup, channelClass, powerDomain, profile.dfsRegion,
                TxDisposition::ReceiveOnlyCurrentScope};
    }
    return {lookup, channelClass, powerDomain, profile.dfsRegion,
            TxDisposition::RequiresRegionalAndPowerValidation};
}

const char* domainName(PowerDomain domain) {
    static const char* const names[] = {"fcc", "mkk", "etsi", "ic", "kcc", "acma",
        "chile", "ukraine", "mexico", "cn", "qatar", "uk"};
    return unsigned(domain) < sizeof(names)/sizeof(names[0]) ? names[unsigned(domain)] : "unknown";
}

static int slot(const uint8_t* channels, unsigned count, unsigned channel) {
    for (unsigned i = 0; i < count; ++i)
        if (channels[i] == channel) return int(i);
    return -1;
}

static const BandRule* rule(const CountryProfile& profile, unsigned center, unsigned bw) {
    if (center > 165 || bw > 2 || profile.firstRule + unsigned(profile.ruleCount) >
        sizeof(kBands)/sizeof(kBands[0])) return nullptr;
    const unsigned mhz = 5000 + 5 * center, width = 20U << bw;
    for (unsigned i = 0; i < profile.ruleCount; i++) {
        const auto& r = kBands[profile.firstRule + i];
        if (mhz - width/2 >= r.low && mhz + width/2 <= r.high && width <= r.width &&
            (!r.dfs || profile.dfsRegion != DfsRegion::Unset)) return &r;
    }
    return nullptr;
}

bool passiveChannel(const CountryProfile& profile, unsigned primary) {
    if (primary <= 14) return primary > 11;
    const auto* r = rule(profile, primary, 0);
    return !r || r->dfs || requiresDfs(uint16_t(primary));
}

static int smaller(int a, int b) { return a < b ? a : b; }

bool plan5GHz(const CountryProfile& profile, unsigned primary, unsigned center,
              unsigned bandwidth, unsigned rfe, unsigned constraint, ChannelPlan& out) {
    out = {};
    const auto domain = unsigned(profile.powerDomain5GHz);
    const int p = slot(kChannels20, sizeof(kChannels20), primary);
    const auto* band = rule(profile, center, bandwidth);
    if (!band || p < 0 || domain >= 12 || rfe > 6 || constraint >= band->dbm) return false;
    const int delta = int(primary) - int(center);
    const int distance = delta < 0 ? -delta : delta;
    if ((!bandwidth && distance) || (bandwidth == 1 && distance != 2) ||
        (bandwidth == 2 && distance != 2 && distance != 6)) return false;
    const auto* table = kRateLimits[rfe == 5][domain];
    const auto* base = table + p*3;
    int limit[] = {base[0], base[1], base[2], base[1], base[2]};
    int cap = band->dbm;
    bool passive = band->dfs || requiresDfs(uint16_t(primary));
    bool indoor = band->indoor;
    // Check every occupied 20 MHz slot, and the single rule covering the
    // whole channel. No implicit bonding across a regulatory boundary.
    for (unsigned i = 0; i < (1U << bandwidth); ++i) {
        const unsigned ch = center - 2*((1U << bandwidth)-1) + 4*i;
        const auto* r = rule(profile, ch, 0);
        if (!r || slot(kChannels20, sizeof(kChannels20), ch) < 0) return false;
        cap = smaller(cap, r->dbm);
        passive |= r->dfs || requiresDfs(uint16_t(ch));
        indoor |= r->indoor;
    }
    // rtw_phy_get_tx_power_limit uses the primary 20, the containing
    // 40 and the full 80 for VHT. HT stops at 40, OFDM at 20.
    if (bandwidth) {
        const unsigned half = bandwidth == 1 ? center : (delta < 0 ? center-4 : center+4);
        const int h = slot(kChannels40, sizeof(kChannels40), half);
        if (h < 0) return false;
        for (int i = 0; i < 2; i++) {
            const int v = table[3*sizeof(kChannels20) + unsigned(h*2 + i)];
            if (v == 127) return false;
            limit[i+3] = limit[i+1] = smaller(limit[i+1], v);
        }
    }
    if (bandwidth == 2) {
        const int w = slot(kChannels80, sizeof(kChannels80), center);
        if (w < 0) return false;
        for (int i = 0; i < 2; i++) {
            const int v = table[3*sizeof(kChannels20) + 2*sizeof(kChannels40) + unsigned(w*2 + i)];
            if (v == 127) return false;
            limit[i+3] = smaller(limit[i+3], v);
        }
    }
    if (cap <= int(constraint) || base[0] == 127 || base[1] == 127 || base[2] == 127) return false;
    cap -= int(constraint);
    for (unsigned i = 0; i < 5; ++i)
        out.limits[i] = int8_t(smaller(limit[i], cap*4) - (i ? 64 : 68));
    out.dbm = uint8_t(cap);
    out.passive = passive;
    out.indoor = indoor;
    out.etsiWmm = band->etsiWmm;
    out.primary = uint8_t(primary);
    out.center = uint8_t(center);
    out.bandwidth = uint8_t(bandwidth);
    out.index = delta == -6 ? 4 : delta == -2 ? 2 : delta == 2 ? 1 : delta == 6 ? 3 : 0;
    // The ordered 20 MHz primaries form EFUSE pairs. An 80 MHz
    // center averages the lower and upper pairs (rtw_get_channel_group).
    out.group = uint8_t(bandwidth == 2 ? (p/4)*2 : p/2);
    return true;
}

bool hasDfsChannels(const CountryProfile& profile, unsigned rfe) {
    ChannelPlan plan = {};
    for (auto ch : kChannels20)
        if (plan5GHz(profile, ch, ch, 0, rfe, 0, plan) && plan.passive) return true;
    return false;
}
} // namespace RtwRegulatoryPolicy
