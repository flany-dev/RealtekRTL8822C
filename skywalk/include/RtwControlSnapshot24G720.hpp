#ifndef RTW_CONTROL_SNAPSHOT_24G720_HPP
#define RTW_CONTROL_SNAPSHOT_24G720_HPP

#include <stddef.h>
#include <stdint.h>

// 24G720 IOUC 0x1ab has four output bytes, without a version prefix.
// The native absent-manager branch writes zeros. See Experiment 379.
inline bool rtwWriteInactiveLowLatencyInfo24G720(void *output, size_t capacity) {
    if (!output || capacity < 4) return false;
    auto *bytes = static_cast<uint8_t *>(output);
    for (size_t i = 0; i < 4; ++i) bytes[i] = 0;
    return true;
}

#endif
