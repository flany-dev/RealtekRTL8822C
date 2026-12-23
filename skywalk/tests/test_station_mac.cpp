#include "RtwStationMac.hpp"
#include <assert.h>
#include <stdio.h>

using RtwStationMac::Result;
static const uint8_t initial[6] = {0x38, 0xd5, 0x7a, 0x7a, 0x59, 0x87};
static const uint8_t target[6] = {0x82, 0x97, 0x4c, 0xd8, 0x28, 0xb7};
struct IO {
    uint8_t hardware[6], bsd[6];
    unsigned writes = 0, publishes = 0;
    unsigned badWrite = 0, badPublish = 0;
    bool allWritesBad = false, allPublishesBad = false;
    IO() { memcpy(hardware, initial, 6); memcpy(bsd, initial, 6); }
    void read(uint8_t *out) { memcpy(out, hardware, 6); }
    void write(const uint8_t *value) {
        memcpy(hardware, value, 6);
        if (++writes == badWrite || allWritesBad) hardware[5] ^= 1;
    }
    bool publish(const uint8_t *value) {
        memcpy(bsd, value, 6); // Exercise failure after a partial native update.
        return ++publishes != badPublish && !allPublishesBad;
    }
};

int main() {
    uint8_t current[6];
    const uint8_t invalid[][6] = {{}, {1, 2, 3, 4, 5, 6}, {255, 255, 255, 255, 255, 255}};
    for (const auto &bad : invalid) {
        IO io; memcpy(current, initial, 6);
        assert(RtwStationMac::change(current, bad, io) == Result::InvalidAddress);
        assert(!io.writes && !io.publishes && !memcmp(current, initial, 6));
    }
    assert(!RtwStationMac::valid(nullptr));
    for (unsigned failure = 0; failure < 6; ++failure) {
        IO io; memcpy(current, initial, 6);
        if (failure == 1) io.hardware[5] ^= 1;
        if (failure == 2) io.badWrite = 1;
        if (failure == 3) io.badPublish = 1;
        if (failure == 4) io.allWritesBad = true;
        if (failure == 5) io.allPublishesBad = true;
        const Result expected[] = {Result::Committed, Result::PriorMismatch,
            Result::HardwareMismatch, Result::LinkLayerFailure,
            Result::RollbackFailure, Result::RollbackFailure};
        assert(RtwStationMac::change(current, target, io) == expected[failure]);
        assert(!memcmp(current, failure ? initial : target, 6));
        if (!failure || failure == 2 || failure == 3) {
            assert(!memcmp(io.hardware, current, 6));
            assert(!memcmp(io.bsd, current, 6));
        }
        if (failure == 1) assert(!io.writes && !io.publishes);
    }
    IO io; memcpy(current, initial, 6);
    assert(RtwStationMac::change(current, current, io) == Result::Committed);
    assert(!memcmp(io.hardware, current, 6) && !memcmp(io.bsd, current, 6));
    puts("Station MAC: admission, exact commit, native partial failure and rollback failures passed.");
}
