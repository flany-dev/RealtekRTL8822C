#ifndef RTW_RX_SCAN_SNAPSHOT_HPP
#define RTW_RX_SCAN_SNAPSHOT_HPP

#include "RtwRxScanResult24G720.hpp"

class RtwRxScanSnapshot {
public:
    struct Value {
        RtwRxScanResult24G720 result = {};
        uint64_t capturedAt = 0;
    };

    RtwRxScanSnapshot() = default;
    RtwRxScanSnapshot(const RtwRxScanSnapshot &) = delete;
    RtwRxScanSnapshot &operator=(const RtwRxScanSnapshot &) = delete;

    // Caller owns the RX slot until this returns. False leaves both outputs untouched.
    bool tryCapture(const uint8_t *slot, size_t slotBytes, uint64_t capturedAt,
                    RtwRxScanStatus &status, RtwRxScanInspection &inspection) {
        uint32_t expected = Empty;
        if (!__atomic_compare_exchange_n(&_state, &expected, Writing, false,
                                          __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return false;
        status = prepareRtwNetworkingRx24G720(slot, slotBytes, _value.result, inspection);
        if (status == RtwRxScanStatus::Accepted) {
            _value.capturedAt = capturedAt;
            __atomic_store_n(&_state, Ready, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&_state, Empty, __ATOMIC_RELEASE);
        }
        return true;
    }

    // Ready is terminal. The value stays immutable until its owner is destroyed.
    const Value *get() const {
        return __atomic_load_n(&_state, __ATOMIC_ACQUIRE) == Ready ? &_value : nullptr;
    }

private:
    enum : uint32_t { Empty, Writing, Ready };
    static_assert(__atomic_always_lock_free(sizeof(uint32_t), nullptr),
                  "Snapshot publication must not call an atomic runtime");
    alignas(uint32_t) uint32_t _state = Empty;
    Value _value;
};

#endif
