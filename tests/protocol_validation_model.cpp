// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "RtwWpaCapabilities.hpp"
#include "RTL8822CUserClientShared.h"

static_assert(static_cast<int>(RtwBssSecurityOpen) == kRTL8822CScanSecurityOpen &&
              static_cast<int>(RtwBssSecurityWpa) == kRTL8822CScanSecurityWpa &&
              static_cast<int>(RtwBssSecurityWpa2) == kRTL8822CScanSecurityWpa2 &&
              static_cast<int>(RtwBssSecurityUnsupported) ==
                  kRTL8822CScanSecurityUnsupported,
              "BSS parser and snapshot security values must agree");

static bool acceptsWpa2PskCcmp(const std::vector<uint8_t>& ie) {
    RtwWpaCapabilities caps = {};
    return rtwParseRsnCapabilities(ie.data(), ie.size(), &caps) && caps.rsnValid;
}

static std::vector<uint8_t> validRsn() {
    return {48, 20, 1, 0,
            0x00,0x0f,0xac,0x04,
            1,0, 0x00,0x0f,0xac,0x04,
            1,0, 0x00,0x0f,0xac,0x02,
            0,0};
}

static void testRsnCapabilities() {
    std::vector<uint8_t> rsn = validRsn();
    assert(acceptsWpa2PskCcmp(rsn));
    rsn.resize(20); // RSN capabilities are optional.
    rsn[1] = 18;
    assert(acceptsWpa2PskCcmp(rsn));

    for (size_t length = 0; length < 20; length++) {
        rsn = validRsn();
        rsn.resize(length);
        if (length >= 2) rsn[1] = static_cast<uint8_t>(length - 2);
        assert(!acceptsWpa2PskCcmp(rsn));
    }
    for (size_t index : {size_t(7), size_t(13), size_t(19)}) {
        rsn = validRsn();
        rsn[index] = index == 19 ? 1 : 2; // Enterprise, group/pairwise TKIP.
        RtwWpaCapabilities caps = {};
        assert(rtwParseRsnCapabilities(rsn.data(), rsn.size(), &caps));
        assert(!caps.rsnValid);
        assert(rtwClassifyBssSecurity(true, true, false, caps) ==
               RtwBssSecurityUnsupported);
    }
    rsn = validRsn();
    rsn[8] = 0; // Empty pairwise list.
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[14] = 0xff; // Oversized AKM list.
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[20] = 0x80; // PMF capable without requiring it.
    assert(acceptsWpa2PskCcmp(rsn));
    rsn[20] |= 0x40;
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[14] = 2; // PSK + SAE transition mode, PMF optional.
    rsn.insert(rsn.begin() + 20, {0x00, 0x0f, 0xac, 0x08});
    rsn[1] = static_cast<uint8_t>(rsn.size() - 2);
    assert(acceptsWpa2PskCcmp(rsn));

    // Exercise every optional-tail boundary with consistent outer IE lengths.
    rsn = validRsn();
    rsn.insert(rsn.end(), {1, 0}); // One PMKID.
    rsn.resize(rsn.size() + 16, 0);
    rsn.insert(rsn.end(), {0x00, 0x0f, 0xac, 0x06});
    const std::vector<uint8_t> full = rsn;
    for (size_t length = 20; length <= full.size(); length++) {
        rsn.assign(full.begin(), full.begin() + length);
        rsn[1] = static_cast<uint8_t>(length - 2);
        assert(acceptsWpa2PskCcmp(rsn) ==
               (length == 20 || length == 22 || length == 40 || length == 44));
    }
    rsn = validRsn();
    rsn.insert(rsn.end(), {0, 0, 0x00, 0x0f, 0xac, 0x06});
    rsn[1] = static_cast<uint8_t>(rsn.size() - 2);
    assert(acceptsWpa2PskCcmp(rsn));
    rsn.push_back(0); // No defined field after group management cipher.
    rsn[1]++;
    assert(!acceptsWpa2PskCcmp(rsn));

    RtwWpaCapabilities caps = {};
    rsn = validRsn();
    assert(rtwParseRsnCapabilities(rsn.data(), rsn.size(), &caps));
    assert(caps.rsnValid);
    assert(!rtwParseRsnCapabilities(nullptr, 0, &caps));
    assert(!caps.rsnValid && !caps.rsnPskCcmp && !caps.rsnGroupCcmp);
    assert(!rtwParseRsnCapabilities(rsn.data(), rsn.size(), nullptr));
    assert(rtwClassifyBssSecurity(false, false, false, caps) == RtwBssSecurityOpen);
    assert(rtwClassifyBssSecurity(true, false, false, caps) == RtwBssSecurityUnsupported);
    assert(rtwClassifyBssSecurity(false, false, true, caps) == RtwBssSecurityUnsupported);
    // An oversized IE is present but cannot be stored by the BSS cache.
    assert(rtwClassifyBssSecurity(false, true, false, caps) == RtwBssSecurityUnsupported);
}

int main() {
    testRsnCapabilities();
    std::vector<uint8_t> rsn = validRsn();
    assert(acceptsWpa2PskCcmp(rsn));
    rsn.pop_back();
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[8] = 2; // Claims two pairwise suites but carries only one.
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[19] = 8; // SAE instead of PSK.
    assert(!acceptsWpa2PskCcmp(rsn));
    rsn = validRsn();
    rsn[20] = 0x40; // Management-frame protection required.
    assert(!acceptsWpa2PskCcmp(rsn));

    // EAPOL flags, lengths and PN checks exercise the real station in ethernet_wpa_test.cpp.
    std::vector<uint8_t> mixed = validRsn();
    const uint8_t wpa[] = {221, 22, 0x00,0x50,0xf2,0x01, 1,0,
                           0x00,0x50,0xf2,0x02, 1,0,
                           0x00,0x50,0xf2,0x02, 1,0,
                           0x00,0x50,0xf2,0x02};
    RtwWpaCapabilities mixedCaps = rtwChooseWpaCapabilities(
        mixed.data(), mixed.size(), wpa, sizeof(wpa));
    assert(mixedCaps.hasRsn && mixedCaps.hasWpa && mixedCaps.rsnValid);
    assert(rtwClassifyBssSecurity(true, true, true, mixedCaps) == RtwBssSecurityWpa2);
    mixed[19] = 8; // SAE is present as the only AKM.
    mixedCaps = rtwChooseWpaCapabilities(mixed.data(), mixed.size(),
                                         wpa, sizeof(wpa));
    assert(mixedCaps.hasRsn && mixedCaps.hasWpa && !mixedCaps.rsnValid);
    assert(!rtwParseRsnCapabilities(mixed.data(), mixed.size() - 1,
                                     &mixedCaps));
    return 0;
}
