#ifndef RTW_RX_SCAN_CACHE_HPP
#define RTW_RX_SCAN_CACHE_HPP

#include "RtwRxScanResult24G720.hpp"
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

// All methods require the caller's cache mutex. No native calls while held.
class RtwRxScanCache {
public:
    static constexpr size_t Capacity = 64;
    static constexpr uint64_t MaxAgeMS = 30000;
    static constexpr uint64_t VisibleMS = 90000;
    struct Entry {
        RtwRxScanResult24G720 result = {};
        RtwRxSignal signal;
        uint64_t capturedMS = 0;
        uint64_t observation = 0;
    };
    struct Batch {
        Entry entries[Capacity];
        size_t count = 0;
    };
    struct Stats {
        uint64_t status[13] = {};
        uint64_t signal[RtwRxSignal::StatusCount] = {};
        uint64_t inserted = 0, updated = 0, evicted = 0;
    };

    void recordStatus(RtwRxScanStatus status) {
        size_t index = static_cast<size_t>(status);
        if (index < 13) ++_stats.status[index];
    }

    void insert(const RtwRxScanResult24G720 &result, uint64_t nowMS,
                const RtwRxSignal &signal = {}) {
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        const size_t signalStatus = static_cast<size_t>(signal.status);
        if (signalStatus < RtwRxSignal::StatusCount) ++_stats.signal[signalStatus];
#endif
        size_t target = _count;
        for (size_t i = 0; i < _count; ++i) {
            if (memcmp(_entries[i].result.metadata.bssid, result.metadata.bssid, 6) == 0) {
                target = i;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
                ++_stats.updated;
#endif
                break;
            }
        }
        if (target == _count) {
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
            ++_stats.inserted;
#endif
            if (_count < Capacity) ++_count;
            else {
                target = 0;
                for (size_t i = 1; i < _count; ++i)
                    if (_entries[i].capturedMS < _entries[target].capturedMS) target = i;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
                ++_stats.evicted;
#endif
            }
        }
        _entries[target].result = result;
        _entries[target].signal = signal;
        _entries[target].capturedMS = nowMS;
        _entries[target].observation = ++_lastObservation;
    }

    // Owns every byte in the result; later RX cannot change an in-flight batch.
    void copyFresh(Batch &batch, uint64_t startMS, uint64_t endMS,
                   uint64_t afterObservation = 0) const {
        batch.count = 0;
        for (size_t i = 0; i < _count; ++i) {
            const auto &entry = _entries[i];
            if (entry.observation <= afterObservation ||
                entry.capturedMS < startMS || entry.capturedMS > endMS ||
                endMS - entry.capturedMS > MaxAgeMS) continue;
            batch.entries[batch.count++] = entry;
        }
    }

    size_t count() const { return _count; }
    // Visibility survives missed beacons. Never refresh the observed time on
    // publication, and keep the strict age check for association and RSSI.
    void copyVisible(Batch &batch, uint64_t nowMS) const {
        batch.count = 0;
        for (size_t i = 0; i < _count; ++i) {
            const auto &entry = _entries[i];
            if (entry.capturedMS <= nowMS && nowMS - entry.capturedMS <= VisibleMS)
                batch.entries[batch.count++] = entry;
        }
    }
    void invalidate() { _count = 0; }
    const Stats &stats() const { return _stats; }
    uint64_t lastObservation() const { return _lastObservation; }

    // Caller holds the cache mutex. Copy one exact BSSID, never a borrowed entry.
    bool copyCandidate(const uint8_t *bssid, uint64_t nowMS,
                       RtwRxScanResult24G720 &result, bool *needsBeacon = nullptr) const {
        // Only callers that explicitly handle revalidation may obtain an
        // older entry. Such an entry is a tuning hint, never TX permission.
        const auto *entry = findFresh(bssid, nowMS, needsBeacon ? VisibleMS : MaxAgeMS);
        if (!entry) return false;
        if (needsBeacon) *needsBeacon = nowMS - entry->capturedMS > MaxAgeMS;
        result = entry->result;
        return true;
    }

    bool copyMeasuredRssi(const uint8_t *bssid, uint64_t nowMS, int32_t &dbm) const {
        const auto *entry = findFresh(bssid, nowMS);
        if (!entry || !entry->signal.measured()) return false;
        dbm = entry->signal.dbm;
        return true;
    }

private:
    const Entry *findFresh(const uint8_t *bssid, uint64_t nowMS, uint64_t age = MaxAgeMS) const {
        if (!bssid) return nullptr;
        for (size_t i = 0; i < _count; ++i) {
            const auto &entry = _entries[i];
            if (entry.capturedMS > nowMS || nowMS - entry.capturedMS > age ||
                memcmp(entry.result.metadata.bssid, bssid, 6)) continue;
            return &entry;
        }
        return nullptr;
    }

    Entry _entries[Capacity];
    size_t _count = 0;
    Stats _stats;
    uint64_t _lastObservation = 0;
};

// Allocated once; the kernel stack never holds a cache, batch or full frame.
struct RtwRxScanStorage {
    RtwRxScanCache cache;
    RtwRxScanCache::Batch batch; // Native queue owns this after mutex release.
    RtwRxScanResult24G720 candidate = {}; // RX owner only.
    RtwRxScanInspection inspection;       // RX owner only.
};

#endif
