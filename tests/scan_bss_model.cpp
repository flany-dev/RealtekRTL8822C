#include "RtwRegulatoryPolicy.hpp"
#include "RtwConnectionLifecycle.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>

struct Bss {
    std::uint8_t bssid[6] = {};
    char ssid[33] = {};
    std::uint8_t ssidLength = 0;
    bool hidden = true;
    unsigned channel = 0;
    int rssi = -127;
};

static void merge(Bss& target, const char* ssid, unsigned channel, int rssi) {
    const std::size_t length = ssid ? std::strlen(ssid) : 0;
    assert(length <= 32);
    if (length != 0) {
        std::memset(target.ssid, 0, sizeof(target.ssid));
        std::memcpy(target.ssid, ssid, length);
        target.ssidLength = static_cast<std::uint8_t>(length);
        target.hidden = false;
    }
    if (channel != 0) target.channel = channel;
    if (rssi >= -120 && rssi <= 0) {
        target.rssi = target.rssi >= -120 ?
            (target.rssi * 3 + rssi) / 4 : rssi;
    }
}

static bool sameBssid(const Bss& left, const Bss& right) {
    return std::memcmp(left.bssid, right.bssid, sizeof(left.bssid)) == 0;
}

static bool canTransmit(unsigned channel, bool beacon = false) {
    if (channel <= 14) return channel >= 1 && channel <= 11;
    RtwRegulatoryPolicy::CountryProfile region = {};
    RtwRegulatoryPolicy::lookupCountry("US", &region);
    RtwRegulatoryPolicy::ChannelPlan plan = {};
    return RtwRegulatoryPolicy::plan5GHz(region,channel,channel,0,0,0,plan) &&
           (beacon || !plan.passive);
}

using RtwRegulatoryPolicy::requiresDfs;

enum SecurityMode : std::uint8_t {
    SecurityOpen = 0,
    SecurityWpa = 1,
    SecurityWpa2 = 2,
    SecurityUnsupported = 3
};

struct CandidateBss {
    char ssid[33] = {};
    unsigned channel = 0;
    int rssi = -127;
    bool beacon = false;
    SecurityMode security = SecurityWpa2;
    std::uint64_t lastSeenNs = 0;
};

static constexpr std::uint64_t kRecentScanMaxAgeNs = 10000000000ULL;
static constexpr std::uint64_t kDirectedShortcutMaxAgeNs = 60000000000ULL;

static int selectBestBssForSsid(const CandidateBss* entries, int count,
                                const char* ssid, std::uint64_t nowNs) {
    if (!ssid || ssid[0] == '\0') return -1;
    int bestFreshUsable = -1;
    int bestStaleUsable = -1;
    int bestFallback = -1;
    for (int i = 0; i < count; i++) {
        if (std::strcmp(entries[i].ssid, ssid) != 0) continue;
        if (bestFallback < 0 || entries[i].rssi > entries[bestFallback].rssi)
            bestFallback = i;
        const bool usable = entries[i].security != SecurityUnsupported &&
                            canTransmit(entries[i].channel,entries[i].beacon);
        if (!usable) continue;
        const bool fresh = nowNs != 0 && entries[i].lastSeenNs != 0 &&
                           nowNs >= entries[i].lastSeenNs &&
                           (nowNs - entries[i].lastSeenNs) <= kRecentScanMaxAgeNs;
        if (fresh) {
            if (bestFreshUsable < 0 ||
                entries[i].rssi > entries[bestFreshUsable].rssi) {
                bestFreshUsable = i;
            }
        } else {
            if (bestStaleUsable < 0 ||
                entries[i].rssi > entries[bestStaleUsable].rssi) {
                bestStaleUsable = i;
            }
        }
    }
    if (bestFreshUsable >= 0) return bestFreshUsable;
    if (bestStaleUsable >= 0) return bestStaleUsable;
    return bestFallback;
}

static unsigned buildDirectedChannels(const CandidateBss* entries, int count,
                                      const char* ssid, std::uint64_t nowNs,
                                      std::uint64_t lastDirectedCompletedNs,
                                      const char* lastDirectedSsid,
                                      unsigned outChannels[4]) {
    std::memset(outChannels, 0, sizeof(unsigned) * 4);
    const int bestIdx = selectBestBssForSsid(entries, count, ssid, nowNs);
    if (bestIdx < 0 || entries[bestIdx].security == SecurityUnsupported ||
        !canTransmit(entries[bestIdx].channel,entries[bestIdx].beacon)) {
        return 0;
    }
    const std::uint64_t lastSeen = entries[bestIdx].lastSeenNs;
    if (lastDirectedCompletedNs != 0 && lastDirectedSsid &&
        std::strcmp(lastDirectedSsid, ssid) == 0 &&
        lastSeen != 0 && lastDirectedCompletedNs > lastSeen) {
        return 0;
    }
    if (nowNs != 0 && lastSeen != 0 && nowNs >= lastSeen &&
        (nowNs - lastSeen) > kDirectedShortcutMaxAgeNs) {
        return 0;
    }

    const unsigned primaryCh1 = entries[bestIdx].channel;
    unsigned primaryCh2 = 0;
    int secondIdx = -1;
    for (int i = 0; i < count; i++) {
        if (std::strcmp(entries[i].ssid, ssid) != 0) continue;
        if (entries[i].security == SecurityUnsupported ||
            !canTransmit(entries[i].channel,entries[i].beacon))
            continue;
        if (entries[i].channel == primaryCh1) continue;
        if (secondIdx < 0 || entries[i].rssi > entries[secondIdx].rssi) {
            secondIdx = i;
            primaryCh2 = entries[i].channel;
        }
    }

    unsigned outCount = 0;
    const unsigned candidates[2] = { primaryCh1, primaryCh2 };
    for (unsigned c = 0; c < 2; c++) {
        if (candidates[c] == 0) continue;
        outChannels[outCount++] = candidates[c];
        outChannels[outCount++] = candidates[c];
    }
    return outCount;
}

int main() {
    using RtwConnectionLifecycle::scanCachePriority;
    assert(scanCachePriority(-50, 15000000000ULL) > scanCachePriority(-85, 0));
    assert(scanCachePriority(-50, 90000000000ULL) < scanCachePriority(-85, 0));
    assert(scanCachePriority(-95, 0) < scanCachePriority(-65, 0));
    using RtwConnectionLifecycle::scanEntryExpired;
    uint8_t missedSweeps = 0;
    assert(!scanEntryExpired(95, 100, missedSweeps) && missedSweeps == 1);
    assert(!scanEntryExpired(120, 110, missedSweeps) && missedSweeps == 0);
    assert(!scanEntryExpired(120, 130, missedSweeps));
    assert(scanEntryExpired(120, 150, missedSweeps));
    Bss hidden;
    hidden.bssid[5] = 1;
    merge(hidden, "", 36, -62);
    assert(hidden.hidden && hidden.ssidLength == 0 && hidden.channel == 36);

    merge(hidden, "Visible5G", 36, -60);
    assert(!hidden.hidden);
    assert(std::strcmp(hidden.ssid, "Visible5G") == 0);
    assert(hidden.ssidLength == 9);

    merge(hidden, "", 36, -61);
    assert(!hidden.hidden);
    assert(std::strcmp(hidden.ssid, "Visible5G") == 0);

    Bss otherHidden;
    otherHidden.bssid[5] = 2;
    merge(otherHidden, "", 40, -60);
    assert(otherHidden.hidden);
    assert(!sameBssid(hidden, otherHidden));

    Bss sameNameOtherBand;
    sameNameOtherBand.bssid[5] = 3;
    merge(sameNameOtherBand, "Visible5G", 1, -40);
    assert(!sameBssid(hidden, sameNameOtherBand));
    assert(std::strcmp(hidden.ssid, sameNameOtherBand.ssid) == 0);
    assert(hidden.channel != sameNameOtherBand.channel);
    assert(canTransmit(1) && canTransmit(36) && canTransmit(165));
    assert(!canTransmit(12) && !canTransmit(52) && !canTransmit(144));
    assert(requiresDfs(52) && requiresDfs(144));
    assert(!requiresDfs(48) && !requiresDfs(149));

    // Dual-band BSS selection: 2.4 GHz is stored at index 0, 5 GHz at index 1.
    const std::uint64_t nowNs = 100000000000ULL;
    CandidateBss dualBand[3] = {};
    std::strcpy(dualBand[0].ssid, "DualHome");
    dualBand[0].channel = 6;
    dualBand[0].rssi = -58;
    dualBand[0].security = SecurityWpa2;
    dualBand[0].lastSeenNs = nowNs - 20000000000ULL; // 20s old

    std::strcpy(dualBand[1].ssid, "DualHome");
    dualBand[1].channel = 36;
    dualBand[1].rssi = -49;
    dualBand[1].security = SecurityWpa2;
    dualBand[1].lastSeenNs = nowNs - 20000000000ULL; // 20s old

    std::strcpy(dualBand[2].ssid, "DualHome");
    dualBand[2].channel = 52; // DFS without a confirmed beacon
    dualBand[2].rssi = -40;
    dualBand[2].security = SecurityWpa2;
    dualBand[2].lastSeenNs = nowNs - 1000000000ULL;

    // When both usable bands are stale (20s old), pick highest-RSSI usable (ch 36)
    // and probe both ch 36 and ch 6 twice.
    assert(selectBestBssForSsid(dualBand, 3, "DualHome", nowNs) == 1);
    dualBand[2].beacon = true;
    assert(selectBestBssForSsid(dualBand,3,"DualHome",nowNs)==2);
    dualBand[2].beacon = false;
    unsigned directed[4] = {};
    assert(buildDirectedChannels(dualBand, 3, "DualHome", nowNs, 0, "",
                                 directed) == 4);
    assert(directed[0] == 36 && directed[1] == 36);
    assert(directed[2] == 6 && directed[3] == 6);

    // If only the 2.4 GHz band answers the directed scan (fresh), prefer the
    // fresh 2.4 GHz BSS over the stale higher-RSSI 5 GHz BSS.
    dualBand[0].lastSeenNs = nowNs - 50000000ULL; // 50ms old
    assert(selectBestBssForSsid(dualBand, 3, "DualHome", nowNs) == 0);

    // If a directed scan completed after lastSeenNs without hearing the BSS,
    // fall back to a full sweep (0 directed channels).
    dualBand[0].lastSeenNs = nowNs - 20000000000ULL;
    assert(buildDirectedChannels(dualBand, 3, "DualHome", nowNs,
                                 nowNs - 1000000000ULL, "DualHome",
                                 directed) == 0);
    return 0;
}
