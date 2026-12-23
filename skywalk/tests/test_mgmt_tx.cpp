#include "RtwMgmtTx.hpp"
#include <assert.h>
#include <stdio.h>
#include <vector>
#include <string>

using Result = RtwMgmtTx::Result;
struct IO {
    uint32_t indices = 0;
    bool failPayload = false, failRing = false;
    unsigned doorbells = 0;
    std::string events;
    std::vector<uint8_t> descriptors = std::vector<uint8_t>(128 * 16, 0xa5);
    std::vector<uint8_t> payload = std::vector<uint8_t>(128 * 2048, 0xa5);
    RtwMgmtTx::Buffers buffers() {
        return {descriptors.data(), descriptors.size(), payload.data(), payload.size(), 0x100000};
    }
    uint32_t readIndices() { events += 'i'; return indices; }
    bool syncPayload() { events += 'p'; return !failPayload; }
    bool syncRing() { events += 'r'; return !failRing; }
    void publishWrite(uint16_t next) {
        assert(events == "ipr"); // No publication before both synchronizations.
        events += 'd'; ++doorbells;
        indices = (indices & 0xffff0000U) | next;
    }
    void consume(unsigned count) {
        uint16_t read = (indices >> 16) & 0xfff;
        read = static_cast<uint16_t>((read + count) % 128);
        indices = (indices & 0xffff) | (uint32_t(read) << 16);
    }
};
static uint16_t u16(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
static uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t(u16(p + 2)) << 16); }

int main() {
    uint8_t frame[2001];
    for (unsigned i = 0; i < sizeof(frame); ++i) frame[i] = static_cast<uint8_t>(i);
    frame[0] = 0x40;
    IO io;
    for (unsigned failure = 0; failure < 3; ++failure) {
        RtwMgmtTx queue;
        io.indices = 0; io.events.clear(); io.doorbells = 0;
        io.failPayload = failure == 1; io.failRing = failure == 2;
        const auto result = queue.submit(io.buffers(), frame, 64, false, io);
        const Result expected[] = {Result::Submitted, Result::PayloadSyncFailure, Result::RingSyncFailure};
        assert(result == expected[failure]);
        assert(queue.writeIndex() == (failure ? 0 : 1));
        assert(io.indices == (failure ? 0 : 1) && io.doorbells == (failure ? 0U : 1U));
        assert(io.events == (failure == 1 ? "ip" : failure == 2 ? "ipr" : "iprd"));
        assert(!memcmp(io.payload.data() + 48, frame, 64));
        if (failure) {
            io.failPayload = io.failRing = false; io.events.clear();
            assert(queue.submit(io.buffers(), frame, 64, false, io) == Result::Submitted);
            assert(queue.submitted() == 1 && io.doorbells == 1);
        }
        // Independent wire fields and checksum invariant; the first accepted
        // sequence is 1 even if a previous synchronization failed.
        const uint8_t *p = io.payload.data(), *d = io.descriptors.data();
        assert(u32(p) == 0x84300040 && u32(p + 4) == 0x00081200);
        assert(u32(p + 12) == 0x500 && u32(p + 16) == 4);
        assert(u32(p + 24) == 4 && u32(p + 32) == 0x8000);
        uint16_t checksum = 0;
        for (unsigned i = 0; i < 48; i += 2) checksum ^= u16(p + i);
        assert(checksum == 0);
        assert(u16(d) == 48 && u16(d + 2) == 1 && u32(d + 4) == 0x100000);
        assert(u16(d + 8) == 64 && u16(d + 10) == 0 && u32(d + 12) == 0x100030);
    }

    // A full ring must not change any descriptor or payload, or ring doorbell.
    RtwMgmtTx queue; io.indices = 0; io.doorbells = 0;
    for (unsigned i = 0; i < 127; ++i) {
        io.events.clear();
        assert(queue.submit(io.buffers(), frame, 64, true, io) == Result::Submitted);
    }
    auto savedDescriptors = io.descriptors, savedPayload = io.payload;
    io.events.clear();
    assert(queue.submit(io.buffers(), frame, 64, true, io) == Result::Full);
    assert(queue.pending() == 127 && io.doorbells == 127 && io.events == "i");
    assert(savedDescriptors == io.descriptors && savedPayload == io.payload);
    assert(u32(io.payload.data() + 4) == 0x00071200);

    // Reclaim and submit across many wraps; outstanding count stays exact.
    unsigned consumed = 0;
    for (unsigned i = 0; i < 2048; ++i) {
        io.consume(1); ++consumed; io.events.clear();
        assert(queue.submit(io.buffers(), frame, 64, true, io) == Result::Submitted);
        assert(queue.pending() == 127 && queue.reclaimed() == consumed);
    }
    io.consume(127); consumed += 127;
    assert(queue.observe(io.indices));
    assert(!queue.pending() && queue.reclaimed() == queue.submitted());
    assert(queue.reclaimed() == consumed);

    // All unconfigured 12-bit indices fail; never wrap them to seven bits.
    for (uint32_t invalid = 128; invalid < 4096; ++invalid) {
        RtwMgmtTx readFault, hostFault;
        assert(!readFault.observe(invalid << 16));
        assert(!hostFault.observe(invalid));
        assert(readFault.faulted() && hostFault.faulted());
    }
    RtwMgmtTx impossible;
    assert(!impossible.observe(1U << 16)); // Device cannot reclaim an unsent slot.
    assert(!impossible.observe(0)); // A fault is latched until explicit reset.
    RtwMgmtTx hostMismatch;
    assert(!hostMismatch.observe(1));
    RtwMgmtTx allOnes;
    assert(!allOnes.observe(UINT32_MAX));

    // Validate the real owned window for every ring occupancy and every next
    // device position; a forward jump beyond the producer is rejected.
    RtwMgmtTx model; io.indices = 0;
    for (unsigned count = 0; count < 128; ++count) {
        for (unsigned device = 0; device < 128; ++device) {
            RtwMgmtTx probe = model;
            assert(probe.observe(count | (device << 16)) == (device <= count));
        }
        if (count < 127) {
            io.events.clear();
            assert(model.submit(io.buffers(), frame, 64, false, io) == Result::Submitted);
        }
    }

    for (unsigned bad = 0; bad < 9; ++bad) {
        RtwMgmtTx fresh; auto b = io.buffers();
        const uint8_t *f = frame; size_t length = 64;
        if (bad == 0) b.descriptors = nullptr;
        if (bad == 1) b.payload = nullptr;
        if (bad == 2) b.descriptorBytes = 128 * 16 - 1;
        if (bad == 3) b.payloadBytes = 128 * 2048 - 1;
        if (bad == 4) b.payloadDMA = 0;
        if (bad == 5) b.payloadDMA = uint64_t(UINT32_MAX) - 128 * 2048 + 2;
        if (bad == 6) length = 23;
        if (bad == 7) length = 2001;
        if (bad == 8) f = nullptr;
        io.events.clear(); const auto bells = io.doorbells;
        assert(fresh.submit(b, f, length, false, io) == Result::InvalidBuffer);
        assert(io.events.empty() && io.doorbells == bells && !fresh.writeIndex());
    }
    RtwMgmtTx edge; io.indices = 0; io.events.clear();
    auto b = io.buffers(); b.payloadDMA = uint64_t(UINT32_MAX) - 128 * 2048 + 1;
    assert(edge.submit(b, frame, 2000, false, io) == Result::Submitted);
    assert(u16(io.descriptors.data() + 2) == 16);
    assert(!memcmp(io.payload.data() + 48, frame, 2000));
    puts("Management TX: DMA failure/retry, full ring, 2048 submissions across wrap, 16384 consumer windows, invalid indices, bounds and wire fields passed.");
}
