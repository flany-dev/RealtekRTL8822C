#ifndef RTW_JOIN_COMPLETION_24G720_HPP
#define RTW_JOIN_COMPLETION_24G720_HPP

#include "RtwJoin.hpp"

// Independently modeled from the exact 24G720 producer/consumer. This builder
// cannot encode a successful native connection while ordinary data is closed.
constexpr uint32_t kWCLDriverAuthAssocComplete24G720 = 0xd3;
constexpr uint32_t kWCLDriverConnectComplete24G720 = 0xd5;
constexpr uint32_t kWCLDriverJoinAbort24G720 = 0xd6;
constexpr uint32_t kWCLDriverLinkStatusInd24H32 = 0xd8;

// apple80211_assoc_event as consumed by WCLJoinRequest::updateAuthAssocStatus
// on 24G720.  The two status pairs are native BSS/firmware status values; for
// an Open success the producer leaves both pairs at zero and uses 0xffff as
// the internal status sentinel.  The object is fully owned by the caller and
// is valid only for the synchronous CommonGlue dispatch.
struct RtwJoinAuthAssoc24G720 {
    uint8_t bytes[0x1c] = {};

    bool build(const uint8_t *bssid) {
        if (!bssid || !RtwJoinRequest::unicast(bssid)) return false;
        memset(bytes, 0, sizeof(bytes));
        // Overall IEEE status is zero; the native successful producer's
        // internal status remains the no-error sentinel.
        bytes[0] = 0;
        bytes[1] = 0;
        bytes[2] = 0xff;
        bytes[3] = 0xff;
        bytes[4] = 1; // update both authentication/association records
        memcpy(bytes + 5, bssid, 6);
        return true;
    }
};

struct RtwJoinFailure24G720 {
    uint8_t bytes[0xa4] = {};
    // 24H350 handleSupplicantEvent and updateConnectCompleteEvent.
    // Carry the native supplicant failure and, for a four-way timeout,
    // the extended timeout code. This is not proof of a mistyped password.
    bool buildKeyFailure(const uint8_t *bssid, uint16_t peerReason) {
        const bool timeout = !peerReason || peerReason == 15;
        if (!build(bssid, 0x3f6, timeout ? 0xe00002d6U : 0xe00002e2U)) return false;
        const uint16_t extended = timeout ? 0x3ed : 0xffff;
        bytes[2] = static_cast<uint8_t>(extended);
        bytes[3] = static_cast<uint8_t>(extended >> 8);
        return true;
    }
    bool build(const uint8_t *bssid, uint16_t ieeeFailure, uint32_t localError) {
        memset(bytes, 0, sizeof(bytes));
        if (!bssid || !RtwJoinRequest::unicast(bssid) || !ieeeFailure || !localError) return false;
        bytes[0] = static_cast<uint8_t>(ieeeFailure);
        bytes[1] = static_cast<uint8_t>(ieeeFailure >> 8);
        memcpy(bytes + 4, bssid, 6);
        for (unsigned i = 0; i < 4; ++i) bytes[12 + i] = static_cast<uint8_t>(localError >> (8 * i));
        return true;
    }
};
struct RtwJoinLinkStatus24H32 {
    uint8_t bytes[0x0c] = {};

    bool build(const uint8_t *bssid, bool up, uint32_t reason = 0xff) {
        memset(bytes, 0, sizeof(bytes));
        if (up) {
            if (!bssid || !RtwJoinRequest::unicast(bssid)) return false;
            memcpy(bytes, bssid, 6);
        } else if (bssid) {
            memcpy(bytes, bssid, 6);
        }
        bytes[6] = up ? 1 : 0;
        bytes[7] = 0; // isDebounceOnGoing = false
        for (unsigned i = 0; i < 4; ++i)
            bytes[8 + i] = static_cast<uint8_t>(reason >> (8 * i));
        return true;
    }
};

struct RtwJoinSuccess24H32 {
    uint8_t bytes[0xa4] = {};

    bool build(const uint8_t *bssid) {
        memset(bytes, 0, sizeof(bytes));
        if (!bssid || !RtwJoinRequest::unicast(bssid)) return false;
        memcpy(bytes + 4, bssid, 6);
        return true;
    }
};

static_assert(sizeof(RtwJoinAuthAssoc24G720) == 0x1c,
              "24G720 authentication/association completion input size");
static_assert(sizeof(RtwJoinFailure24G720) == 0xa4, "24G720 connection-complete input size");
static_assert(sizeof(RtwJoinLinkStatus24H32) == 0x0c, "24H32 link status indication size");
static_assert(sizeof(RtwJoinSuccess24H32) == 0xa4, "24H32 connection-complete success size");

#endif
