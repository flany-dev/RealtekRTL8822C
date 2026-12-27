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
// Bounded prefix of the native 400-channel response. Its country bytes
// are caller input and must survive the GET.
struct apple80211_country_channel_data {
    uint32_t version, num_channels;
    uint8_t country[3], reserved;
    apple80211_channel channels[128];
};
struct scanHomeAndAwayTime { uint32_t milliseconds; };
struct apple80211_wcl_real_time_mode { uint8_t enabled; };
static_assert(offsetof(apple80211_country_channel_data, country) == 8 &&
              offsetof(apple80211_country_channel_data, channels) == 12, "country channels prefix");
static_assert(sizeof(scanHomeAndAwayTime) == 4, "scan timing request");
// Prefixes written by the target's station getters. RATE is integer Mbps.
struct apple80211_rate_data { uint32_t version, radios, mbps; };
struct apple80211_mcs_data { uint32_t version, mcs; };
struct apple80211_guard_interval_data { uint32_t version, nanoseconds; };
struct apple80211_mcs_vht_data { uint32_t version, mcs, streams, mhz, nanoseconds; };
struct apple80211_vht_capability { uint32_t version; uint8_t ie[14]; } __attribute__((packed));
static_assert(sizeof(apple80211_mcs_vht_data) == 20 && sizeof(apple80211_vht_capability) == 18,
              "VHT output prefixes");
struct apple80211_ht_capability {
    uint32_t version;
    uint8_t hc_id;
    uint8_t wireIE[27];
};
// WCLConfigManager::loadChannelInfo requests the full 0xc86 bytes.
struct apple80211ChannelInfo {
    struct Entry { uint16_t spec; uint8_t reserved[4], primary, flags; } entries[400];
    uint16_t count;
    uint8_t country[3], supports6E;
};
static_assert(sizeof(apple80211ChannelInfo) == 0xc86 &&
              offsetof(apple80211ChannelInfo,count) == 0xc80 &&
              offsetof(apple80211ChannelInfo,country) == 0xc82 &&
              offsetof(apple80211ChannelInfo::Entry,primary) == 6,"WCL channel info layout");
struct apple80211_channels_info {
    uint32_t version;
    uint32_t reserved04;
    uint8_t country[3], reserved0b;
    uint16_t num_chan_specs;
    uint16_t chan_spec[400];
    uint8_t chan_num[400];
    uint8_t reserved4be[0x2720 - 0x4be];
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

constexpr uint32_t APPLE80211_C_FLAG_20MHZ = 0x2;
constexpr uint32_t APPLE80211_C_FLAG_2GHZ = 0x8;
constexpr uint32_t APPLE80211_C_FLAG_5GHZ = 0x10;
constexpr uint32_t rtwChannelFlags20(uint8_t channel) {
    return APPLE80211_C_FLAG_20MHZ | (channel > 14 ? APPLE80211_C_FLAG_5GHZ : APPLE80211_C_FLAG_2GHZ);
}
constexpr uint32_t APPLE80211_M_COUNTRY_CODE_CHANGED = 11;
constexpr uint32_t kWCLDriverCountryChanged = 0xe0;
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
static_assert(offsetof(apple80211_channels_info, country) == 8 &&
              offsetof(apple80211_channels_info, num_chan_specs) == 0xc,"country and spec count");
static_assert(offsetof(apple80211_channels_info, chan_spec) == 0xe, "channel specifications");
static_assert(offsetof(apple80211_channels_info, chan_num) == 0x32e, "channel numbers");
static_assert(sizeof(apple80211_channels_info) == 0x2720, "public channel info");
static_assert(sizeof(apple80211_ht_capability) == 32, "HT capability IE output");
static_assert(sizeof(apple80211_version_data) == 0x108, "version output");
static_assert(offsetof(apple80211_version_data, string) == 6, "version string");
static_assert(sizeof(apple80211_capability_data) == 20, "bounded capabilities output");
static_assert(sizeof(apple80211_power_data) == 24, "power output");
static_assert(sizeof(apple80211_country_code_data) == 8, "country output");
