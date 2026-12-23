#ifndef RTW_RX_SCAN_RESULT_24G720_HPP
#define RTW_RX_SCAN_RESULT_24G720_HPP

#include "RtwScanResult24G720.hpp"
#include "RtwRxSignal.hpp"

#ifndef KERNEL
constexpr char kRtwNetworkingSSID[] = "Networking";
constexpr uint8_t kRtwNetworkingBSSID[] = {0x02, 0x00, 0x00, 0x00, 0x37, 0x01};
#endif
constexpr size_t kRtwRxScanMaxIEBytes = 0x800;

struct RtwRxScanResult24G720 {
    BeaconMetaData metadata;
    uint8_t ies[kRtwRxScanMaxIEBytes];
};

static_assert(offsetof(RtwRxScanResult24G720, ies) == 0x40, "RX IE input offset");
static_assert(sizeof(RtwRxScanResult24G720) == 0x840, "native RX input capacity");

enum class RtwRxScanStatus : uint32_t {
    Accepted = 0,
    NotTarget = 1,
    Descriptor = 2,
    FrameBounds = 3,
    FrameHeader = 4,
    FCS = 5,
    TruncatedIE = 6,
    DuplicateIE = 7,
    InvalidIE = 8,
    UnauditedIE = 9,
    Identity = 10,
    Channel = 11,
    Security = 12
};

struct RtwRxScanInspection {
    bool targetBSSID = false;
    bool managementFrame = false;
    bool frameCopied = false;
    uint16_t frameOffset = 0;
    uint16_t frameBytes = 0;
    uint16_t ieOffset = 0;
    uint16_t tag = 0xffff;
    uint32_t vendor = 0;
    uint32_t fcs = 0;
    uint32_t computedFCS = 0;
    RtwRxSignal signal;
    uint8_t frame[36 + kRtwRxScanMaxIEBytes + 4];
};

uint32_t rtwScanFrameCRC32(const uint8_t *bytes, size_t length);

// Only successful validation changes result. No input/DMA pointer is retained.
#ifndef KERNEL
RtwRxScanStatus prepareRtwNetworkingRx24G720(const uint8_t *slot, size_t slotBytes,
                                            RtwRxScanResult24G720 &result,
                                            RtwRxScanInspection &inspection,
                                            const RtwRxCCKCalibration &calibration = {});

#endif
// Same admitted frame/IE grammar, for any named unicast infrastructure BSS.
RtwRxScanStatus prepareRtwRxScanResult24G720(const uint8_t *slot, size_t slotBytes,
                                           RtwRxScanResult24G720 &result,
                                           RtwRxScanInspection &inspection,
                                           const RtwRxCCKCalibration &calibration = {});

#endif
