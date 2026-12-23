#include "RtwControlSnapshot24G720.hpp"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main() {
    assert(!rtwWriteInactiveLowLatencyInfo24G720(nullptr, 4));
    for (size_t capacity = 0; capacity <= 8; ++capacity) {
        uint8_t guarded[10];
        memset(guarded, 0xa5, sizeof(guarded));
        assert(rtwWriteInactiveLowLatencyInfo24G720(guarded + 1, capacity) ==
               (capacity >= 4));
        for (size_t i = 0; i < sizeof(guarded); ++i)
            assert(guarded[i] == (capacity >= 4 && i >= 1 && i < 5 ? 0 : 0xa5));
    }
    puts("Control snapshot: native four-byte boundary and short/null outputs passed.");
}
