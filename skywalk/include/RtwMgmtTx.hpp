#ifndef RTW_MGMT_TX_HPP
#define RTW_MGMT_TX_HPP

#include <stdint.h>
#include <stddef.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

// Project-owned RTL8822C management submission. Device consumption releases
// a DMA slot; it does not establish radio transmission or an 802.11 ACK.
class RtwMgmtTx {
public:
    static constexpr uint16_t Count = 128;
    static constexpr size_t DescriptorBytes = 16, TxBytes = 48, SlotBytes = 2048;
    static constexpr size_t MaxFrameBytes = SlotBytes - TxBytes;
    enum class Result : uint32_t { Submitted, InvalidBuffer, InvalidIndex,
                                  Full, PayloadSyncFailure, RingSyncFailure };
    struct Buffers {
        uint8_t *descriptors;
        size_t descriptorBytes;
        uint8_t *payload;
        size_t payloadBytes;
        uint64_t payloadDMA;
    };
    struct ReportRequest { uint8_t sequence; }; // Bits 7:2, unique to the report owner.
    struct FramePolicy {
        uint8_t rate = 4; // RTL descriptor legacy rate: 4 = 6 Mbps.
        bool softwareSequence = false;
    };
    struct Receipt {
        uint64_t serial = 0;
        uint16_t slot = 0;
        uint8_t sequence = 0;
        uint8_t descriptor[TxBytes] = {}; // Owned submission bytes, never a DMA pointer.
    };

    uint16_t writeIndex() const { return _write; }
    uint16_t readIndex() const { return _read; }
    uint16_t pending() const { return distance(_read, _write); }
    bool faulted() const { return _faulted; }
    uint64_t issuedCount() const { return _issued; }
    uint64_t reclaimedCount() const { return _reclaimed; }

    // RTL8822C fields are 12 bits, not log2(Count). Do not mask an invalid
    // hardware value down to a plausible slot. A consumer can reclaim only
    // slots published by this owner, even at ring wrap.
    bool observe(uint32_t indices) {
        const uint32_t host = indices & 0xfff;
        const uint32_t device = (indices >> 16) & 0xfff;
        if (_faulted || indices == UINT32_MAX || host >= Count || device >= Count ||
            host != _write || distance(_read, static_cast<uint16_t>(device)) > pending()) {
            _faulted = true;
            return false;
        }
        _reclaimed += distance(_read, static_cast<uint16_t>(device));
        _read = static_cast<uint16_t>(device);
        return true;
    }

    // IO offers readIndices, syncPayload, syncRing and publishWrite. Only the
    // last operation rings the doorbell, after both DMA synchronizations.
    template <typename IO>
    Result submit(const Buffers &b, const uint8_t *frame, size_t length,
                  bool band5, IO &io, const ReportRequest *report = nullptr,
                  Receipt *receipt = nullptr, const FramePolicy *policy = nullptr) {
        if (receipt) *receipt = {};
        if (!b.descriptors || !b.payload || !frame || length < 24 ||
            length > MaxFrameBytes || (frame[0] & 0x0f) ||
            (report && (!receipt || !report->sequence || (report->sequence & 3))) ||
            (policy && (policy->rate > 11 || (band5 && policy->rate < 4) ||
                        (policy->softwareSequence && (frame[22] & 15)))) ||
            b.descriptorBytes < Count * DescriptorBytes ||
            b.payloadBytes < Count * SlotBytes || !b.payloadDMA ||
            b.payloadDMA > UINT32_MAX - (Count * SlotBytes - 1))
            return record(Result::InvalidBuffer);
        if (!observe(io.readIndices())) return record(Result::InvalidIndex);
        if (pending() == Count - 1) return record(Result::Full);

        const uint16_t slot = _write;
        const size_t offset = size_t(slot) * SlotBytes;
        const uint32_t dma = static_cast<uint32_t>(b.payloadDMA + offset);
        uint8_t *payload = b.payload + offset;
        memset(payload, 0, TxBytes);
        // BMC follows the destination; broadcast success is not an ACK.
        put32(payload, uint32_t(length) | (48U << 16) | (1U << 26) | (1U << 31) |
                       ((frame[4] & 1) ? (1U << 24) : 0));
        put32(payload + 4, (18U << 8) | ((band5 ? 7U : 8U) << 16));
        put32(payload + 8, report ? (1U << 19) : 0);
        put32(payload + 12, (1U << 8) | (1U << 10));
        put32(payload + 16, policy ? policy->rate : 4);
        const uint8_t sequence = static_cast<uint8_t>((_sequence + 1) % 64);
        const uint8_t wireSequence = report ? report->sequence : uint8_t(sequence << 2);
        put32(payload + 24, wireSequence);
        // rtw88 W8 EN_HWSEQ / W9 SW_SEQ. Air sequence is independent of
        // firmware's W6 report token. Preserve it across management retries.
        put32(payload + 32, policy && policy->softwareSequence ? 0 : (1U << 15));
        if (policy && policy->softwareSequence)
            put32(payload + 36, uint32_t(u16(frame + 22) >> 4) << 12);
        uint16_t checksum = 0;
        for (size_t i = 0; i < TxBytes; i += 2) checksum ^= u16(payload + i);
        put16(payload + 28, checksum);
        memcpy(payload + TxBytes, frame, length);
        if (!io.syncPayload()) return record(Result::PayloadSyncFailure);

        uint8_t *descriptor = b.descriptors + size_t(slot) * DescriptorBytes;
        memset(descriptor, 0, DescriptorBytes);
        put16(descriptor, TxBytes);
        put16(descriptor + 2, static_cast<uint16_t>((length + TxBytes + 127) / 128));
        put32(descriptor + 4, dma);
        put16(descriptor + 8, static_cast<uint16_t>(length));
        put32(descriptor + 12, dma + TxBytes);
        if (!io.syncRing()) return record(Result::RingSyncFailure);

        _sequence = sequence;
        ++_issued;
        if (receipt) {
            receipt->serial = _issued;
            receipt->slot = slot;
            receipt->sequence = wireSequence;
            memcpy(receipt->descriptor, payload, TxBytes);
        }
        _write = static_cast<uint16_t>((slot + 1) % Count);
        io.publishWrite(_write); // Barrier and 16-bit host-index MMIO write.
        return record(Result::Submitted);
    }

#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    uint64_t attempts() const { return _attempts; }
    uint64_t submitted() const { return _results[0]; }
    uint64_t reclaimed() const { return _reclaimed; }
    uint64_t failures(Result result) const { return _results[static_cast<unsigned>(result)]; }
#endif

private:
    static uint16_t distance(uint16_t from, uint16_t to) {
        return static_cast<uint16_t>((to + Count - from) % Count);
    }
    static uint16_t u16(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
    static void put16(uint8_t *p, uint16_t value) {
        p[0] = static_cast<uint8_t>(value); p[1] = static_cast<uint8_t>(value >> 8);
    }
    static void put32(uint8_t *p, uint32_t value) {
        put16(p, static_cast<uint16_t>(value));
        put16(p + 2, static_cast<uint16_t>(value >> 16));
    }
    Result record(Result result) {
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        ++_attempts; ++_results[static_cast<unsigned>(result)];
#endif
        return result;
    }
    uint16_t _write = 0, _read = 0;
    uint8_t _sequence = 0;
    bool _faulted = false;
    uint64_t _issued = 0, _reclaimed = 0;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    uint64_t _attempts = 0, _results[6] = {};
#endif
};

#endif
