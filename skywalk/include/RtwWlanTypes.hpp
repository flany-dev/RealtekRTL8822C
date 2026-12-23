// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <stddef.h>
#include <stdint.h>

// Project-owned ABI views for the payloads this frontend accesses. Other
// protocol arguments remain incomplete types. See docs/WLAN_ABI.md.
enum IO80211LinkState : int {};

struct apple80211_channel {
    uint32_t version;
    uint32_t channel;
    uint32_t flags;
};
struct apple80211_channel_data {
    uint32_t version;
    apple80211_channel channel;
};
struct apple80211_powersave_data {
    uint32_t version;
    uint32_t powersave_level;
};
struct apple80211_opmode_data {
    uint32_t version;
    uint32_t op_mode;
};
struct apple80211_rssi_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t reserved08;
    int32_t rssi[4];
    int32_t aggregate_rssi;
    uint8_t reserved20[0x14];
};
struct apple80211_sup_channel_data {
    uint32_t version;
    uint32_t num_channels;
    apple80211_channel supported_channels[128];
};
struct apple80211_ht_capability {
    uint32_t version;
    uint8_t hc_id;
    uint8_t wireIE[27];
};
// Bounded output used by this frontend. The native Broadcom implementation
// also uses a larger record, which this code never accesses.
struct apple80211_channels_info {
    uint32_t version;
    uint32_t reserved04;
    uint16_t num_chan_specs;
    uint16_t chan_spec[128];
    uint8_t chan_num[128];
    uint8_t reserved18a[0xa0c - 0x18a];
} __attribute__((packed));
struct apple80211_version_data {
    uint32_t version;
    uint16_t string_len;
    char string[256];
};
struct apple80211_capability_data {
    uint32_t version;
    uint8_t capabilities[14];
};
struct apple80211_power_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t power_state[4];
};
struct apple80211_country_code_data {
    uint32_t version;
    uint8_t cc[3];
};

constexpr uint32_t APPLE80211_C_FLAG_2GHZ = 0x2;
constexpr uint32_t APPLE80211_C_FLAG_20MHZ = 0x8;
constexpr uint32_t APPLE80211_M_DRIVER_AVAILABLE = 0x37;
constexpr uint32_t APPLE80211_M_SCAN_DONE = 0x0a;
constexpr uint32_t APPLE80211_M_POWER_CHANGED = 1;

static_assert(sizeof(apple80211_channel) == 12, "channel record");
static_assert(sizeof(apple80211_channel_data) == 16, "channel output");
static_assert(sizeof(apple80211_powersave_data) == 8, "power save output");
static_assert(sizeof(apple80211_opmode_data) == 8, "operating mode output");
static_assert(sizeof(apple80211_rssi_data) == 0x34, "RSSI output");
static_assert(offsetof(apple80211_rssi_data, rssi) == 0xc, "RSSI chains");
static_assert(offsetof(apple80211_rssi_data, aggregate_rssi) == 0x1c, "RSSI aggregate");
static_assert(sizeof(apple80211_sup_channel_data) == 0x608, "bounded channel output");
static_assert(offsetof(apple80211_channels_info, chan_spec) == 0xa, "channel specifications");
static_assert(offsetof(apple80211_channels_info, chan_num) == 0x10a, "channel numbers");
static_assert(sizeof(apple80211_channels_info) == 0xa0c, "bounded country-channel output");
static_assert(sizeof(apple80211_ht_capability) == 32, "HT capability IE output");
static_assert(sizeof(apple80211_version_data) == 0x108, "version output");
static_assert(offsetof(apple80211_version_data, string) == 6, "version string");
static_assert(sizeof(apple80211_capability_data) == 20, "bounded capabilities output");
static_assert(sizeof(apple80211_power_data) == 24, "power output");
static_assert(sizeof(apple80211_country_code_data) == 8, "country output");
