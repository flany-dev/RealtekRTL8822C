#include "RtwRxRing.hpp"
#include "RtwRxScanCache.hpp"
#include <assert.h>
#include <stdio.h>
#include <memory>

int main() {
    RtwRxRing ring;
    uint16_t count=123;
    assert(!ring.pendingCount(UINT32_MAX,count) && count==123);
    for (uint32_t wp=512;wp<4096;++wp) assert(!ring.pendingCount(wp<<16,count));
    // Every producer/consumer wrap combination, and retry after outbound-sync failure.
    for (unsigned consumer=0;consumer<512;++consumer) {
        assert(ring.index()==consumer);
        for (unsigned producer=0;producer<512;++producer) {
            assert(ring.pendingCount((producer<<16)|consumer,count));
            assert(count==(producer+512-consumer)%512);
        }
        ring.consumed();
        assert(ring.publicationPending());
        // Failed DMA synchronization leaves the consumer unpublished and
        // forbids another drain; retry success alone makes it eligible again.
        for (unsigned failure=0;failure<3;++failure) {
            assert(!ring.pendingCount(0,count));
            assert(ring.index()==(consumer+1)%512);
        }
        ring.published();
        assert(!ring.publicationPending());
    }
    uint8_t descriptor[10];
    for (auto &v:descriptor) v=0xaa;
    RtwRxRing::rearm(descriptor+1,0x12345678);
    const uint8_t expected[]={0xaa,0x00,0x30,0x00,0x00,0x78,0x56,0x34,0x12,0xaa};
    assert(memcmp(descriptor,expected,sizeof(descriptor))==0);

    auto cache=std::make_unique<RtwRxScanCache>();
    auto batch=std::make_unique<RtwRxScanCache::Batch>();
    RtwRxScanResult24G720 a={}, b={};
    a.metadata.bssid[5]=1; b.metadata.bssid[5]=2;
    cache->insert(a,100); cache->insert(b,100);
    uint64_t boundary=cache->lastObservation();
    cache->copyFresh(*batch,100,101,boundary);
    assert(batch->count==0);
    cache->insert(b,100); // New observation, same CPU millisecond, same BSSID.
    cache->copyFresh(*batch,100,101,boundary);
    assert(batch->count==1 && batch->entries[0].result.metadata.bssid[5]==2);
    assert(batch->entries[0].observation>boundary);
    cache->copyFresh(*batch,0,30101,boundary); assert(batch->count==0);
    cache->invalidate();
    assert(!cache->copyCandidate(b.metadata.bssid,101,a));
    cache->insert(b,101);
    assert(cache->lastObservation() > boundary && cache->copyCandidate(b.metadata.bssid,101,a));
    puts("RX ownership tests: 262144 wrap pairs, invalid indices, sync-retry state, rearm bytes and same-ms observations passed");
}
