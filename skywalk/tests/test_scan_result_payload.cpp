#include "RtwScanResult24G720.hpp"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t littleEndian(const uint8_t *bytes, size_t count) {
    uint32_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= uint32_t(bytes[i]) << (i * 8);
    return value;
}

struct RtwScanResult24G720 {
    BeaconMetaData metadata;
    uint8_t ies[30];
};

// Synthetic fixture: SSID present, on-channel RSSI, both noise fields valid.
// No bit 0 policy bypass, FILS, multi-BSSID, security or vendor IEs.
constexpr RtwScanResult24G720 kRtwScanResult24G720 = {
    {30, 0x1006, "SampleNet", 9, 6, 0,
     {0x02, 0x36, 0x70, 0x00, 0x00, 0x01}, 0,
     -45, -95, -95, 100, 0x0001, 0x7046},
    {0, 9, 'S', 'a', 'm', 'p', 'l', 'e', 'N', 'e', 't',
     1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24,
     3, 1, 6,
     50, 4, 0x30, 0x48, 0x60, 0x6c}
};

static_assert(offsetof(RtwScanResult24G720, ies) == 0x40, "IE input offset");
static_assert(sizeof(RtwScanResult24G720) == 0x40 + 30, "result input size");
static_assert(kRtwScanResult24G720.metadata.ie_len == sizeof(kRtwScanResult24G720.ies),
              "IE length excludes metadata and any 802.11 frame header");
static_assert(sizeof(RtwScanResult24G720) <= 0x840, "native result input limit");

static void wireMetadata() {
    const auto &payload = kRtwScanResult24G720;
    const auto *wire = reinterpret_cast<const uint8_t *>(&payload);
    assert(sizeof(payload) >= 0x40 && sizeof(payload) <= 0x840);
    assert(littleEndian(wire, 4) == sizeof(payload) - 0x40);
    assert(littleEndian(wire + 4, 2) == 0x1006);
    assert(wire[0x26] == 9 && wire[0x26] <= 32);
    assert(memcmp(wire + 6, "SampleNet", wire[0x26]) == 0);
    for (size_t i = 6 + wire[0x26]; i < 0x26; ++i) assert(wire[i] == 0);
    assert(wire[0x27] == 6 && wire[0x28] == 0 && wire[0x2f] == 0);
    assert((wire[0x29] & 3) == 2); // Locally administered unicast BSSID.
    assert(littleEndian(wire + 0x30, 4) == static_cast<uint32_t>(-45));
    assert(littleEndian(wire + 0x34, 2) == static_cast<uint16_t>(-95));
    assert(littleEndian(wire + 0x36, 2) == static_cast<uint16_t>(-95));
    assert(littleEndian(wire + 0x38, 2) == 100);
    assert(littleEndian(wire + 0x3a, 2) == 1); // ESS, without privacy or IBSS.
    assert(littleEndian(wire + 0x3c, 4) == 0x7046);
}

static void boundedInformationElements() {
    const auto &payload = kRtwScanResult24G720;
    size_t offset = 0, rates = 0;
    unsigned seen = 0;
    while (offset < sizeof(payload.ies)) {
        assert(sizeof(payload.ies) - offset >= 2);
        uint8_t tag = payload.ies[offset++];
        size_t length = payload.ies[offset++];
        assert(length <= sizeof(payload.ies) - offset);
        const uint8_t *data = payload.ies + offset;
        unsigned bit = 0;
        switch (tag) {
            case 0:
                bit = 1;
                assert(length == payload.metadata.ssid_len && length <= 32);
                assert(memcmp(data, payload.metadata.ssid, length) == 0);
                break;
            case 1:
            case 50:
                bit = tag == 1 ? 2 : 8;
                assert(length > 0 && length <= (tag == 1 ? 8U : 15U));
                for (size_t i = 0; i < length; ++i) assert((data[i] & 0x7f) != 0);
                rates += length;
                break;
            case 3:
                bit = 4;
                assert(length == 1 && data[0] == payload.metadata.channel);
                assert(data[0] == (payload.metadata.chan_sw_spec & 0xff));
                break;
            default:
                assert(false && "fixture exceeds the audited native IE branches");
        }
        assert((seen & bit) == 0);
        seen |= bit;
        offset += length;
    }
    assert(offset == payload.metadata.ie_len && seen == 15);
    assert(rates == 12 && rates <= 15);
}

int main() {
    wireMetadata();
    boundedInformationElements();
    puts("Scan result payload: 2 wire-format checks passed (no native execution).");
}
