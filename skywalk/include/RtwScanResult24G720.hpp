#ifndef RTW_SCAN_RESULT_24G720_HPP
#define RTW_SCAN_RESULT_24G720_HPP

#include <stddef.h>
#include <stdint.h>

// 24G720 ScanResultEventHandler: this record is followed by IE TLVs, not a frame.
struct BeaconMetaData {
    uint32_t ie_len;
    uint16_t chan_sw_spec;
    char ssid[32];
    uint8_t ssid_len;
    uint8_t channel;
    uint8_t pad;
    uint8_t bssid[6];
    uint8_t pad2;
    int32_t rssi;
    int16_t noise0;
    int16_t noise;
    uint16_t beacon_int;
    uint16_t cap_info;
    uint32_t flags;
} __attribute__((packed));

static_assert(sizeof(BeaconMetaData) == 0x40, "BeaconMetaData size");
static_assert(offsetof(BeaconMetaData, ie_len) == 0x00, "ie_len offset");
static_assert(offsetof(BeaconMetaData, chan_sw_spec) == 0x04, "chan_sw_spec offset");
static_assert(offsetof(BeaconMetaData, ssid) == 0x06, "ssid offset");
static_assert(offsetof(BeaconMetaData, ssid_len) == 0x26, "ssid_len offset");
static_assert(offsetof(BeaconMetaData, channel) == 0x27, "channel offset");
static_assert(offsetof(BeaconMetaData, bssid) == 0x29, "bssid offset");
static_assert(offsetof(BeaconMetaData, rssi) == 0x30, "rssi offset");
static_assert(offsetof(BeaconMetaData, noise0) == 0x34, "noise0 offset");
static_assert(offsetof(BeaconMetaData, noise) == 0x36, "noise offset");
static_assert(offsetof(BeaconMetaData, beacon_int) == 0x38, "beacon_int offset");
static_assert(offsetof(BeaconMetaData, cap_info) == 0x3a, "cap_info offset");
static_assert(offsetof(BeaconMetaData, flags) == 0x3c, "flags offset");

#ifndef KERNEL
#endif

#endif
