#ifndef RTW_RX_SIGNAL_HPP
#define RTW_RX_SIGNAL_HPP

#include <stddef.h>
#include <stdint.h>

// RTL8822C behavioral reference: rtw8822c.c query_phy_status_page0/page1.
// This is a measurement from one packet, not a link RSSI or noise estimate.
struct RtwRxCCKCalibration {
    bool valid = false;
    uint8_t lower = 0;
    uint8_t upper = 0;
};

inline RtwRxCCKCalibration rtwRxCCKCalibration(uint32_t r1a98, uint32_t r1aa8,
                                             uint32_t r1a70) {
    RtwRxCCKCalibration value;
    if (r1a98 == UINT32_MAX || r1aa8 == UINT32_MAX || r1a70 == UINT32_MAX)
        return value;
    value.lower = uint8_t((((r1a98 >> 6) & 3) << 4) | ((r1a70 >> 24) & 15));
    value.upper = uint8_t((((r1a98 >> 14) & 3) << 4) | ((r1aa8 >> 16) & 15));
    value.valid = value.lower <= value.upper;
    return value;
}

struct RtwRxSignal {
    enum class Status : uint8_t {
        Measured, NoPHY, ShortPHY, UnknownPage, Calibration, Power, Channel
    };
    static constexpr size_t StatusCount = 7;
    Status status = Status::NoPHY;
    int16_t dbm = 0;
    uint8_t channel = 0;
    uint8_t page = 0xff;
    RtwRxCCKCalibration calibration;
    uint8_t bytes = 0;
    uint8_t phy[32] = {}; // Owned bounded diagnostic prefix, never a DMA pointer.

    bool measured() const { return status == Status::Measured; }
};

inline bool rtwRxPHYChannel(uint8_t channel) {
    return (channel >= 1 && channel <= 14) ||
           (channel >= 36 && channel <= 64 && channel % 4 == 0) ||
           (channel >= 100 && channel <= 144 && channel % 4 == 0) ||
           (channel >= 149 && channel <= 165 && (channel - 149) % 4 == 0);
}

inline RtwRxSignal rtwDecodeRxSignal(const uint8_t *phy, size_t bytes, bool present,
                                     const RtwRxCCKCalibration &calibration = {}) {
    RtwRxSignal signal;
    if (!present) return signal;
    signal.status = RtwRxSignal::Status::ShortPHY;
    if (!phy || bytes == 0) return signal;
    signal.bytes = uint8_t(bytes < sizeof(signal.phy) ? bytes : sizeof(signal.phy));
    for (size_t i = 0; i < signal.bytes; ++i) signal.phy[i] = phy[i];
    signal.page = phy[0] & 15;
    if (signal.page != 0 && signal.page != 1) {
        signal.status = RtwRxSignal::Status::UnknownPage;
        return signal;
    }
    if (bytes < (signal.page == 0 ? 20U : 8U)) return signal;
    const uint8_t ch = phy[6];
    if (!rtwRxPHYChannel(ch) || (signal.page == 0 && ch > 14)) {
        signal.status = RtwRxSignal::Status::Channel;
        return signal;
    }
    signal.channel = ch;
    int power = 0;
    if (signal.page == 1) {
        // Invalid raw paths must not wrap through int8_t into a plausible dBm.
        const int a = int(phy[1]) - 110, b = int(phy[2]) - 110;
        const bool validA = a <= 0, validB = b <= 0;
        if (!validA && !validB) {
            signal.status = RtwRxSignal::Status::Power;
            return signal;
        }
        power = validA && (!validB || a > b) ? a : b;
    } else {
        signal.calibration = calibration;
        if (!calibration.valid || calibration.lower > calibration.upper ||
            calibration.upper > 63) {
            signal.status = RtwRxSignal::Status::Calibration;
            return signal;
        }
        if (phy[1] > 127) {
            signal.status = RtwRxSignal::Status::Power;
            return signal;
        }
        power = int(phy[1]);
        const int gain = phy[2] & 63;
        if (gain < calibration.lower) power += (int(calibration.lower) - gain) * 2;
        else if (gain > calibration.upper) power -= (gain - int(calibration.upper)) * 2;
        power -= 110;
        if (power > 0) {
            signal.status = RtwRxSignal::Status::Power;
            return signal;
        }
        if (power < -120) power = -120; // Same measurement floor as rtw88.
    }
    signal.dbm = static_cast<int16_t>(power);
    signal.status = RtwRxSignal::Status::Measured;
    return signal;
}

#endif
