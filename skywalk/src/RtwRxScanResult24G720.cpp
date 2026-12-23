#include "RtwRxScanResult24G720.hpp"
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

namespace {

uint16_t le16(const uint8_t *p) {
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}

uint32_t le32(const uint8_t *p) {
    return uint32_t(le16(p)) | (uint32_t(le16(p + 2)) << 16);
}

bool channelAllowed(uint8_t channel) {
    return (channel >= 1 && channel <= 13) ||
           (channel >= 36 && channel <= 64 && channel % 4 == 0) ||
           (channel >= 100 && channel <= 144 && channel % 4 == 0) ||
           (channel >= 149 && channel <= 165 && (channel - 149) % 4 == 0);
}

bool suiteOUI(const uint8_t *p, bool wpa) {
    return p[0] == 0 && p[1] == (wpa ? 0x50 : 0x0f) &&
           p[2] == (wpa ? 0xf2 : 0xac);
}

bool securityIE(const uint8_t *data, size_t length, bool wpa) {
    if (length < 8 || le16(data) != 1 || !suiteOUI(data + 2, wpa)) return false;
    size_t cursor = 6;
    // Pairwise and AKM counts must fit in this IE, independently of native parsing.
    for (unsigned list = 0; list < 2; ++list) {
        if (length - cursor < 2) return false;
        size_t count = le16(data + cursor);
        cursor += 2;
        if (count == 0 || count > (length - cursor) / 4) return false;
        for (size_t i = 0; i < count; ++i, cursor += 4) {
            if (!suiteOUI(data + cursor, wpa)) return false;
        }
    }
    if (cursor == length) return true;
    if (length - cursor < 2) return false;
    cursor += 2; // Optional capabilities.
    if (cursor == length) return true;
    if (wpa || length - cursor < 2) return false;
    size_t pmkids = le16(data + cursor);
    cursor += 2;
    if (pmkids > (length - cursor) / 16) return false;
    cursor += pmkids * 16;
    if (cursor == length) return true;
    return length - cursor == 4 && suiteOUI(data + cursor, false);
}

bool wpsIE(const uint8_t *data, size_t length) {
    size_t cursor = 4; // OUI and type.
    if (length < 8) return false;
    while (cursor < length) {
        if (length - cursor < 4) return false;
        size_t bytes = (size_t(data[cursor + 2]) << 8) | data[cursor + 3];
        cursor += 4;
        if (bytes > length - cursor) return false;
        cursor += bytes;
    }
    return true;
}

RtwRxScanStatus vendorIE(const uint8_t *data, size_t length, bool &hasWPA) {
    if (length < 4) return RtwRxScanStatus::InvalidIE;
    uint32_t oui = (uint32_t(data[0]) << 16) | (uint32_t(data[1]) << 8) | data[2];
    if (oui == 0x0017f2 || oui == 0x000393 || oui == 0x00a040 ||
        (oui == 0x506f9a && data[3] == 0x1c)) return RtwRxScanStatus::UnauditedIE;
    if (oui == 0x0050f2) {
        if (data[3] == 1) {
            if (hasWPA) return RtwRxScanStatus::DuplicateIE;
            if (!securityIE(data + 4, length - 4, true)) return RtwRxScanStatus::Security;
            hasWPA = true;
        } else if (data[3] == 2) {
            if (length < 7 || data[5] != 1 ||
                !((data[4] == 0 && length == 7) || (data[4] == 1 && length == 24)))
                return RtwRxScanStatus::InvalidIE;
        } else if (data[3] == 4 && !wpsIE(data, length)) {
            return RtwRxScanStatus::InvalidIE;
        }
    }
    // Non-Apple generic vendor branches only compare OUIs or bounded fixed bytes.
    if (oui == 0x004096 && length < 5) return RtwRxScanStatus::InvalidIE;
    return RtwRxScanStatus::Accepted;
}

RtwRxScanStatus validateIEs(const uint8_t *ies, size_t length, uint16_t cap,
                           uint8_t &channel, const uint8_t *&ssid, uint8_t &ssidLength,
                           bool networkingOnly, RtwRxScanInspection &inspection) {
    uint8_t seen[32] = {};
    bool hasSSID = false, hasRates = false, hasRSN = false, hasWPA = false;
    uint8_t ds = 0, ht = 0;
    for (size_t cursor = 0; cursor < length;) {
        inspection.ieOffset = static_cast<uint16_t>(cursor);
        inspection.tag = ies[cursor];
        inspection.vendor = 0;
        if (length - cursor < 2) return RtwRxScanStatus::TruncatedIE;
        uint8_t tag = ies[cursor];
        size_t bytes = ies[cursor + 1];
        cursor += 2;
        if (bytes > length - cursor) return RtwRxScanStatus::TruncatedIE;
        const uint8_t *data = ies + cursor;
        if (tag != 221 && tag != 255) {
            uint8_t mask = uint8_t(1U << (tag % 8));
            if (seen[tag / 8] & mask) return RtwRxScanStatus::DuplicateIE;
            seen[tag / 8] |= mask;
        }
        bool valid = true;
        switch (tag) {
            case 0:
                if (bytes == 0 || bytes > 32) return RtwRxScanStatus::Identity;
#ifndef KERNEL
                if (networkingOnly && (bytes != sizeof(kRtwNetworkingSSID) - 1 ||
                    memcmp(data, kRtwNetworkingSSID, bytes) != 0))
                    return RtwRxScanStatus::Identity;
#else
                (void)networkingOnly;
#endif
                {
                    uint8_t nonzero = 0;
                    for (size_t i = 0; i < bytes; ++i) nonzero |= data[i];
                    if (!nonzero) return RtwRxScanStatus::Identity; // Hidden SSID not resolved here.
                }
                ssid = data;
                ssidLength = static_cast<uint8_t>(bytes);
                hasSSID = true;
                break;
            case 1:
            case 50:
                valid = bytes > 0 && bytes <= (tag == 1 ? 8U : 15U);
                for (size_t i = 0; i < bytes; ++i) valid &= (data[i] & 0x7f) != 0;
                if (tag == 1) hasRates = true;
                break;
            case 3:
                valid = bytes == 1;
                if (valid) ds = data[0];
                if (valid && !channelAllowed(ds)) return RtwRxScanStatus::Channel;
                break;
            case 5: valid = bytes >= 4; break;
            case 7: valid = bytes >= 3; break;
            case 11: valid = bytes == 5; break;
            case 32:
            case 42:
            case 46:
            case 47:
            case 62: valid = bytes == 1; break;
            case 35: valid = bytes == 2; break; // TPC Report: power and link margin.
            case 37:
            case 54: valid = bytes == 3; break;
            case 40: valid = bytes == 6; break;
            case 45: valid = bytes == 26; break;
            case 48:
                if (!securityIE(data, bytes, false)) return RtwRxScanStatus::Security;
                hasRSN = true;
                break;
            case 59: valid = bytes >= 2; break;
            case 60: valid = bytes == 4; break;
            case 61:
                valid = bytes == 22;
                if (valid) ht = data[0];
                if (valid && !channelAllowed(ht)) return RtwRxScanStatus::Channel;
                break;
            case 70: valid = bytes == 5; break;
            case 74: valid = bytes == 14; break;
            case 107:
                valid = bytes == 1 || bytes == 3 || bytes == 7 || bytes == 9;
                // 24G720 setBeaconDataEx reads IE-header+3 even for the
                // one-byte Interworking form. Keep that read inside the
                // received IE stream; the next TLV is validated below.
                if (bytes == 1 && length - cursor - bytes < 2)
                    return RtwRxScanStatus::UnauditedIE;
                break;
            case 108:
                // Native 24G720 skips this payload. Admit complete ordinary
                // Advertisement Protocol tuples (query-response info, ID).
                // ID 221 introduces a variable vendor tuple, outside this audit.
                valid = bytes >= 2 && bytes % 2 == 0;
                for (size_t i = 1; i < bytes; i += 2)
                    if (data[i] == 221) return RtwRxScanStatus::UnauditedIE;
                break;
            case 111: valid = bytes >= 2; break;
            case 127: valid = bytes >= 1; break;
            case 191: valid = bytes == 12; break;
            case 192: valid = bytes == 5; break;
            case 195: valid = bytes >= 2 && bytes <= 5; break;
            case 221: {
                for (size_t i = 0; i < bytes && i < 4; ++i)
                    inspection.vendor = (inspection.vendor << 8) | data[i];
                RtwRxScanStatus status = vendorIE(data, bytes, hasWPA);
                if (status != RtwRxScanStatus::Accepted) return status;
                break;
            }
            case 255:
                if (bytes == 0) return RtwRxScanStatus::InvalidIE;
                inspection.vendor = data[0];
                if (data[0] == 35) {
                    valid = bytes >= 22; // HE capabilities: native sets one flag only.
                } else if (data[0] == 36) {
                    if (bytes < 7) return RtwRxScanStatus::InvalidIE;
                    if (data[3] & 2) return RtwRxScanStatus::UnauditedIE; // 6 GHz operation.
                    size_t expected = 7 + ((data[2] & 0x40) ? 3 : 0) +
                                      ((data[2] & 0x80) ? 1 : 0);
                    valid = bytes == expected;
                } else if (data[0] == 38) {
                    // MU EDCA: extension ID, QoS info and four 3-byte AC records.
                    // Audited 24G720 native branch skips this TLV without a payload read.
                    valid = bytes == 14;
                } else {
                    return RtwRxScanStatus::UnauditedIE;
                }
                break;
            default: return RtwRxScanStatus::UnauditedIE;
        }
        if (!valid) return RtwRxScanStatus::InvalidIE;
        cursor += bytes;
    }
    inspection.tag = 0xffff;
    inspection.vendor = 0;
    if (!hasSSID) return RtwRxScanStatus::Identity;
    if (!hasRates) return RtwRxScanStatus::InvalidIE;
    if ((!ds && !ht) || (ds && ht && ds != ht)) return RtwRxScanStatus::Channel;
    if (((cap & 0x10) != 0) != (hasRSN || hasWPA)) return RtwRxScanStatus::Security;
    channel = ds ? ds : ht;
    return RtwRxScanStatus::Accepted;
}

} // namespace

uint32_t rtwScanFrameCRC32(const uint8_t *bytes, size_t length) {
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

static RtwRxScanStatus prepareRx(const uint8_t *slot, size_t slotBytes,
                                RtwRxScanResult24G720 &result,
                                RtwRxScanInspection &inspection, bool networkingOnly,
                                const RtwRxCCKCalibration &calibration) {
    memset(&inspection, 0, sizeof(inspection));
    inspection.signal = {};
    inspection.tag = 0xffff;
    if (!slot || slotBytes < 24 || slotBytes > 12288) return RtwRxScanStatus::FrameBounds;
    uint32_t rw0 = le32(slot), rw2 = le32(slot + 8);
    size_t frameBytes = rw0 & 0x3fff;
    size_t frameOffset = 24 + ((rw0 >> 16) & 15) * 8 + ((rw0 >> 24) & 3);
    if (frameOffset > slotBytes || frameBytes > slotBytes - frameOffset || frameBytes < 24)
        return RtwRxScanStatus::FrameBounds;
    inspection.managementFrame = slot[frameOffset] == 0x80 || slot[frameOffset] == 0x50;
#ifndef KERNEL
    inspection.targetBSSID = memcmp(slot + frameOffset + 16, kRtwNetworkingBSSID, 6) == 0;
    if (networkingOnly && !inspection.targetBSSID)
        return RtwRxScanStatus::NotTarget;
#endif
    inspection.frameOffset = static_cast<uint16_t>(frameOffset);
    inspection.frameBytes = static_cast<uint16_t>(frameBytes);
    if ((rw0 & 0xc000) || (rw2 & (1U << 28))) return RtwRxScanStatus::Descriptor;
    if (frameBytes < 40 || frameBytes > 36 + kRtwRxScanMaxIEBytes + 4)
        return RtwRxScanStatus::FrameBounds;

    // Validate the owned copy, including FCS, before exposing any part to WCL.
    uint8_t *frame = inspection.frame;
    memcpy(frame, slot + frameOffset, frameBytes);
    inspection.frameCopied = true;
    if ((frame[0] != 0x80 && frame[0] != 0x50) || (frame[1] & 0xc7) ||
        (frame[22] & 15) || (frame[16] & 1) ||
        memcmp(frame + 10, frame + 16, 6) != 0) return RtwRxScanStatus::FrameHeader;
    uint8_t nonzeroBSSID = 0;
    for (size_t i = 16; i < 22; ++i) nonzeroBSSID |= frame[i];
    if (!nonzeroBSSID) return RtwRxScanStatus::FrameHeader;
    inspection.fcs = le32(frame + frameBytes - 4);
    inspection.computedFCS = rtwScanFrameCRC32(frame, frameBytes - 4);
    if (inspection.computedFCS != inspection.fcs)
        return RtwRxScanStatus::FCS;
    const size_t phyOffset = 24 + ((rw0 >> 24) & 3);
    inspection.signal = rtwDecodeRxSignal(slot + phyOffset, frameOffset - phyOffset,
                                          (rw0 & (1U << 26)) != 0, calibration);
    uint16_t interval = le16(frame + 32), cap = le16(frame + 34);
    if (!interval || (cap & 3) != 1) return RtwRxScanStatus::FrameHeader;
    size_t ieBytes = frameBytes - 40;
    uint8_t channel = 0;
    const uint8_t *ssid = nullptr;
    uint8_t ssidLength = 0;
    RtwRxScanStatus status = validateIEs(frame + 36, ieBytes, cap, channel, ssid, ssidLength,
                                       networkingOnly, inspection);
    if (status != RtwRxScanStatus::Accepted) return status;

    memset(&result, 0, sizeof(result));
    result.metadata.ie_len = static_cast<uint32_t>(ieBytes);
    result.metadata.chan_sw_spec = uint16_t((channel <= 13 ? 0x1000 : 0xd000) | channel);
    memcpy(result.metadata.ssid, ssid, ssidLength);
    result.metadata.ssid_len = ssidLength;
    result.metadata.channel = channel;
    memcpy(result.metadata.bssid, frame + 16, 6);
    result.metadata.beacon_int = interval;
    result.metadata.cap_info = cap;
    result.metadata.flags = 0x0006; // SSID, with unknown signal/noise by default.
    if (inspection.signal.measured()) {
        result.metadata.rssi = inspection.signal.dbm;
        result.metadata.flags |= 0x4000; // 24G720 setBeaconDataFromMsg RSSI write/age.
        if (inspection.signal.channel == channel) result.metadata.flags |= 0x0040;
    }
    memcpy(result.ies, frame + 36, ieBytes);
    return RtwRxScanStatus::Accepted;
}

#ifndef KERNEL
RtwRxScanStatus prepareRtwNetworkingRx24G720(const uint8_t *slot, size_t slotBytes,
                                            RtwRxScanResult24G720 &result,
                                            RtwRxScanInspection &inspection,
                                            const RtwRxCCKCalibration &calibration) {
    return prepareRx(slot, slotBytes, result, inspection, true, calibration);
}

#endif
RtwRxScanStatus prepareRtwRxScanResult24G720(const uint8_t *slot, size_t slotBytes,
                                           RtwRxScanResult24G720 &result,
                                           RtwRxScanInspection &inspection,
                                           const RtwRxCCKCalibration &calibration) {
    return prepareRx(slot, slotBytes, result, inspection, false, calibration);
}
