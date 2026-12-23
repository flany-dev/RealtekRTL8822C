#include "RtwDmaMapping.hpp"
#include <assert.h>
#include <stdio.h>
#include <array>
#include <vector>

enum class Fault { None, Memory, Bind, Prepare, PartialPrepare, Generate, Count,
                   ShortSegment, ShortOffset, ZeroAddress, AddressEnd };
struct Memory {
    Fault fault;
    uint64_t length = 4096;
    unsigned active = 0, preparations = 0, completions = 0, releases = 0;
    uint8_t *bytes = nullptr;
    void *getBytesNoCopy() { return bytes; }
    uint64_t getLength() const { return length; }
    int prepare() {
        ++preparations;
        if (fault == Fault::Memory) return 1;
        ++active;
        return 0;
    }
    int complete() { assert(active == 1); --active; ++completions; return 0; }
    void release() { assert(!active && !releases); ++releases; }
};
struct Command {
    struct Segment32 { uint32_t fIOVMAddr, fLength; };
    Fault fault;
    Memory *memory = nullptr;
    unsigned active = 0, preparations = 0, completions = 0, clears = 0, releases = 0;
    uint32_t base = 0x1000;
    const Memory *getMemoryDescriptor() const { return memory; }
    int setMemoryDescriptor(Memory *m, bool autoPrepare) {
        assert(!autoPrepare && !memory && m->active == 1);
        memory = m; // Include a partially bound failure in the test.
        return fault == Fault::Bind ? 1 : 0;
    }
    int prepare() {
        assert(memory && active == 0);
        ++preparations;
        if (fault == Fault::Prepare) return 1;
        ++active;
        return fault == Fault::PartialPrepare ? 1 : 0;
    }
    int complete() { assert(active == 1 && memory->active == 1); --active; ++completions; return 0; }
    int clearMemoryDescriptor(bool autoComplete) {
        ++clears;
        if (active) { assert(autoComplete); complete(); }
        memory = nullptr;
        return 0;
    }
    void release() { assert(!active && !memory && !releases); ++releases; }
    int gen32IOVMSegments(uint64_t *offset, Segment32 *segment, uint32_t *count) {
        assert(active == 1 && *offset == 0 && *count == 1);
        *offset = memory->length - (fault == Fault::ShortOffset);
        *count = fault == Fault::Count ? 0 : 1;
        segment->fIOVMAddr = fault == Fault::ZeroAddress ? 0 :
            fault == Fault::AddressEnd ? UINT32_MAX : base;
        segment->fLength = uint32_t(memory->length - (fault == Fault::ShortSegment));
        return fault == Fault::Generate ? 1 : 0;
    }
};

static void testRxPool() {
    using Pool = RtwRxDmaPool<Memory, Command>;
    static_assert(Pool::BlockBytes == 96 * 1024 && Pool::Blocks == 64);
    // Never rely on adjacency in either the CPU or DMA address space.
    std::vector<uint8_t> bytes(Pool::Blocks * (Pool::BlockBytes + 4096));
    std::array<uint8_t, RtwRxRing::Slots * 8> ring = {};
    for (unsigned failAt = 0; failAt <= Pool::Blocks; ++failAt) {
        Pool pool;
        Memory memory[Pool::Blocks] = {};
        Command command[Pool::Blocks] = {};
        unsigned allocations = 0;
        auto allocate = [&](size_t size, Memory *&m, Command *&c, uint32_t &address) {
            assert(size == Pool::BlockBytes && allocations < Pool::Blocks);
            const unsigned i = allocations++;
            m = &memory[i]; c = &command[i];
            m->length = size;
            m->bytes = bytes.data() + (Pool::Blocks - 1 - i) * (size + 4096);
            c->base = 0x100000 + i * 0x20000;
            if (i == failAt) c->fault = Fault::PartialPrepare;
            return rtwPrepareDmaMapping(m, c, &address);
        };
        assert(!pool.ready() && !pool.restart(ring.data(), ring.size()));
        assert(pool.reserve(allocate) == (failAt == Pool::Blocks));
        if (failAt != Pool::Blocks) {
            assert(allocations == failAt + 1 && !pool.ready());
            assert(!pool.restart(ring.data(), ring.size()));
        } else {
            assert(!pool.reserve(allocate) && allocations == Pool::Blocks);
            assert(!pool.restart(nullptr, ring.size()) && !pool.restart(ring.data(), ring.size() - 1));
            for (int cycle = 0; cycle <= 15; ++cycle) {
                ring.fill(0x9d);
                command[3].base += 0x01000000; // Simulated remap after power loss.
                assert(pool.restart(ring.data(), ring.size()) && pool.ready());
                for (unsigned i = 0; i < RtwRxRing::Slots; ++i) {
                    const auto block = i / Pool::SlotsPerBlock;
                    const auto offset = (i % Pool::SlotsPerBlock) * RtwRxRing::BufferBytes;
                    const uint32_t address = command[block].base + offset;
                    assert(pool.address(i) == address && pool.bytes(i) == memory[block].bytes + offset);
                    assert(pool.bytes(i)[8] == 0 && pool.bytes(i)[RtwRxRing::BufferBytes-1] == 0);
                    pool.bytes(i)[8] = pool.bytes(i)[RtwRxRing::BufferBytes-1] = 0xd0;
                    const auto *bd = ring.data() + 8 * i;
                    assert(bd[0] == 0 && bd[1] == 0x30 && bd[2] == 0 && bd[3] == 0);
                    for (unsigned j = 0; j < 4; ++j) assert(bd[4+j] == uint8_t(address >> (8*j)));
                }
                std::vector<unsigned> synced;
                auto sync = [&](Command *c) { synced.push_back(unsigned(c - command)); return true; };
                assert(pool.syncWindow(0, 0, sync) && synced.empty());
                assert(!pool.syncWindow(512, 1, sync) && !pool.syncWindow(0, 512, sync));
                assert(pool.syncWindow(511, 2, sync) && synced == std::vector<unsigned>({63, 0}));
                synced.clear();
                assert(pool.syncWindow(7, 511, sync) && synced.size() == Pool::Blocks);
                for (unsigned i = 0; i < Pool::Blocks; ++i) assert(synced[i] == i);
                unsigned calls = 0;
                assert(!pool.syncWindow(7, 20, [&](Command *) { return ++calls != 2; }) && calls == 2);
                pool.stop();
                assert(!pool.ready() && !pool.syncWindow(0, 1, sync));
            }
            const auto prior = ring;
            command[0].base += 4096;
            for (Fault f : {Fault::Generate, Fault::ShortSegment, Fault::AddressEnd, Fault::ZeroAddress}) {
                command[63].fault = f;
                assert(!pool.restart(ring.data(), ring.size()) && !pool.ready() && ring == prior);
            }
            command[63].fault = Fault::None;
            --memory[63].length;
            assert(!pool.restart(ring.data(), ring.size()) && ring == prior);
            ++memory[63].length;
            memory[63].bytes = nullptr;
            assert(!pool.restart(ring.data(), ring.size()) && ring == prior);
            assert(!memory[0].completions && !command[0].completions);
        }
        pool.release();
        pool.release();
        assert(!pool.ready() && !pool.restart(ring.data(), ring.size()));
        for (unsigned i = 0; i < allocations; ++i) {
            assert(memory[i].preparations == 1 && memory[i].completions == 1 && memory[i].releases == 1);
            assert(command[i].preparations == 1 && command[i].completions == 1 && command[i].releases == 1);
        }
    }
}

int main() {
    testRxPool();
    for (unsigned i = 0; i <= unsigned(Fault::AddressEnd); ++i) {
        const auto fault = static_cast<Fault>(i);
        Memory memory{fault}; Command command{fault}; uint64_t address = 0xdead;
        const bool success = rtwPrepareDmaMapping(&memory, &command, &address);
        assert(success == (fault == Fault::None));
        assert(command.preparations <= 1 && memory.preparations == 1);
        if (success) {
            assert(address == 0x1000 && command.active == 1 && memory.active == 1);
        } else assert(address == 0);
        Memory *ownedMemory = &memory;
        Command *ownedCommand = &command;
        rtwReleaseDmaMapping(ownedMemory, ownedCommand);
        assert(!ownedMemory && !ownedCommand);
        rtwReleaseDmaMapping(ownedMemory, ownedCommand); // free() following stop().
        assert(memory.releases == 1 && command.releases == 1);
        assert(!command.active && !command.memory && !memory.active);
        assert(memory.completions == (fault == Fault::Memory ? 0U : 1U));
        const unsigned prepared = fault == Fault::Memory || fault == Fault::Bind ||
            fault == Fault::Prepare ? 0 : 1;
        assert(command.completions == prepared);
    }
    Memory memory{Fault::None}; Command command{Fault::None}; uint64_t address = 7;
    command.memory = &memory;
    assert(!rtwPrepareDmaMapping(&memory, &command, &address));
    assert(command.memory == &memory && !command.clears && !memory.preparations);
    command.memory = nullptr;
    assert(!rtwPrepareDmaMapping(static_cast<Memory *>(nullptr), &command, &address));
    assert(!rtwPrepareDmaMapping(&memory, static_cast<Command *>(nullptr), &address));
    assert(!rtwPrepareDmaMapping(&memory, &command, static_cast<uint64_t *>(nullptr)));
    const uint64_t invalidLengths[] = {0, uint64_t(UINT32_MAX) + 1};
    for (uint64_t length : invalidLengths) {
        memory.length = length;
        assert(!rtwPrepareDmaMapping(&memory, &command, &address));
        assert(!memory.preparations);
    }
    memory.length = 4096; command.base = UINT32_MAX - 4095;
    assert(rtwPrepareDmaMapping(&memory, &command, &address));
    assert(address == uint64_t(UINT32_MAX) - 4095);
    command.complete(); command.clearMemoryDescriptor(false); memory.complete();

    // The first H2C/RX mapping may succeed before the second mapping fails.
    Memory first{Fault::None}, second{Fault::PartialPrepare};
    Command firstCommand{Fault::None}, secondCommand{Fault::PartialPrepare};
    Memory *firstOwner = &first, *secondOwner = &second;
    Command *firstCmdOwner = &firstCommand, *secondCmdOwner = &secondCommand;
    assert(rtwPrepareDmaMapping(firstOwner, firstCmdOwner, &address));
    assert(!rtwPrepareDmaMapping(secondOwner, secondCmdOwner, &address));
    rtwReleaseDmaMapping(firstOwner, firstCmdOwner);
    rtwReleaseDmaMapping(secondOwner, secondCmdOwner);
    assert(first.completions == 1 && second.completions == 1);
    assert(firstCommand.completions == 1 && secondCommand.completions == 1);
    assert(first.releases == 1 && second.releases == 1);

    Memory unprepared{Fault::None}; Command unbound{Fault::None};
    Memory *memoryOnly = &unprepared, *noMemory = nullptr;
    Command *noCommand = nullptr, *commandOnly = &unbound;
    rtwReleaseDmaMapping(memoryOnly, noCommand);
    rtwReleaseDmaMapping(noMemory, commandOnly);
    assert(unprepared.releases == 1 && !unprepared.completions);
    assert(unbound.releases == 1 && !unbound.completions);
    puts("DMA mapping: 64 partial failures, 512 RX slots, 15 restarts, remap, wrapped sync and release passed.");
}
