// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#ifndef RTL8822C_USER_CLIENT_SHARED_H
#define RTL8822C_USER_CLIENT_SHARED_H

#include <stdint.h>

#define RTL8822C_USER_CLIENT_TYPE 0U
#define RTL8822C_USER_CLIENT_PROTOCOL_VERSION 2U
#define RTL8822C_SCAN_SNAPSHOT_VERSION 3U
#define RTL8822C_SCAN_SNAPSHOT_MAX_ENTRIES 32U
#define RTL8822C_REGION_HANDOFF_VERSION 1U

enum RTL8822CScanSecurityMode {
    kRTL8822CScanSecurityOpen = 0,
    kRTL8822CScanSecurityWpa = 1,
    kRTL8822CScanSecurityWpa2 = 2,
    kRTL8822CScanSecurityUnsupported = 3
};

static inline uint8_t RTL8822CScanSecurityForSnapshot(
    uint8_t mode, uint8_t secure, uint8_t hasRsn, uint32_t version) {
    if ((mode == kRTL8822CScanSecurityOpen && secure) ||
        mode > kRTL8822CScanSecurityUnsupported)
        mode = kRTL8822CScanSecurityUnsupported;
    // Protocol-v2 apps treat every value other than 1/2 as Open.
    if (version == RTL8822C_USER_CLIENT_PROTOCOL_VERSION &&
        mode == kRTL8822CScanSecurityUnsupported)
        return hasRsn ? kRTL8822CScanSecurityWpa2 : kRTL8822CScanSecurityWpa;
    return mode;
}

enum RTL8822CScanEntryFlags {
    kRTL8822CScanEntryHidden = 1U << 0,
    kRTL8822CScanEntrySecure = 1U << 1,
    kRTL8822CScanEntryCck = 1U << 2,
    kRTL8822CScanEntryHt = 1U << 3,
    kRTL8822CScanEntryVht = 1U << 4,
    kRTL8822CScanEntryWmm = 1U << 5,
    kRTL8822CScanEntryConnectable = 1U << 6,
    kRTL8822CScanEntryDfsRequired = 1U << 7
};

enum RTL8822CUserCommand {
    kRTL8822CUserCommandUpdateStatus = 1,
    kRTL8822CUserCommandScan = 2,
    kRTL8822CUserCommandConnect = 3,
    kRTL8822CUserCommandDisconnect = 4,
    kRTL8822CUserCommandSetInterfaceEnabled = 5,
    kRTL8822CUserCommandDirectedScan = 6,
    kRTL8822CUserCommandCancelConnection = 7,
    kRTL8822CUserCommandPassiveScan = 8
};

enum RTL8822CUserClientSelector {
    kRTL8822CUserClientSelectorCommand = 0,
    kRTL8822CUserClientSelectorScanSnapshot = 1,
    kRTL8822CUserClientSelectorScanSnapshotV3 = 2,
    kRTL8822CUserClientSelectorSetSystemRegion = 3,
    kRTL8822CUserClientSelectorConnectBss = 4,
    kRTL8822CUserClientSelectorCount = 5
};

struct RTL8822CUserClientCommand {
    uint32_t version;
    uint32_t command;
    uint32_t enabled;
    uint32_t reserved;
    char ssid[33];
    char password[65];
};

// Additive selector. Never reinterpret the original command or its padding.
struct RTL8822CUserClientBss {
    struct RTL8822CUserClientCommand request;
    uint8_t bssid[6];
    uint8_t reserved[2];
};

static inline uint8_t RTL8822CValidBssid(const uint8_t* bssid) {
    if (!bssid || (bssid[0] & 1)) return 0;
    return (bssid[0] | bssid[1] | bssid[2] | bssid[3] | bssid[4] | bssid[5]) != 0;
}

static inline uint8_t RTL8822CBssRequestIsValid(const struct RTL8822CUserClientBss* input) {
    return input && !input->reserved[0] && !input->reserved[1] &&
        input->request.command == kRTL8822CUserCommandConnect && RTL8822CValidBssid(input->bssid);
}

struct RTL8822CUserClientRegion {
    uint32_t version;
    uint32_t reserved;
    char alpha2[3];
    uint8_t padding;
};

static inline uint8_t RTL8822CUserClientRegionIsValid(
    const struct RTL8822CUserClientRegion* region) {
    if (!region || region->version != RTL8822C_REGION_HANDOFF_VERSION ||
        region->reserved != 0 || region->padding != 0 ||
        region->alpha2[2] != '\0')
        return 0;
    if (region->alpha2[0] == '0' && region->alpha2[1] == '0') return 1;
    return region->alpha2[0] >= 'A' && region->alpha2[0] <= 'Z' &&
           region->alpha2[1] >= 'A' && region->alpha2[1] <= 'Z' ? 1 : 0;
}

struct RTL8822CUserClientScanEntry {
    uint8_t bssid[6];
    uint8_t ssidLength;
    uint8_t securityMode;
    int32_t rssi;
    uint16_t primaryChannel;
    uint16_t centerChannel;
    uint8_t bandwidth;
    uint8_t flags;
    uint16_t reserved;
    uint32_t lastSeenAgeMs;
    char ssid[33];
    uint8_t padding[7];
};

struct RTL8822CUserClientScanSnapshot {
    uint32_t version;
    uint32_t generation;
    uint32_t count;
    uint32_t entrySize;
    struct RTL8822CUserClientScanEntry entries[RTL8822C_SCAN_SNAPSHOT_MAX_ENTRIES];
};

#endif
