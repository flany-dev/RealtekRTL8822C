#ifndef RTW_DMA_MAPPING_HPP
#define RTW_DMA_MAPPING_HPP

#include <stdint.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif
#include "RtwRxRing.hpp"

// Re-read a prepared mapping with offset zero before each device restart.
// No second prepare, no physical-address fallback and no stale IOVA reuse.
template <class Descriptor, class Command, class Address>
bool rtwDmaSegment(Descriptor *descriptor, Command *command, Address *address) {
    if (!address) return false;
    *address = 0;
    if (!descriptor || !command || command->getMemoryDescriptor() != descriptor) return false;
    const uint64_t length = descriptor->getLength();
    if (!length || length > UINT32_MAX) return false;
    typename Command::Segment32 segment = {};
    uint32_t count = 1;
    uint64_t offset = 0;
    if (command->gen32IOVMSegments(&offset, &segment, &count) != 0 || count != 1 ||
        offset != length || segment.fLength < length || !segment.fIOVMAddr ||
        uint64_t(segment.fIOVMAddr) > UINT32_MAX - (length - 1)) return false;
    *address = segment.fIOVMAddr;
    return true;
}

// Public IODMACommand preparation contract. Templated only to exercise the
// same lifecycle with host fault injection; no private object fields are used.
template <class Descriptor, class Command, class Address>
bool rtwPrepareDmaMapping(Descriptor *descriptor, Command *command, Address *address) {
    if (!address) return false;
    *address = 0;
    if (!descriptor || !command || command->getMemoryDescriptor()) return false;
    const uint64_t length = descriptor->getLength();
    if (!length || length > UINT32_MAX || descriptor->prepare() != 0) return false;

    // clearMemoryDescriptor(true) also unwinds a partially active failed prepare.
    auto rollback = [descriptor, command]() {
        command->clearMemoryDescriptor(true);
        descriptor->complete();
        return false;
    };
    if (command->setMemoryDescriptor(descriptor, false) != 0) return rollback();
    if (command->prepare() != 0) return rollback();
    if (!rtwDmaSegment(descriptor, command, address)) return rollback();
    return true;
}

// Owns one freshly allocated pair. A bound command marks the memory preparation
// retained by the helper above; an unbound command has already been rolled back.
template <class Descriptor, class Command>
void rtwReleaseDmaMapping(Descriptor *&descriptor, Command *&command) {
    const bool prepared = descriptor && command &&
        command->getMemoryDescriptor() == descriptor;
    if (command) {
        command->clearMemoryDescriptor(true);
        command->release();
        command = nullptr;
    }
    if (descriptor) {
        if (prepared) descriptor->complete();
        descriptor->release();
        descriptor = nullptr;
    }
}

// The PCI RX descriptors each carry a buffer address. Only a single slot
// must be contiguous. Group eight slots to bound allocation and sync cost.
// Each block is independently mapped and stays owned until PCI teardown.
template <class Descriptor, class Command>
class RtwRxDmaPool {
public:
    static constexpr uint16_t SlotsPerBlock = 8;
    static constexpr uint16_t Blocks = RtwRxRing::Slots / SlotsPerBlock;
    static constexpr uint32_t BlockBytes = SlotsPerBlock * RtwRxRing::BufferBytes;
    static_assert(Blocks * SlotsPerBlock == RtwRxRing::Slots, "complete RX blocks");
    RtwRxDmaPool() = default;
    RtwRxDmaPool(const RtwRxDmaPool &) = delete;
    RtwRxDmaPool &operator=(const RtwRxDmaPool &) = delete;

    template <class Allocate> bool reserve(Allocate allocate) {
        if (_reserved) return false;
        for (auto &block : _blocks) {
            if (!allocate(BlockBytes, block.memory, block.dma, block.address)) {
                release();
                return false;
            }
        }
        _reserved = true;
        return true;
    }
    void release() {
        _ready = _reserved = false;
        for (auto &block : _blocks) {
            rtwReleaseDmaMapping(block.memory, block.dma);
            block.address = 0;
            block.bytes = nullptr;
        }
    }
    // Called only with bus mastering disabled. No descriptor is published if
    // any block is missing, short or no longer representable by the device.
    bool restart(uint8_t *ring, size_t capacity) {
        _ready = false;
        if (!_reserved || !ring || capacity < RtwRxRing::Slots * 8U) return false;
        for (auto &block : _blocks) {
            if (!rtwDmaSegment(block.memory, block.dma, &block.address) ||
                block.memory->getLength() != BlockBytes) return false;
            block.bytes = static_cast<uint8_t *>(block.memory->getBytesNoCopy());
            if (!block.bytes) return false;
        }
        // Do not carry received headers or firmware reports across epochs.
        for (auto &block : _blocks) memset(block.bytes, 0, BlockBytes);
        for (uint16_t i = 0; i < RtwRxRing::Slots; ++i)
            RtwRxRing::rearm(ring + i * 8U, address(i));
        _ready = true;
        return true;
    }
    void stop() { _ready = false; }
    bool ready() const { return _ready; }
    uint32_t address(uint16_t slot) const {
        return _blocks[slot / SlotsPerBlock].address + offset(slot);
    }
    uint8_t *bytes(uint16_t slot) const {
        return _blocks[slot / SlotsPerBlock].bytes + offset(slot);
    }
    // Sync the producer window before consuming its first slot. Wrapped
    // windows can touch their first block twice. Synchronize each at most once.
    template <class Sync> bool syncWindow(uint16_t first, uint16_t count, Sync sync) const {
        if (!_ready || first >= RtwRxRing::Slots || count >= RtwRxRing::Slots) return false;
        if (!count) return true;
        const unsigned n = (first % SlotsPerBlock + count + SlotsPerBlock - 1) / SlotsPerBlock;
        for (unsigned i = 0; i < n && i < Blocks; ++i)
            if (!sync(_blocks[(first / SlotsPerBlock + i) % Blocks].dma)) return false;
        return true;
    }
private:
    static uint32_t offset(uint16_t slot) { return (slot % SlotsPerBlock) * RtwRxRing::BufferBytes; }
    struct Block {
        Descriptor *memory = nullptr;
        Command *dma = nullptr;
        uint32_t address = 0;
        uint8_t *bytes = nullptr;
    };
    Block _blocks[Blocks] = {};
    bool _reserved = false, _ready = false;
};

#endif
