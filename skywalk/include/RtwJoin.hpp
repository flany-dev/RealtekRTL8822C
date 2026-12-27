#ifndef RTW_JOIN_HPP
#define RTW_JOIN_HPP

#include "RtwRxScanResult24G720.hpp"
#include "RtwChannel20.hpp"
#include "RtwTxPower.hpp"
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

// Independent 24G720 request decoder. Unknown fields stay opaque. No key bytes
// or borrowed pointers are stored.
enum class RtwJoinResult : uint32_t {
    Ready, InvalidRequest, UnsupportedMode, NoFreshCandidate, Identity,
    Security, Rates, TransportUnavailable, Busy, NotReady
};

struct RtwJoinRequest {
    static constexpr size_t WireBytes = 0x3dc;
    static constexpr size_t MaxCandidates = 10;
    struct Candidate {
        uint8_t bssid[6] = {}, alternate[6] = {};
        uint16_t chanspec = 0;
    };
    uint32_t authLower = 0, authUpper = 0, authContext = 0, extraAuth = 0;
    uint32_t keyLength = 0, keyCipher = 0;
    uint8_t ssid[32] = {}, ssidLength = 0, count = 0;
    uint16_t rsnLength = 0, rsnxeLength = 0;
    uint8_t rsn[257] = {};
    Candidate candidates[MaxCandidates];

    static uint16_t u16(const uint8_t *p) {
        return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
    }
    static uint32_t u32(const uint8_t *p) {
        return p[0] | (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }
    static bool nonzero(const uint8_t *p, size_t n) {
        uint8_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= p[i];
        return v != 0;
    }
    static bool unicast(const uint8_t *p) { return !(p[0] & 1) && nonzero(p, 6); }
    static bool channel(uint16_t spec) {
        const uint8_t ch = static_cast<uint8_t>(spec);
        // WCL addAssocCandidates converts its selected BSS to a 20 MHz primary.
        if (spec != static_cast<uint16_t>((ch > 13 ? 0xd000 : 0x1000) | ch))
            return false;
        RtwChannel20 recipe;
        return RtwChannel20::make(ch, ch > 13 ? 1 : 0, 0, 0, recipe);
    }
    static RtwJoinResult decode(const void *input, size_t bytes, RtwJoinRequest &out) {
        out = {};
        if (!input || bytes != WireBytes) return RtwJoinResult::InvalidRequest;
        const auto *p = static_cast<const uint8_t *>(input);
        const uint32_t ssidLen = u32(p + 0x1c), count = u32(p + 0x214);
        const uint16_t rsnLen = u16(p + 0xd4), rsnxeLen = u16(p + 0x2cc);
        if (!ssidLen || ssidLen > 32 || !count || count > MaxCandidates ||
            rsnLen > 257 || rsnxeLen > 257 || u32(p + 0x44) > 64)
            return RtwJoinResult::InvalidRequest;
        // Validate all candidate bounds before publishing any owned plan.
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *c = p + 0x218 + i * 0x12;
            if (!unicast(c + 4) || !channel(u16(c + 16)))
                return RtwJoinResult::InvalidRequest;
        }
        out.ssidLength = static_cast<uint8_t>(ssidLen);
        memcpy(out.ssid, p + 0x20, ssidLen);
        out.authLower = u32(p + 0x10);
        out.authUpper = u32(p + 0x14);
        out.extraAuth = u32(p + 0x18);
        out.authContext = u32(p + 0x210);
        out.keyLength = u32(p + 0x44);
        out.keyCipher = u32(p + 0x48);
        out.rsnLength = rsnLen;
        out.rsnxeLength = rsnxeLen;
        memcpy(out.rsn, p + 0xd6, rsnLen);
        out.count = static_cast<uint8_t>(count);
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *c = p + 0x218 + i * 0x12;
            memcpy(out.candidates[i].bssid, c + 4, 6);
            memcpy(out.candidates[i].alternate, c + 10, 6);
            out.candidates[i].chanspec = u16(c + 16);
        }
        return RtwJoinResult::Ready;
    }
};

// WCLNetManager::updateLinkState builds IOUC 0x1c6 with a 16-byte payload:
// address +0, up flag +6, two other bools +7/+8, reason +12. Padding is ignored.
inline bool rtwDecodeLinkUp(const void *input, size_t bytes, bool &up) {
    if (!input || bytes != 16) return false;
    const auto *p = static_cast<const uint8_t *>(input);
    if (p[6] > 1 || p[7] > 1 || p[8] > 1) return false;
    up = p[6] != 0;
    return true;
}

// WMM parameter IE, indexed by ACI (BE, BK, VI, VO), independent of wire order.
struct RtwWmmParameters {
    uint32_t ac[4] = {};
    uint8_t slotUS = 0;

    // wireless-regdb ETSI client access categories, ordered by ACI.
    // ECW fields are exponents and TXOP is in units of 32 microseconds.
    static uint32_t regional(uint32_t value, unsigned ac, bool constrained) {
        if (!constrained || ac >= 4) return value;
        const unsigned cwMin[] = {4,4,3,2}, cwMax[] = {10,10,4,3};
        const unsigned aifs[] = {43,79,34,34}; // SIFS 16 us, slot 9 us
        const unsigned txop[] = {187,187,125,62};
        unsigned a = value & 255, lo = (value>>8)&15, hi = (value>>12)&15, t = value>>16;
        if (a < aifs[ac]) a = aifs[ac];
        if (lo < cwMin[ac]) lo = cwMin[ac];
        if (hi < cwMax[ac]) hi = cwMax[ac];
        if (t > txop[ac]) t = txop[ac];
        return (t<<16) | (hi<<12) | (lo<<8) | a;
    }
    static bool isWmm(const uint8_t *v, size_t n) {
        return n >= 7 && v[0] == 0 && v[1] == 0x50 && v[2] == 0xf2 && v[3] == 2 && v[5] == 1 &&
               ((v[4] == 0 && n == 7) || (v[4] == 1 && n == 24));
    }
    static RtwWmmParameters decode(const uint8_t *v, size_t n, uint8_t channel, uint16_t capabilities) {
        RtwWmmParameters result;
        if (!isWmm(v, n) || v[4] != 1) return result;
        const uint8_t slot = channel > 14 || (capabilities & 0x400) ? 9 : 20;
        unsigned seen = 0;
        for (size_t i = 0; i < 4; ++i) {
            const uint8_t *p = v + 8 + i * 4;
            const unsigned aci = (p[0] >> 5) & 3, aifsn = p[0] & 15;
            const unsigned cwMin = p[1] & 15, cwMax = p[1] >> 4;
            const unsigned aifs = (channel > 14 ? 16U : 10U) + aifsn * slot;
            if ((seen & (1U << aci)) || !aifsn || aifs > 255 || cwMin > cwMax) return {};
            seen |= 1U << aci;
            result.ac[aci] = (uint32_t(RtwJoinRequest::u16(p + 2)) << 16) | (cwMax << 12) | (cwMin << 8) | aifs;
        }
        result.slotUS = slot;
        return result;
    }
};

struct RtwJoinPlan {
    enum class Security : uint8_t { Open, WPA2PSK };
    uint8_t ssid[32] = {}, bssid[6] = {}, ssidLength = 0, channel = 0;
    uint8_t rates[12] = {}, rateCount = 0;
    uint8_t rsn[257] = {};
    uint16_t rsnLength = 0, capabilities = 0;
    uint16_t apRsnOffset = 0, apRsnLength = 0; // In the admitted, owned beacon snapshot.
    uint16_t apHtCapInfo = 0;
    uint8_t apHtAmpduParams = 0, apHtMcs0 = 0, apHtMcs1 = 0;
    bool htSupported = false;
    uint8_t apLimit = 127;
    RtwStationPolicy::Width width;
    uint16_t apVhtMap = 0xffff;
    bool apSgi80 = false, vht = false;
    Security security = Security::Open;
    uint8_t candidateIndex = 0;
};

// WCL selects a primary. Negotiate bandwidth separately from the operation IEs.
namespace RtwJoinPolicy {
// IEEE 802.11 HT Capabilities IE. HT20, two spatial streams (SMPS disabled),
// short GI, MCS 0..15, highest RX rate 144 Mb/s. MCS32 requires 40 MHz.
constexpr uint8_t StationHt20IE[] = {
    45, 26, 0x2c, 0x00, 0x0b,
    0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 144, 0, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0
};
constexpr uint8_t StationVhtIE[] = {
    191, 12, 0xb2, 0x71, 0xd0, 0x03, 0xfa, 0xff, 0x0c, 3, 0xfa, 0xff, 0x0c, 3
};
inline void htCapability(uint8_t *ie, bool wide) {
    memcpy(ie, StationHt20IE, sizeof(StationHt20IE));
    if (wide) {
        ie[2] |= 0x42; // 20/40, short GI at 40 MHz
        ie[15] = 0x2c;
        ie[16] = 1;
    }
}
inline uint32_t vhtRates(uint16_t beacon, uint16_t response, unsigned bw) {
    uint32_t mask = 0;
    for (unsigned i=0; i<2; ++i) {
        unsigned a = (beacon >> (2*i)) & 3, b = (response >> (2*i)) & 3;
        if (a == 3 || b == 3) break;
        unsigned mcs = (a < b ? a : b) + 7;
        if (!bw && mcs == 9) mcs = 8;
        mask |= ((1U << (mcs+1))-1) << (12+10*i);
    }
    return mask;
}
struct Operation {
    uint8_t ht = 0, secondary = 0, vht = 0, center = 0, other = 0;
    bool hasHt = false, hasVht = false, invalid = false;
    void read(uint8_t tag, const uint8_t *v, unsigned length) {
        if (tag == 61) {
            if (hasHt || length != 22) { invalid = true; return; }
            hasHt = true;
            ht = v[0]; secondary = v[1] & 7;
        } else if (tag == 192) {
            if (hasVht || length != 5) { invalid = true; return; }
            hasVht = true;
            vht = v[0]; center = v[1]; other = v[2];
        }
    }
    RtwStationPolicy::Width choose(uint8_t ch, bool wide, bool ac) const {
        RtwStationPolicy::Width result{ch,0,0};
        if (!wide || invalid || ht != ch || (secondary != 5 && secondary != 7)) return result;
        RtwStationPolicy::Width pair{uint8_t(ch + (secondary == 5 ? 2 : -2)),1,uint8_t(secondary == 5 ? 2 : 1)};
        if (!pair.valid(ch)) return result;
        if (ac && vht == 1 && (!other || int(other)-center == 8 || int(center)-other == 8)) {
            for (uint8_t i=1; i<=4; ++i) {
                RtwStationPolicy::Width block{center,2,i};
                if (block.valid(ch) && block.secondaryCenter() == pair.center) return block;
            }
        }
        return pair;
    }
};
inline bool constrain(RtwJoinPlan &plan, const RtwTxPower::Efuse &board, uint16_t country,
                      const uint8_t *ies, size_t bytes) {
    using namespace RtwStationPolicy;
    if (!admitsBSS(ies,bytes,plan.channel,country,&plan.apLimit)) return false;
    RtwTxPower power;
    if (!RtwTxPower::make(board,plan.channel,country,power,{},plan.apLimit)) return false;
    while (plan.width.bw) {
        uint8_t cap = plan.apLimit;
        bool ok = plan.width.allowed(plan.channel,country);
        for (unsigned i=0; ok && i<(1U<<plan.width.bw); ++i) {
            uint8_t sub = uint8_t(plan.width.center - 2*((1U<<plan.width.bw)-1) + 4*i);
            uint8_t limit = 0;
            ok = admitsBSS(ies,bytes,sub,country,&limit);
            if (limit < cap) cap = limit;
        }
        if (ok && RtwTxPower::make(board,plan.channel,country,power,plan.width,cap)) {
            plan.apLimit = cap;
            return true;
        }
        // Without a usable 80 MHz profile do not advertise an 80 MHz
        // receiver to a wide AP. Its HT operation can still supply 40/20.
        plan.vht = false;
        if (plan.width.bw == 1) break;
        const auto center = plan.width.secondaryCenter();
        plan.width = {center,1,uint8_t(plan.channel > center ? 1 : 2)};
    }
    plan.width = {plan.channel,0,0};
    return true;
}
static_assert(sizeof(StationHt20IE) == 28, "HT Capabilities IE size");

inline bool rateSupported(uint8_t rate, bool band5) {
    switch (rate & 0x7f) {
        case 2: case 4: case 11: case 22: return !band5;
        case 12: case 18: case 24: case 36: case 48: case 72:
        case 96: case 108: return true;
        default: return false;
    }
}
inline bool suite(const uint8_t *p, uint8_t type) {
    return p[0] == 0 && p[1] == 0x0f && p[2] == 0xac && p[3] == type;
}
// Full RSN IE including tag/length, bounded list counts and optional tails.
// The station selection must be exactly CCMP/PSK; an AP may advertise others.
inline bool rsnCCMPPSK(const uint8_t *ie, size_t n, bool station) {
    if (!ie || n < 20 || n > 257 || ie[0] != 48 || size_t(ie[1]) + 2 != n ||
        RtwJoinRequest::u16(ie + 2) != 1 || !suite(ie + 4, 4)) return false;
    size_t pos = 8;
    bool matches[2] = {};
    for (unsigned kind = 0; kind < 2; ++kind) {
        if (n - pos < 2) return false;
        uint16_t count = RtwJoinRequest::u16(ie + pos);
        pos += 2;
        if (!count || count > (n - pos) / 4 || (station && count != 1)) return false;
        for (uint16_t i = 0; i < count; ++i, pos += 4)
            if (suite(ie + pos, kind == 0 ? 4 : 2)) matches[kind] = true;
    }
    if (!matches[0] || !matches[1]) return false;
    if (pos == n) return true;
    if (n - pos < 2) return false;
    uint16_t caps = RtwJoinRequest::u16(ie + pos);
    // MFPR is not implementable without protected management frames. A locally
    // selected IE must not advertise PMF capability or an extended key ID either.
    if ((caps & 0x2040) || (station && (caps & 0x0080))) return false;
    pos += 2;
    if (pos == n) return true;
    if (n - pos < 2) return false;
    uint16_t pmkids = RtwJoinRequest::u16(ie + pos);
    pos += 2;
    if (pmkids > (n - pos) / 16 || (station && pmkids != 0)) return false;
    pos += size_t(pmkids) * 16;
    if (pos == n) return true;
    // A non-PMF station never sends a group management cipher selector.
    return !station && n - pos == 4 && suite(ie + pos, 6);
}

inline RtwJoinResult prepare(const RtwJoinRequest &request, unsigned candidate,
                             const RtwRxScanResult24G720 &bss, RtwJoinPlan &plan) {
    plan = {};
    if (candidate >= request.count || candidate >= RtwJoinRequest::MaxCandidates)
        return RtwJoinResult::InvalidRequest;
    const auto &c = request.candidates[candidate];
    const auto &m = bss.metadata;
    // WCL on 24H350 supplies context 4 for WPA2-PSK. Keep this opaque
    // value scoped to PSK and validate both RSN IEs and the PMK below.
    const bool pskContext = request.authUpper == 8 && request.authContext == 4;
    if (request.authLower != 1 || (request.authUpper != 0 && request.authUpper != 8) ||
        (request.authContext && !pskContext) || request.extraAuth || request.rsnxeLength ||
        RtwJoinRequest::nonzero(c.alternate, 6)) return RtwJoinResult::UnsupportedMode;
    if (m.ssid_len != request.ssidLength || !m.ssid_len || m.ssid_len > 32 ||
        memcmp(m.ssid, request.ssid, m.ssid_len) || memcmp(m.bssid, c.bssid, 6) ||
        m.channel != static_cast<uint8_t>(c.chanspec) ||
        !RtwJoinRequest::channel(c.chanspec) || (m.cap_info & 3) != 1)
        return RtwJoinResult::Identity;
    if (m.ie_len > sizeof(bss.ies)) return RtwJoinResult::InvalidRequest;
    const uint8_t *rsn = nullptr;
    size_t rsnBytes = 0;
    bool seenSSID = false, seenRates = false, seenExtended = false, wpa = false;
    bool apHt = false, apWmm = false;
    Operation op;
    RtwJoinPlan next;
    for (size_t pos = 0; pos < m.ie_len;) {
        if (m.ie_len - pos < 2) return RtwJoinResult::InvalidRequest;
        const uint8_t *ie = bss.ies + pos;
        const size_t n = size_t(ie[1]) + 2;
        if (n > m.ie_len - pos) return RtwJoinResult::InvalidRequest;
        if (ie[0] == 0) {
            if (seenSSID || ie[1] != m.ssid_len || memcmp(ie + 2, m.ssid, m.ssid_len))
                return RtwJoinResult::Identity;
            seenSSID = true;
        } else if (ie[0] == 1 || ie[0] == 50) {
            bool &seen = ie[0] == 1 ? seenRates : seenExtended;
            if (seen || !ie[1] || (ie[0] == 1 && ie[1] > 8)) return RtwJoinResult::Rates;
            seen = true;
            for (size_t i = 2; i < n; ++i) {
                if (!rateSupported(ie[i], m.channel > 13)) {
                    if (ie[i] & 0x80) return RtwJoinResult::Rates;
                    continue;
                }
                bool found = false;
                for (uint8_t j = 0; j < next.rateCount; ++j)
                    if ((next.rates[j] & 0x7f) == (ie[i] & 0x7f)) {
                        next.rates[j] |= ie[i] & 0x80;
                        found = true;
                    }
                if (!found) {
                    if (next.rateCount >= sizeof(next.rates)) return RtwJoinResult::Rates;
                    next.rates[next.rateCount++] = ie[i];
                }
            }
        } else if (ie[0] == 45 && ie[1] == 26) {
            if (apHt) return RtwJoinResult::InvalidRequest;
            apHt = true;
            next.apHtCapInfo = RtwJoinRequest::u16(ie + 2);
            next.apHtAmpduParams = ie[4];
            next.apHtMcs0 = ie[5];
            next.apHtMcs1 = ie[6];
        } else if (ie[0] == 61 || ie[0] == 192) {
            op.read(ie[0],ie+2,ie[1]);
        } else if (ie[0] == 191 && ie[1] == 12) {
            next.apVhtMap = RtwJoinRequest::u16(ie+6);
            next.apSgi80 = ie[2] & 0x20;
        } else if (ie[0] == 48) {
            if (rsn) return RtwJoinResult::Security;
            rsn = ie;
            rsnBytes = n;
        } else if (ie[0] == 221 && ie[1] >= 4 && !memcmp(ie + 2, "\x00\x50\xf2\x01", 4)) {
            wpa = true;
        } else if (ie[0] == 221 && RtwWmmParameters::isWmm(ie + 2, ie[1])) {
            apWmm = true;
        }
        pos += n;
    }
    next.htSupported = apHt && apWmm && (next.apHtMcs0 != 0);
    if (!seenSSID || !seenRates || !next.rateCount) return RtwJoinResult::Rates;
    if (request.authUpper == 0) {
        if (rsn || wpa || (m.cap_info & 0x10) || request.rsnLength ||
            request.keyLength || request.keyCipher) return RtwJoinResult::Security;
    } else {
        if (!(m.cap_info & 0x10) || !rsnCCMPPSK(rsn, rsnBytes, false) ||
            !rsnCCMPPSK(request.rsn, request.rsnLength, true) ||
            request.keyCipher != 6 || request.keyLength != 32)
            return RtwJoinResult::Security;
        next.security = RtwJoinPlan::Security::WPA2PSK;
        next.apRsnOffset = static_cast<uint16_t>(rsn - bss.ies);
        next.apRsnLength = static_cast<uint16_t>(rsnBytes);
        next.rsnLength = request.rsnLength;
        memcpy(next.rsn, request.rsn, next.rsnLength);
    }
    memcpy(next.ssid, request.ssid, request.ssidLength);
    memcpy(next.bssid, c.bssid, 6);
    next.ssidLength = request.ssidLength;
    next.channel = m.channel;
    next.vht = next.htSupported && m.channel > 14 && (next.apVhtMap & 3) != 3 && op.hasVht && !op.invalid;
    next.width = op.choose(next.channel,next.htSupported && (next.apHtCapInfo & 2) &&
                           (m.channel > 14 || !(next.apHtCapInfo & 0x4000)),next.vht);
    if (op.vht && next.width.bw != 2) next.vht = false;
    next.candidateIndex = static_cast<uint8_t>(candidate);
    // ESS, optional local short preamble/slot, and selected privacy only.
    next.capabilities = static_cast<uint16_t>(1 | (m.cap_info & 0x0420) |
        (next.security == RtwJoinPlan::Security::WPA2PSK ? 0x10 : 0));
    plan = next;
    return RtwJoinResult::Ready;
}
} // namespace RtwJoinPolicy

// No Apple objects, allocation, timers, MMIO or native events in this engine.
// The adapter must serialize calls and verify RX descriptor/FCS before receive.
class RtwJoin {
public:
    enum class Phase : uint8_t { Idle, AuthTx, AuthWait, AssocTx, AssocWait,
                                 Associated, Authorized, Failed };
    enum class Failure : uint8_t { None, Timeout, Transport, AuthRejected,
                                   AssocRejected, PeerLeft, Cancelled };
    static constexpr uint64_t ResponseMS = 350, PortMS = 10000;
    static constexpr uint8_t MaxAttempts = 3;
    static constexpr size_t FrameBytes = 384;

    bool begin(const RtwJoinPlan &plan, const uint8_t *local, uint64_t now) {
        if (ownsRadio() || !local || !RtwJoinRequest::unicast(local) ||
            !RtwJoinRequest::unicast(plan.bssid) || !memcmp(local, plan.bssid, 6) ||
            !plan.ssidLength || plan.ssidLength > 32 || !plan.rateCount ||
            plan.rateCount > 12 || plan.rsnLength > 257 ||
            (plan.capabilities & 3) != 1 ||
            (plan.security != RtwJoinPlan::Security::Open && plan.security != RtwJoinPlan::Security::WPA2PSK) ||
            !RtwJoinRequest::channel(static_cast<uint16_t>((plan.channel > 13 ? 0xd000 : 0x1000) | plan.channel)) ||
            (plan.security == RtwJoinPlan::Security::WPA2PSK &&
             !RtwJoinPolicy::rsnCCMPPSK(plan.rsn, plan.rsnLength, true)) ||
            (plan.security == RtwJoinPlan::Security::Open && (plan.rsnLength || (plan.capabilities & 0x10))) ||
            (plan.security == RtwJoinPlan::Security::WPA2PSK && !(plan.capabilities & 0x10))) return false;
        for (uint8_t i = 0; i < plan.rateCount; ++i)
            if (!RtwJoinPolicy::rateSupported(plan.rates[i], plan.channel > 13)) return false;
        _plan = plan;
        memcpy(_local, local, 6);
        ++_generation;
        _phase = Phase::AuthTx;
        _failure = Failure::None;
        _attempts = 0;
        _status = _aid = 0;
        _width = {_plan.channel,0,0};
        _vhtMask = 0;
        _htNegotiated = _shortGI = false;
        _htMcs0 = _htMcs1 = _htAmpduParams = 0;
        _sequence = static_cast<uint16_t>((_sequence + 1) & 0xfff);
        _deadline = deadline(now, ResponseMS);
        return true;
    }

    size_t frame(uint64_t generation, uint8_t *out, size_t capacity) const {
        if (generation != _generation || !out || capacity < FrameBytes ||
            (_phase != Phase::AuthTx && _phase != Phase::AssocTx)) return 0;
        memset(out, 0, FrameBytes);
        out[0] = _phase == Phase::AuthTx ? 0xb0 : 0;
        out[1] = _attempts ? 0x08 : 0; // Retry bit; retries reuse sequence control.
        memcpy(out + 4, _plan.bssid, 6);
        memcpy(out + 10, _local, 6);
        memcpy(out + 16, _plan.bssid, 6);
        put16(out + 22, static_cast<uint16_t>(_sequence << 4));
        if (_phase == Phase::AuthTx) {
            put16(out + 26, 1); // Open System algorithm 0, transaction 1.
            return 30;
        }
        put16(out + 24, _plan.capabilities);
        put16(out + 26, 3); // Listen interval in beacon intervals.
        size_t pos = 28;
        out[pos++] = 0;
        out[pos++] = _plan.ssidLength;
        memcpy(out + pos, _plan.ssid, _plan.ssidLength);
        pos += _plan.ssidLength;
        out[pos++] = 1;
        const uint8_t first = _plan.rateCount > 8 ? 8 : _plan.rateCount;
        out[pos++] = first;
        memcpy(out + pos, _plan.rates, first);
        pos += first;
        if (_plan.rateCount > first) {
            out[pos++] = 50;
            out[pos++] = static_cast<uint8_t>(_plan.rateCount - first);
            memcpy(out + pos, _plan.rates + first, _plan.rateCount - first);
            pos += _plan.rateCount - first;
        }
        memcpy(out + pos, _plan.rsn, _plan.rsnLength);
        pos += _plan.rsnLength;
        if (_plan.htSupported) {
            if (pos + 40 + (_plan.vht ? sizeof(RtwJoinPolicy::StationVhtIE) : 0) > capacity) return 0;
            // 802.11e QoS Capability (Tag 46).
            out[pos++] = 46;
            out[pos++] = 1;
            out[pos++] = 0x00;

            RtwJoinPolicy::htCapability(out + pos,_plan.width.bw != 0);
            pos += sizeof(RtwJoinPolicy::StationHt20IE);

            if (_plan.vht) {
                memcpy(out+pos,RtwJoinPolicy::StationVhtIE,sizeof(RtwJoinPolicy::StationVhtIE));
                pos += sizeof(RtwJoinPolicy::StationVhtIE);
            }
            // WMM Information Element (Tag 221, 7 bytes).
            static const uint8_t wmmInfo[9] = {
                221, 7, 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00
            };
            memcpy(out + pos, wmmInfo, sizeof(wmmInfo));
            pos += sizeof(wmmInfo);
        }
        return pos;
    }

    bool submitted(uint64_t generation, bool success, uint64_t now) {
        if (generation != _generation || (_phase != Phase::AuthTx && _phase != Phase::AssocTx))
            return false;
        if (now >= _deadline) { fail(Failure::Timeout); return false; }
        if (!success) { fail(Failure::Transport); return true; }
        ++_attempts;
        _phase = _phase == Phase::AuthTx ? Phase::AuthWait : Phase::AssocWait;
        _deadline = deadline(now, ResponseMS);
        return true;
    }

    void tick(uint64_t generation, uint64_t now) {
        if (generation != _generation || !ownsRadio() || _phase == Phase::Authorized ||
            now < _deadline) return;
        if ((_phase == Phase::AuthWait || _phase == Phase::AssocWait) && _attempts < MaxAttempts) {
            _phase = _phase == Phase::AuthWait ? Phase::AuthTx : Phase::AssocTx;
            _deadline = deadline(now, ResponseMS);
        } else fail(Failure::Timeout);
    }

    bool receive(uint64_t generation, const uint8_t *f, size_t n, uint64_t now) {
        if (generation != _generation || !ownsRadio() || !f || n < 24 ||
            (f[0] & 0x0f) || (f[1] & 0xc7) || (f[22] & 0x0f) ||
            memcmp(f + 4, _local, 6) || memcmp(f + 10, _plan.bssid, 6) ||
            memcmp(f + 16, _plan.bssid, 6)) return false;
        if (_phase != Phase::Authorized && now >= _deadline) {
            tick(generation, now);
            return false;
        }
        if ((f[0] == 0xc0 || f[0] == 0xa0) && n >= 26) {
            _status = RtwJoinRequest::u16(f + 24);
            fail(Failure::PeerLeft);
            return true;
        }
        if (_phase == Phase::AuthWait && f[0] == 0xb0 && n == 30 &&
            RtwJoinRequest::u16(f + 24) == 0 && RtwJoinRequest::u16(f + 26) == 2) {
            _status = RtwJoinRequest::u16(f + 28);
            if (_status) fail(Failure::AuthRejected);
            else {
                _phase = Phase::AssocTx;
                _attempts = 0;
                _sequence = static_cast<uint16_t>((_sequence + 1) & 0xfff);
                _deadline = deadline(now, ResponseMS);
            }
            return true;
        }
        if (_phase == Phase::AssocWait && f[0] == 0x10 && n >= 30) {
            const uint16_t status = RtwJoinRequest::u16(f + 26);
            if (status) { _status = status; fail(Failure::AssocRejected); return true; }
            const uint16_t aid = RtwJoinRequest::u16(f + 28);
            if ((aid & 0xc000) != 0xc000 || !(aid & 0x3fff) || (aid & 0x3fff) > 2007 ||
                (RtwJoinRequest::u16(f + 24) & 3) != 1 ||
                ((RtwJoinRequest::u16(f + 24) ^ _plan.capabilities) & 0x10) ||
                !responseRates(f + 30, n - 30))
                return false;
            _aid = aid & 0x3fff;
            _status = 0;
            parseAssocResponseHt(f + 30, n - 30, RtwJoinRequest::u16(f + 24));
            _phase = Phase::Associated;
            _deadline = deadline(now, PortMS);
            return true;
        }
        return false;
    }

    bool authorize(uint64_t generation, uint64_t now, bool nativeReady, bool dataReady,
                   bool eapolVerified, bool pairwiseKeyInstalled, bool groupKeyInstalled) {
        if (generation != _generation || _phase != Phase::Associated) return false;
        if (now >= _deadline) { fail(Failure::Timeout); return false; }
        if (!nativeReady || !dataReady || (_plan.security == RtwJoinPlan::Security::WPA2PSK &&
            (!eapolVerified || !pairwiseKeyInstalled || !groupKeyInstalled))) return false;
        _phase = Phase::Authorized;
        return true;
    }
    // Departure shares the station's management sequence space. It can follow
    // a failed exchange whose plan is still owned, before cancel clears it.
    size_t departureFrame(uint8_t *out, size_t capacity) {
        if (!out || capacity < 26 || !RtwJoinRequest::unicast(_plan.bssid) ||
            !RtwJoinRequest::unicast(_local)) return 0;
        memset(out, 0, 26);
        out[0] = 0xc0;
        memcpy(out + 4, _plan.bssid, 6);
        memcpy(out + 10, _local, 6);
        memcpy(out + 16, _plan.bssid, 6);
        _sequence = static_cast<uint16_t>((_sequence + 1) & 0xfff);
        put16(out + 22, static_cast<uint16_t>(_sequence << 4));
        put16(out + 24, 3); // Station leaving the BSS.
        return 26;
    }
    void cancel() {
        if (ownsRadio()) fail(Failure::Cancelled);
        ++_generation; // Every queued RX/timer/TX completion from the old join is stale.
        _plan = {};
        memset(_local, 0, sizeof(_local));
        _aid = 0;
        _width = {_plan.channel,0,0};
        _vhtMask = 0;
        _htNegotiated = _shortGI = false;
        _htMcs0 = _htMcs1 = _htAmpduParams = 0;
    }
    bool ownsRadio() const { return _phase != Phase::Idle && _phase != Phase::Failed; }
    bool dataAllowed() const { return _phase == Phase::Authorized; }
    Phase phase() const { return _phase; }
    Failure failure() const { return _failure; }
    uint64_t generation() const { return _generation; }
    uint64_t expires() const { return _deadline; }
    uint16_t status() const { return _status; }
    uint16_t aid() const { return _aid; }
    RtwStationPolicy::Width width() const { return _width; }
    uint32_t vhtMask() const { return _vhtMask; }
    bool htNegotiated() const { return _htNegotiated; }
    uint8_t htMcs0() const { return _htMcs0; }
    uint8_t htMcs1() const { return _htMcs1; }
    uint8_t htAmpduParams() const { return _htAmpduParams; }
    bool shortGI() const { return _shortGI; }
    const RtwWmmParameters &wmm() const { return _wmm; }

private:
    static void put16(uint8_t *p, uint16_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); }
    static uint64_t deadline(uint64_t now, uint64_t delay) {
        return now > UINT64_MAX - delay ? UINT64_MAX : now + delay;
    }
    void fail(Failure why) { _failure = why; _phase = Phase::Failed; _aid = 0; }
    void parseAssocResponseHt(const uint8_t *p, size_t n, uint16_t capabilities) {
        _wmm = {};
        _width = {_plan.channel,0,0};
        _vhtMask = 0;
        _htNegotiated = _shortGI = false;
        _htMcs0 = _htMcs1 = _htAmpduParams = 0;
        if (!_plan.htSupported) return;
        bool respHt = false, respWmm = false;
        uint16_t respHtCap = 0, respVhtMap = 0xffff;
        RtwJoinPolicy::Operation op;
        bool respSgi80 = false, respVht = false;
        uint8_t respMcs0 = 0, respMcs1 = 0, respAmpdu = 0;
        for (size_t pos = 0; pos + 2 <= n;) {
            const uint8_t tag = p[pos], len = p[pos + 1];
            if (size_t(len) + 2 > n - pos) break;
            const uint8_t *val = p + pos + 2;
            op.read(tag,val,len);
            if (tag == 191 && len == 12) {
                if (respVht) return;
                respVht = true;
                respVhtMap = RtwJoinRequest::u16(val+4);
                respSgi80 = val[0] & 0x20;
            } else if (tag == 45 && len == 26) {
                if (respHt) return;
                respHt = true;
                respHtCap = RtwJoinRequest::u16(val);
                respAmpdu = val[2];
                respMcs0 = val[3];
                respMcs1 = val[4];
            } else if (tag == 221 && RtwWmmParameters::isWmm(val, len)) {
                _wmm = RtwWmmParameters::decode(val, len, _plan.channel, capabilities);
                respWmm = val[4] == 0 || _wmm.slotUS != 0;
            }
            pos += size_t(len) + 2;
        }
        const uint8_t mcs0 = static_cast<uint8_t>(_plan.apHtMcs0 & respMcs0);
        const uint8_t mcs1 = static_cast<uint8_t>(_plan.apHtMcs1 & respMcs1);
        if (respHt && respWmm && mcs0 != 0) {
            _htNegotiated = true;
            _htMcs0 = mcs0;
            _htMcs1 = mcs1;
            _htAmpduParams = respAmpdu;
            const bool ac = _plan.vht && (respVhtMap & 3) != 3;
            const auto chosen = op.choose(_plan.channel,(respHtCap & 2) &&
                (_plan.channel > 14 || !(respHtCap & 0x4000)),ac);
            if (chosen.bw && _plan.width.bw && chosen.secondaryCenter() == _plan.width.secondaryCenter()) {
                if (chosen.bw == 2 && _plan.width.bw == 2 && chosen.center == _plan.width.center) _width = chosen;
                else _width = {chosen.secondaryCenter(),1,uint8_t(_plan.channel > chosen.secondaryCenter() ? 1 : 2)};
            }
            if (ac) _vhtMask = RtwJoinPolicy::vhtRates(_plan.apVhtMap,respVhtMap,_width.bw);
            _shortGI = _width.bw == 2 ? (respSgi80 && _plan.apSgi80) :
                (respHtCap & _plan.apHtCapInfo & (1U << (5+_width.bw))) != 0;
        }
    }
    bool responseRates(const uint8_t *p, size_t n) const {
        bool seen = false, extended = false, common = false;
        for (size_t pos = 0; pos < n;) {
            if (n - pos < 2 || size_t(p[pos + 1]) + 2 > n - pos) return false;
            const uint8_t tag = p[pos], len = p[pos + 1];
            if (tag == 1 || tag == 50) {
                bool &found = tag == 1 ? seen : extended;
                if (found || !len || (tag == 1 && len > 8)) return false;
                found = true;
                for (size_t i = pos + 2; i < pos + 2 + len; ++i) {
                    bool negotiated = false;
                    for (uint8_t j = 0; j < _plan.rateCount; ++j)
                        if ((p[i] & 0x7f) == (_plan.rates[j] & 0x7f)) negotiated = true;
                    if (!negotiated && (p[i] & 0x80)) return false;
                    common |= negotiated;
                }
            }
            pos += size_t(len) + 2;
        }
        return seen && common;
    }
    RtwJoinPlan _plan;
    uint8_t _local[6] = {};
    uint64_t _generation = 0, _deadline = 0;
    uint16_t _status = 0, _aid = 0, _sequence = 0;
    uint8_t _attempts = 0;
    RtwStationPolicy::Width _width;
    uint32_t _vhtMask = 0;
    bool _htNegotiated = false, _shortGI = false;
    RtwWmmParameters _wmm;
    uint8_t _htMcs0 = 0, _htMcs1 = 0, _htAmpduParams = 0;
    Phase _phase = Phase::Idle;
    Failure _failure = Failure::None;
};

#endif
