#ifndef RTW_CHANNEL_20_HPP
#define RTW_CHANNEL_20_HPP

#include "RtwPassiveScan.hpp"

// RTL8822C 20/40/80 MHz band fields, from the local rtw88 behavioral reference.
// Values are unshifted, as consumed by write32Mask. Not an Apple ABI record.
struct RtwChannel20 {
    struct Field { uint32_t address, mask, value; };
    static constexpr size_t FieldCount = 9;
    Field fields[FieldCount] = {};
    uint32_t rfBits = 0;
    static constexpr uint32_t RFMask = 0x733ff;

    static bool make(uint32_t channel, uint32_t flags, uint8_t bandwidth,
                     uint8_t primary, RtwChannel20 &out) {
        bool allowed = false;
        for (uint8_t c : kRtwPassiveScanChannels) allowed |= c == channel;
        if (bandwidth) {
            if (channel > 255 || RtwStationPolicy::slot(channel,bandwidth) == 255 ||
                !primary || primary > (1U << bandwidth)) return false;
            allowed = true;
        }
        if (!allowed || (!bandwidth && primary) || (flags & ~1U) ||
            (channel <= 13 && (flags & 1U))) return false;
        bool five = channel > 14;
        uint32_t agc = !five ? 6 : channel <= 64 ? 1 : channel <= 144 ? 2 : 3;
        uint32_t sco = !five ? (channel >= 13 ? 0x969 : channel >= 11 ? 0x96a : 0x9aa) :
            channel <= 51 ? 0x494 : channel <= 55 ? 0x493 : channel <= 111 ? 0x453 :
            channel <= 119 ? 0x452 : channel <= 172 ? 0x412 : 0x411;
        RtwChannel20 value;
        value.fields[0] = {0x1a14, 0x300, five ? 3U : 0U};
        value.fields[1] = {0x1a9c, 0x100000, five ? 0U : 1U};
        value.fields[2] = {0x0454, 0x80, five ? 1U : 0U};
        value.fields[3] = {0x1a80, 0x40000, five ? 1U : 0U};
        value.fields[4] = {0x1c80, 0x3f000000, five ? 0x22U : 0xfU};
        value.fields[5] = {0x18ac, 0x1f0, agc};
        value.fields[6] = {0x41ac, 0x1f0, agc};
        value.fields[7] = {0x0808, 0x70, five || channel == 13 ? 3U : 1U};
        value.fields[8] = {0x0c30, 0xfff, sco};
        value.rfBits = channel | ((3U-bandwidth) << 12);
        // rtw88 main.h bands: 100..144 and 149..177. The historical
        // RF18_RFSI_GT_CH140 name does not define the upper-band boundary.
        if (five) value.rfBits |= 0x10100U | (channel >= 149 ? 0x40000U :
                                                            channel >= 100 ? 0x20000U : 0U);
        out = value;
        return true;
    }

    static uint32_t shifted(const Field &field) {
        unsigned shift = 0;
        while (!(field.mask & (1U << shift))) ++shift;
        return (field.value << shift) & field.mask;
    }
    static bool matches(const Field &field, uint32_t readback) {
        return readback != UINT32_MAX && (readback & field.mask) == shifted(field);
    }
    uint32_t rfValue(uint32_t previous) const { return (previous & ~RFMask) | rfBits; }
    bool matchesRF(uint32_t readback) const {
        return readback != UINT32_MAX && readback != 0xfffff &&
               (readback & RFMask) == rfBits;
    }
};

struct RtwChannel20Readback {
    uint32_t channel = 0, mismatch = 0;
    uint32_t rf[2] = {}, bb[RtwChannel20::FieldCount] = {};
};

#endif
