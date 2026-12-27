#include "RtwDataPath.hpp"
#include <assert.h>
#include <stdio.h>
#include <vector>

static uint16_t get16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t get32(const uint8_t *p) {
    return static_cast<uint32_t>(get16(p)) | (static_cast<uint32_t>(get16(p + 2)) << 16);
}

struct MockBeqIO {
    uint32_t indices = 0;
    bool failPayloadSync = false;
    bool failRingSync = false;
    unsigned publishCalls = 0, payloadSyncs = 0, ringSyncs = 0;

    uint32_t readIndices() { return indices; }
    bool syncPayload() { ++payloadSyncs; return !failPayloadSync; }
    bool syncRing() { ++ringSyncs; return !failRingSync; }
    void publishWrite(uint16_t next) {
        indices = (indices & 0xFFFF0000U) | static_cast<uint32_t>(next);
        ++publishCalls;
    }
    void hwAdvanceTo(uint16_t hwIdx) {
        indices = (indices & 0x0000FFFFU) | (static_cast<uint32_t>(hwIdx) << 16);
    }
};

static void testEncapsulation() {
    const uint8_t bssid[6] = {0x96, 0xBF, 0x90, 0x44, 0x31, 0x8A};
    const uint8_t sta[6] = {0x46, 0xA0, 0xA5, 0x50, 0x04, 0x2F};
    const uint8_t dstBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    // 1. ARP request (42 bytes): 14B Ethernet II + 28B ARP payload.
    uint8_t arpEth[42] = {};
    memcpy(arpEth, dstBcast, 6);
    memcpy(arpEth + 6, sta, 6);
    arpEth[12] = 0x08;
    arpEth[13] = 0x06;
    for (size_t i = 14; i < sizeof(arpEth); ++i) arpEth[i] = static_cast<uint8_t>(i);

    uint8_t wifi[RtwDataFrame::MaxWifiBytes] = {};
    size_t wifiLen = 0;
    assert(RtwDataFrame::encapsulate8023ToOpen80211(
        arpEth, sizeof(arpEth), bssid, sta, 0x123, wifi, sizeof(wifi), wifiLen));
    assert(wifiLen == 24 + 8 + 28);
    assert(wifi[0] == 0x08 && wifi[1] == 0x01); // Data, ToDS=1, Protected=0
    assert(memcmp(wifi + 4, bssid, 6) == 0);
    assert(memcmp(wifi + 10, sta, 6) == 0);
    assert(memcmp(wifi + 16, dstBcast, 6) == 0);
    assert(get16(wifi + 22) == static_cast<uint16_t>(0x123U << 4));
    assert(wifi[24] == 0xAA && wifi[25] == 0xAA && wifi[26] == 0x03);
    assert(wifi[27] == 0x00 && wifi[28] == 0x00 && wifi[29] == 0x00);
    assert(wifi[30] == 0x08 && wifi[31] == 0x06);
    assert(memcmp(wifi + 32, arpEth + 14, 28) == 0);

    // 2. DHCP/IPv4 packet (342 bytes).
    uint8_t dhcpEth[342] = {};
    memcpy(dhcpEth, dstBcast, 6);
    memcpy(dhcpEth + 6, sta, 6);
    dhcpEth[12] = 0x08;
    dhcpEth[13] = 0x00;
    for (size_t i = 14; i < sizeof(dhcpEth); ++i) dhcpEth[i] = static_cast<uint8_t>(i ^ 0x5A);
    assert(RtwDataFrame::encapsulate8023ToOpen80211(
        dhcpEth, sizeof(dhcpEth), bssid, sta, 0x0FFF, wifi, sizeof(wifi), wifiLen));
    assert(wifiLen == 24 + 8 + (342 - 14));
    assert(get16(wifi + 22) == static_cast<uint16_t>(0x0FFFU << 4));

    // 3. Max Ethernet II frame (1518 bytes).
    uint8_t maxEth[RtwDataFrame::MaxEthernetBytes] = {};
    memcpy(maxEth, bssid, 6);
    memcpy(maxEth + 6, sta, 6);
    maxEth[12] = 0x86;
    maxEth[13] = 0xDD;
    assert(RtwDataFrame::encapsulate8023ToOpen80211(
        maxEth, sizeof(maxEth), bssid, sta, 1, wifi, sizeof(wifi), wifiLen));
    assert(wifiLen == 24 + 8 + (RtwDataFrame::MaxEthernetBytes - 14));

    // 4. Encapsulation negative bounds + QoS Data (26-byte header, 0x88).
    assert(!RtwDataFrame::encapsulate8023ToOpen80211(nullptr, 42, bssid, sta, 0, wifi, sizeof(wifi), wifiLen));
    assert(!RtwDataFrame::encapsulate8023ToOpen80211(arpEth, 13, bssid, sta, 0, wifi, sizeof(wifi), wifiLen));
    uint8_t overEth[RtwDataFrame::MaxEthernetBytes + 1] = {};
    assert(!RtwDataFrame::encapsulate8023ToOpen80211(overEth, sizeof(overEth), bssid, sta, 0, wifi, sizeof(wifi), wifiLen));
    assert(!RtwDataFrame::encapsulate8023ToOpen80211(
        arpEth, sizeof(arpEth), bssid, sta, 0, wifi, (24 + 8 + (sizeof(arpEth) - 14)) - 1, wifiLen));

    assert(RtwDataFrame::encapsulate8023ToOpen80211(
        maxEth, sizeof(maxEth), bssid, sta, 7, wifi, sizeof(wifi), wifiLen, true));
    assert(wifiLen == 26 + 8 + (RtwDataFrame::MaxEthernetBytes - 14));
    assert(wifi[0] == 0x88 && wifi[1] == 0x01 && wifi[24] == 0x00 && wifi[25] == 0x00);
    assert(wifi[26] == 0xAA && wifi[32] == 0x86 && wifi[33] == 0xDD);
}

static void testCcmpData() {
    using F = RtwDataFrame;
    using Ring = RtwDataTxRing;
    const uint8_t ap[6] = {2,1,2,3,4,5}, sta[6] = {2,6,7,8,9,10}, peer[6] = {2,11,12,13,14,15};
    uint8_t eth[F::MaxEthernetBytes] = {}, out[sizeof(eth)] = {}, wifi[F::MaxWifiBytes + 8] = {};
    memcpy(eth,sta,6); memcpy(eth+6,peer,6);
    eth[12]=8;
    for (size_t i = 14; i < sizeof(eth); ++i) eth[i] = uint8_t(i);
    std::vector<uint8_t> desc(Ring::Count * Ring::DescriptorBytes), payload(Ring::Count * Ring::SlotBytes);
    const Ring::Buffers bufs{desc.data(),desc.size(),payload.data(),payload.size(),0x21000000};
    for (bool qos : {false,true}) {
        const size_t hdr = qos ? 26 : 24;
        size_t n = 0, bytes = 0;
        uint64_t pn = 0xffffffffffffULL;
        assert(F::encapsulate8023ToOpen80211(eth,sizeof(eth),ap,peer,7,wifi,F::MaxWifiBytes,n,qos));
        assert(!F::protect(wifi,n,F::MaxWifiBytes,pn));
        pn = 0x01020304ffffULL;
        assert(!F::protect(wifi,n,n+7,pn));
        assert(F::protect(wifi,n,F::MaxWifiBytes,pn));
        const uint8_t expected[8] = {0,0,0,0x20,5,3,2,1};
        assert(wifi[1] == 0x41 && !memcmp(wifi+hdr,expected,8));
        Ring tx; MockBeqIO io;
        assert(tx.submit(bufs,wifi,n,true,7,io) == Ring::Result::Submitted);
        assert(get32(payload.data()+4) == ((7U<<16) | (3U<<22)));
        uint16_t checksum = 0;
        for (size_t i = 0; i < Ring::TxBytes; i += 2) checksum ^= get16(payload.data()+i);
        assert(!checksum && !memcmp(payload.data()+Ring::TxBytes,wifi,n));
        // Simulate hardware-decrypted FromDS, complete with trailing MIC.
        wifi[1] = 0x42; memcpy(wifi+4,sta,6); memcpy(wifi+10,ap,6); memcpy(wifi+16,peer,6);
        if (qos) wifi[24] = 5;
        memset(wifi+n,0x55,8); n += 8;
        F::PacketNumber info;
        auto decode = [&](size_t length, uint32_t status) {
            return F::decapsulate80211To8023(wifi,length,ap,sta,out,sizeof(out),bytes,&info,status);
        };
        const uint32_t aes = 4U << 20;
        for (auto invalid : {0U, 3U<<20, aes|0x4000U, aes|0x8000U, aes|(1U<<27)})
            assert(decode(n,invalid) == F::RxReject::Protected);
        assert(decode(hdr+23,aes) == F::RxReject::Protected);
        assert(decode(n,aes) == F::RxReject::Accepted && bytes == sizeof(eth));
        assert(!memcmp(eth,out,bytes) && info.pn == pn && info.tid == (qos ? 5 : 0));
        wifi[hdr+3] |= 0x40;
        assert(decode(n,aes) == F::RxReject::Protected);
        wifi[4] = 1;
        assert(decode(n,aes) == F::RxReject::Accepted && info.group && info.key == 1);
        wifi[hdr+3] = 0;
        assert(decode(n,aes) == F::RxReject::Protected);
    }
}

static void testDecapsulationAndRoundTrip() {
    const uint8_t bssid[6] = {0x96, 0xBF, 0x90, 0x44, 0x31, 0x8A};
    const uint8_t sta[6] = {0x46, 0xA0, 0xA5, 0x50, 0x04, 0x2F};
    const uint8_t router[6] = {0x96, 0xBF, 0x90, 0x44, 0x31, 0x8B};
    const uint8_t otherSta[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    // Build FromDS=1 non-QoS frame from router -> sta (IPv4 64B payload).
    auto makeFromDs = [&](bool qos, bool htc, bool ouiF8, const uint8_t da[6], const uint8_t sa[6]) {
        const size_t hdrLen = 24 + (qos ? 2 : 0) + (htc ? 4 : 0);
        std::vector<uint8_t> f(hdrLen + 8 + 46, 0);
        f[0] = qos ? 0x88 : 0x08;
        f[1] = static_cast<uint8_t>(0x02 | (htc ? 0x80 : 0x00)); // FromDS=1
        memcpy(f.data() + 4, da, 6);
        memcpy(f.data() + 10, bssid, 6);
        memcpy(f.data() + 16, sa, 6);
        f[hdrLen + 0] = 0xAA;
        f[hdrLen + 1] = 0xAA;
        f[hdrLen + 2] = 0x03;
        f[hdrLen + 5] = ouiF8 ? 0xF8 : 0x00;
        f[hdrLen + 6] = 0x08;
        f[hdrLen + 7] = 0x00;
        for (size_t i = 0; i < 46; ++i) f[hdrLen + 8 + i] = static_cast<uint8_t>(0x30 + i);
        return f;
    };

    uint8_t eth[RtwDataFrame::MaxEthernetBytes] = {};
    size_t ethLen = 0;

    // 1. Non-QoS unicast RFC 1042 + Broadcast + QoS (+2B) + QoS+HTC (+6B) + 802.1H OUI F8.
    for (int mode = 0; mode < 4; ++mode) {
        const bool qos = (mode == 1 || mode == 2 || mode == 3);
        const bool htc = (mode == 2);
        const bool f8 = (mode == 3);
        const uint8_t *da = (mode == 1) ? bcast : sta;
        auto f = makeFromDs(qos, htc, f8, da, router);
        assert(RtwDataFrame::decapsulate80211To8023(
            f.data(), f.size(), bssid, sta, eth, sizeof(eth), ethLen) == RtwDataFrame::RxReject::Accepted);
        assert(ethLen == 14 + 46);
        assert(memcmp(eth, da, 6) == 0);
        assert(memcmp(eth + 6, router, 6) == 0);
        assert(eth[12] == 0x08 && eth[13] == 0x00);
        assert(eth[14] == 0x30 && eth[59] == 0x30 + 45);
    }

    // 2. Round-trip encapsulate -> AP FromDS relay -> decapsulate.
    uint8_t orig[200] = {};
    memcpy(orig, sta, 6);
    memcpy(orig + 6, router, 6);
    orig[12] = 0x08; orig[13] = 0x06;
    for (size_t i = 14; i < sizeof(orig); ++i) orig[i] = static_cast<uint8_t>(i);
    uint8_t wifi[RtwDataFrame::MaxWifiBytes] = {};
    size_t wifiLen = 0;
    assert(RtwDataFrame::encapsulate8023ToOpen80211(orig, sizeof(orig), bssid, router, 7, wifi, sizeof(wifi), wifiLen));
    wifi[1] = 0x02; // Relay FromDS=1
    memcpy(wifi + 4, sta, 6);
    memcpy(wifi + 10, bssid, 6);
    memcpy(wifi + 16, router, 6);
    assert(RtwDataFrame::decapsulate80211To8023(wifi, wifiLen, bssid, sta, eth, sizeof(eth), ethLen) ==
           RtwDataFrame::RxReject::Accepted);
    assert(ethLen == sizeof(orig));
    assert(memcmp(eth, orig, sizeof(orig)) == 0);

    // 3. All negative RxReject cases.
    auto good = makeFromDs(false, false, false, sta, router);
    assert(RtwDataFrame::decapsulate80211To8023(good.data(), 31, bssid, sta, eth, sizeof(eth), ethLen) ==
           RtwDataFrame::RxReject::TooShort);

    { auto bad = good; bad[0] = 0x80; // Management Beacon
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::NotData); }
    { auto bad = good; bad[0] = 0x48; // Null Data
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::NullData); }
    { auto bad = good; bad[1] = 0x01; // ToDS=1 instead of FromDS=1
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::WrongDs); }
    { auto bad = good; bad[1] = 0x42; // Protected=1
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::Protected); }
    { auto bad = good; bad[10] ^= 0xFF; // Wrong BSSID
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::WrongBssid); }
    { auto bad = good; memcpy(bad.data() + 4, otherSta, 6); // Another station's unicast
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::WrongDest); }
    { auto bad = makeFromDs(false, false, false, bcast, sta); // Own echoed broadcast
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::OwnEcho); }
    { auto bad = good; bad[0] = 0x88; // QoS header claims 26B+8B, only pass 33B
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), 33, bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::BadHeaderLen); }
    { auto bad = good; bad[24] = 0x00; // Non-SNAP LLC
      assert(RtwDataFrame::decapsulate80211To8023(bad.data(), bad.size(), bssid, sta, eth, sizeof(eth), ethLen) ==
             RtwDataFrame::RxReject::NotSnap); }
    assert(RtwDataFrame::decapsulate80211To8023(good.data(), good.size(), bssid, sta, eth, 14 + 45, ethLen) ==
           RtwDataFrame::RxReject::OutputTooSmall);
}

static void testDataTxRingAndH2C() {
    std::vector<uint8_t> ring(RtwDataTxRing::Count * RtwDataTxRing::DescriptorBytes, 0);
    std::vector<uint8_t> payload(RtwDataTxRing::Count * RtwDataTxRing::SlotBytes, 0);
    const uint64_t dmaBase = 0x20000000ULL;
    const RtwDataTxRing::Buffers bufs{
        ring.data(), ring.size(), payload.data(), payload.size(), dmaBase};

    RtwDataTxRing tx;
    MockBeqIO io;
    assert(tx.available() == RtwDataTxRing::Count - 1U);

    uint8_t wifi[128] = {};
    wifi[0] = 0x08;
    wifi[1] = 0x01;
    wifi[4] = 0x96; // Unicast BSSID (bit 0 = 0 -> BMC=0)
    for (size_t i = 24; i < sizeof(wifi); ++i) wifi[i] = static_cast<uint8_t>(i);

    // Submit 255 frames until Full.
    for (uint16_t i = 0; i < RtwDataTxRing::Count - 1U; ++i) {
        assert(tx.submit(bufs, wifi, sizeof(wifi), false, i, io) == RtwDataTxRing::Result::Submitted);
        assert(tx.writeIndex() == (i + 1U));
        assert(tx.pending() == (i + 1U));
        assert(tx.available() == (RtwDataTxRing::Count - 2U - i));

        const uint8_t *txd = payload.data() + static_cast<size_t>(i) * RtwDataTxRing::SlotBytes;
        assert(get32(txd + 0) == (sizeof(wifi) | (48U << 16) | (1U << 26)));
        assert(get32(txd + 4) == (6U << 16)); // 2.4G BG rate_id = 6, QSEL = 0 (BEQ)
        assert(get32(txd + 16) == 0x04U);     // 6 Mbps initial rate
        assert((get32(txd + 36) >> 12) == i);
        uint16_t csum = 0;
        for (size_t w = 0; w < 48; w += 2) csum ^= get16(txd + w);
        assert(csum == 0);
        assert(memcmp(txd + 48, wifi, sizeof(wifi)) == 0);

        const uint8_t *bd = ring.data() + static_cast<size_t>(i) * RtwDataTxRing::DescriptorBytes;
        const uint32_t expectedPsb = static_cast<uint32_t>((sizeof(wifi) + 48U + 127U) / 128U);
        const uint32_t expectedDma = static_cast<uint32_t>(dmaBase + static_cast<uint64_t>(i) * RtwDataTxRing::SlotBytes);
        assert(get32(bd + 0) == (48U | (expectedPsb << 16)));
        assert(get32(bd + 4) == expectedDma);
        assert(get32(bd + 8) == sizeof(wifi));
        assert(get32(bd + 12) == expectedDma + 48U);
    }
    assert(tx.submit(bufs, wifi, sizeof(wifi), false, 999, io) == RtwDataTxRing::Result::Full);
    assert(io.publishCalls == 255);

    // Reclaim 100 slots, wrap past 255 -> 0 -> 10.
    io.hwAdvanceTo(100);
    assert(tx.observe(io.readIndices()));
    assert(tx.reclaimedCount() == 100);
    assert(tx.pending() == 155);
    wifi[4] = 0xFF; // Multicast Addr1 -> BMC bit 24 set.
    for (int j = 0; j < 12; ++j) {
        assert(tx.submit(bufs, wifi, sizeof(wifi), true, static_cast<uint16_t>(300 + j), io) ==
               RtwDataTxRing::Result::Submitted);
    }
    assert(tx.writeIndex() == 11U); // Wrapped: 255 -> 0 .. 10 -> next write = 11.
    const uint8_t *wrapTxd = payload.data() + 0U * RtwDataTxRing::SlotBytes;
    assert((get32(wrapTxd + 0) & (1U << 24)) != 0);
    assert(get32(wrapTxd + 4) == (7U << 16)); // 5G rate_id = 7

    // Sync failure does not advance write pointer or ring doorbell.
    const uint16_t preWrite = tx.writeIndex();
    const unsigned prePub = io.publishCalls;
    io.failPayloadSync = true;
    assert(tx.submit(bufs, wifi, sizeof(wifi), false, 1, io) == RtwDataTxRing::Result::PayloadSyncFailure);
    assert(tx.writeIndex() == preWrite && io.publishCalls == prePub);
    io.failPayloadSync = false;
    io.failRingSync = true;
    assert(tx.submit(bufs, wifi, sizeof(wifi), false, 1, io) == RtwDataTxRing::Result::RingSyncFailure);
    assert(tx.writeIndex() == preWrite && io.publishCalls == prePub);
    io.failRingSync = false;

    // Invalid hardware index faults permanently and rejects future submissions.
    assert(!tx.observe(0xFFFFFFFFU));
    assert(tx.faulted() && tx.available() == 0);
    assert(tx.submit(bufs, wifi, sizeof(wifi), false, 1, io) == RtwDataTxRing::Result::InvalidIndex);

    // H2C payload checks (legacy + HT20 1x1/2x2 + SGI20) + HT TX rate override.
    uint32_t w0 = 0, w1 = 0;
    RtwH2CMailboxPayloads::buildRaInfo(0, false, w0, w1);
    assert(w0 == 0x40260040U && w1 == 0x00000FFFU);
    RtwH2CMailboxPayloads::buildRaInfo(0, true, w0, w1);
    assert(w0 == 0x40270040U && w1 == 0x00000FF0U);

    uint8_t rateId = 0;
    RtwH2CMailboxPayloads::buildRaInfo(0, false, true, 0xff, 0xff, true, w0, w1, rateId);
    assert(rateId == 2 && w0 == (0x40220040U | (1U << 23)) && w1 == 0x0FFFF015U);
    RtwH2CMailboxPayloads::buildRaInfo(0, false, true, 0xff, 0x00, false, w0, w1, rateId);
    assert(rateId == 3 && w0 == 0x40230040U && w1 == 0x000FF015U);
    RtwH2CMailboxPayloads::buildRaInfo(0, true, true, 0xff, 0xff, true, w0, w1, rateId);
    assert(rateId == 4 && w0 == (0x40240040U | (1U << 23)) && w1 == 0x0FFFF030U);
    RtwH2CMailboxPayloads::buildRaInfo(0, true, true, 0xff, 0x00, false, w0, w1, rateId);
    assert(rateId == 5 && w0 == 0x40250040U && w1 == 0x000FF030U);

    RtwDataTxRing wide;
    auto seed = RtwH2CMailboxPayloads::operationalRate(true,true,255,255,true,0x003ff000,2,w0,w1,rateId);
    assert(seed == 0x35 && rateId == 10 && w1 == 0x003ff010 && w0 == 0x52aa0040);
    seed = RtwH2CMailboxPayloads::operationalRate(true,true,255,255,true,0xfffff000,2,w0,w1,rateId);
    assert(seed == 0x3f && rateId == 9 && w1 == 0xfffff010 && w0 == 0x52a90040);
    assert(wide.stage(bufs,wifi,sizeof(wifi),true,0,rateId,seed,0,0,0,2)==RtwDataTxRing::Result::Submitted);
    assert(get32(payload.data()+20) == 0x40 && get32(payload.data()+16) == 0x3f);
    assert(wide.stage(bufs,wifi,sizeof(wifi),false,1,rateId,seed,0,0,0,2)==RtwDataTxRing::Result::InvalidBuffer);
    uint8_t rpt[] = {12,0,0xbf,0,0,0,0,0,2};
    RtwTxRate result;
    assert(result.decode(RtwTxRate::report(rpt,9,2)) && result.mbps == 866 && result.gi == 400 &&
           result.streams == 2 && result.vht && result.mcs == 9 && result.mhz == 80);
    assert(!result.decode(RtwTxRate::report(rpt,9,1)) && !RtwTxRate::report(rpt,8,2));
    rpt[8] = 0;
    assert(!RtwTxRate::report(rpt,9,2));
    rpt[2] = 0x9b; rpt[8] = 1;
    assert(result.decode(RtwTxRate::report(rpt,9,2)) && result.mbps == 300 && !result.vht);
    rpt[3] = 1;
    assert(!RtwTxRate::report(rpt,9,2));
    RtwDataTxRing txHt;
    io = {};
    assert(RtwH2CMailboxPayloads::initialDataRate(true, 0xff, 0x0f) == 0x17); // MCS11
    assert(RtwH2CMailboxPayloads::initialDataRate(true, 0x03, 0) == 0x0d);
    assert(RtwH2CMailboxPayloads::initialDataRate(false, 0xff, 0xff) == 0x04);
    assert(txHt.submit(bufs, wifi, sizeof(wifi), false, 9, io, 2, 0x1b) == RtwDataTxRing::Result::Submitted);
    assert(((get32(payload.data() + 4) >> 16) & 0x1FU) == 2U);
    assert(get32(payload.data() + 16) == 0x1bU);

    RtwH2CMailboxPayloads::buildMediaStatus(0, true, w0, w1);
    assert(w0 == 0x00000101U && w1 == 0U);
    RtwH2CMailboxPayloads::buildMediaStatus(0, false, w0, w1);
    assert(w0 == 0x00000001U && w1 == 0U);
}

static void testBlockAckNegotiation() {
    using BA = RtwBlockAck;
    const uint8_t ap[6] = {2, 1, 2, 3, 4, 5}, sta[6] = {2, 5, 4, 3, 2, 1};
    uint8_t frame[BA::ActionBytes];
    BA::Transmit tx;
    tx.reset((5U << 2) | 3U);
    assert(tx.density == 5 && tx.maximum == 31 && tx.due(0) && !tx.subframes(0));
    tx.beginAttempt(10);
    BA::buildRequest(frame, ap, sta, tx.token, 0x1234);
    assert(!memcmp(frame + 4, ap, 6) && !memcmp(frame + 10, sta, 6) && !memcmp(frame + 16, ap, 6));
    assert(frame[0] == 0xd0 && frame[24] == 3 && frame[25] == 0 && frame[26] == 1);
    assert(get16(frame + 27) == 0x1002 && !get16(frame + 29) && get16(frame + 31) == 0x2340);

    // A valid AP action has the opposite RA/TA and retains the AP BSSID.
    auto fromAp = [&] {
        memcpy(frame + 4, sta, 6);
        memcpy(frame + 10, ap, 6);
    };
    fromAp();
    BA::Action request;
    assert(BA::decode(frame, sizeof(frame), ap, sta, request));
    assert(request.kind == BA::Action::Request && request.window == 64 && request.start == 0x234);
    BA::buildResponse(frame, ap, sta, request, true, 8);
    fromAp();
    BA::write16(frame + 31, 100);
    BA::Action response;
    assert(!BA::decode(frame, sizeof(frame) - 1, ap, sta, response));
    frame[16] ^= 1;
    assert(!BA::decode(frame, sizeof(frame), ap, sta, response));
    frame[16] ^= 1;
    assert(BA::decode(frame, sizeof(frame), ap, sta, response));
    assert(!tx.response(response, 20)); // Nothing entered the management ring.
    tx.pending = true;
    auto wrong = response;
    wrong.token++;
    assert(!tx.response(wrong, 20) && tx.pending);
    wrong = response;
    wrong.tid++;
    assert(!tx.response(wrong, 20) && tx.pending);
    assert(tx.response(response, 20) && tx.subframes(121) == 8 && !tx.subframes(122));
    assert(!tx.response(response, 123) && !tx.due(5000));

    const auto previousToken = tx.token;
    for (unsigned badCase = 0; badCase < 4; ++badCase) {
        tx.reset(0);
        assert(tx.maximum == 3 && !tx.subframes(0));
        tx.beginAttempt(0);
        assert(tx.token != previousToken);
        tx.pending = true;
        wrong = response;
        wrong.token = tx.token;
        if (badCase == 0) wrong.status = 37;
        if (badCase == 1) wrong.immediate = false;
        if (badCase == 2) wrong.window = 0;
        if (badCase == 3) wrong.window = BA::TxWindow + 1;
        assert(tx.response(wrong, 20) && !tx.subframes(20) && !tx.due(5000));
    }
    tx.reset(3);
    for (unsigned i = 0; i < BA::MaxAttempts; ++i) {
        const auto now = i * BA::RetryMS;
        assert(tx.due(now));
        tx.beginAttempt(now);
        tx.pending = true;
        response.token = tx.token;
        assert(!tx.response(response, now + BA::RetryMS));
        assert(!tx.due(now + BA::RetryMS - 1));
    }
    assert(!tx.due(10000));
    tx.close();
    assert(!tx.pending && !tx.subframes(10000));

    uint8_t bar[20] = {0x84};
    memcpy(bar + 4, sta, 6);
    memcpy(bar + 10, ap, 6);
    BA::write16(bar + 16, 4);
    BA::write16(bar + 18, 4095U << 4);
    uint16_t start;
    assert(BA::decodeBar(bar, sizeof(bar), ap, sta, start) && start == 4095);
    assert(!BA::decodeBar(bar, sizeof(bar) - 1, ap, sta, start));
    BA::write16(bar + 16, 6);
    assert(!BA::decodeBar(bar, sizeof(bar), ap, sta, start));
    BA::write16(bar + 16, 4 | (1U << 12));
    assert(!BA::decodeBar(bar, sizeof(bar), ap, sta, start));
}

static void testBlockAckRxOrdering() {
    RtwRxBlockAck rx;
    RtwBlockAck::Action request{};
    request.start = 4094;
    request.token = 24;
    std::vector<uint8_t> released;
    auto deliver = [&](const RtwRxBlockAck::Frame &frame) {
        assert(frame.length == 1);
        assert(frame.security.pn == frame.bytes[0]);
        released.push_back(frame.bytes[0]);
    };
    auto receive = [&](uint16_t sequence, uint8_t byte, uint64_t now) {
        RtwRxBlockAck::Frame frame;
        frame.length = 1;
        frame.security.pn = byte;
        frame.bytes[0] = byte;
        rx.receive(sequence, frame, now, deliver);
    };
    rx.start(request, 8, 0);
    receive(4095, 2, 1);
    receive(0, 3, 2);
    rx.start(request, 8, 3); // Repeated ADDBA preserves buffered data.
    receive(4095, 9, 4);
    receive(4094, 1, 5);
    receive(4095, 9, 6); // Old duplicate after wrap.
    assert((released == std::vector<uint8_t>{1, 2, 3}));
    receive(4, 4, 10);
    rx.tick(109, deliver);
    assert(released.size() == 3);
    rx.tick(110, deliver);
    assert(released.back() == 4 && released.size() == 4);
    receive(6, 5, 111);
    rx.advance(6, deliver); // BAR
    assert(released.back() == 5);
    receive(8, 6, 112);
    receive(17, 7, 113); // Beyond the current window.
    assert(released.back() == 6);
    rx.flush(deliver); // DELBA
    assert((released == std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7}) && !rx.active());
    request.timeout = 10;
    rx.start(request, 8, 200);
    receive(0, 8, 205);
    rx.tick(214, deliver);
    assert(rx.active() && released.back() == 7);
    rx.tick(215, deliver);
    assert(!rx.active() && released.back() == 8);
    rx.start(request, 8, 220);
    receive(0, 9, 221);
    rx.close(); // Disconnect discards buffered data.
    rx.start(request, 8, 230);
    rx.flush(deliver);
    assert(!rx.active() && released.back() == 8);
}

static void testHtAggregationDescriptor() {
    std::vector<uint8_t> ring(RtwDataTxRing::Count * RtwDataTxRing::DescriptorBytes, 0);
    std::vector<uint8_t> payload(RtwDataTxRing::Count * RtwDataTxRing::SlotBytes, 0);
    const RtwDataTxRing::Buffers buffers{ring.data(), ring.size(), payload.data(), payload.size(), 0x21000000};
    RtwDataTxRing tx;
    MockBeqIO io;
    uint8_t wifi[128] = {};
    wifi[0] = 0x88;
    wifi[1] = 0x01;
    wifi[4] = 0x96;
    assert(tx.stage(buffers, wifi, sizeof(wifi), false, 7, 2, 0x13, 0, 31, 5) ==
           RtwDataTxRing::Result::Submitted);
    assert(tx.publish(io) == RtwDataTxRing::Result::Submitted);
    const uint8_t *descriptor = payload.data();
    assert(get32(descriptor + 4) == (2U << 16));
    assert((get32(descriptor + 8) & (1U << 12)) != 0);
    assert(((get32(descriptor + 8) >> 20) & 7U) == 5);
    assert(((get32(descriptor + 12) >> 17) & 0x1fU) == 31);
    assert(get32(descriptor + 16) == 0x13U);
    assert(tx.pending() == 1);
    assert(tx.stage(buffers, wifi, sizeof(wifi), false, 8, 2, 0x13, 0) == RtwDataTxRing::Result::Submitted);
    wifi[24] = 1;
    assert(tx.stage(buffers, wifi, sizeof(wifi), false, 9, 2, 0x13, 0, 31, 5) ==
           RtwDataTxRing::Result::Submitted);
    assert(tx.publish(io) == RtwDataTxRing::Result::Submitted);
    assert(!get32(payload.data() + RtwDataTxRing::SlotBytes + 8));
    assert(!get32(payload.data() + 2 * RtwDataTxRing::SlotBytes + 8));
}

static void testBatchedOwnership() {
    using Ring = RtwDataTxRing;
    using Result = Ring::Result;
    std::vector<uint8_t> desc(Ring::DescriptorBytes * Ring::Count), payload(Ring::SlotBytes * Ring::Count);
    Ring::Buffers buffers{desc.data(), desc.size(), payload.data(), payload.size(), 0x20000000};
    Ring tx;
    MockBeqIO io;
    uint8_t wifi[32] = {};
    auto add = [&](uint8_t ac) { return tx.stage(buffers, wifi, sizeof(wifi), false, tx.staged(), 2, 0x13, ac); };
    assert(Ring::sourceAC(0) == 1 && Ring::sourceAC(1) == 0 && Ring::sourceAC(2) == 2 && Ring::sourceAC(3) == 3);
    assert(add(Ring::sourceAC(4)) == Result::InvalidBuffer && add(255) == Result::InvalidBuffer);
    assert(tx.publish(io) == Result::InvalidBuffer && !io.publishCalls);
    for (unsigned n = 0; n < 3; ++n) {
        const uint16_t start = tx.writeIndex();
        assert(tx.batchSpace() == Ring::BatchLimit);
        for (unsigned i = 0; i < Ring::Count - 1; ++i) assert(add(i % 4) == Result::Submitted);
        assert(!tx.available() && !tx.batchSpace() && !tx.pending() && tx.staged() == 255);
        assert(add(0) == Result::Full && tx.writeIndex() == start);
        assert(tx.publish(io) == Result::Submitted);
        assert(io.payloadSyncs == n+1 && io.ringSyncs == n+1 && io.publishCalls == n+1);
        assert(tx.pending(0) == 64 && tx.pending(1) == 64 && tx.pending(2) == 64 && tx.pending(3) == 63);
        io.hwAdvanceTo((start + 5) % Ring::Count);
        assert(tx.observe(io.readIndices()) && tx.pending(0) == 62 && tx.pending(1) == 63 && tx.batchSpace() == 5);
        io.hwAdvanceTo(tx.writeIndex());
        assert(tx.observe(io.readIndices()) && !tx.pending());
        for (unsigned ac = 0; ac < 4; ++ac)
            assert(!tx.pending(ac) && tx.issued(ac) == tx.reclaimed(ac) && tx.issued(ac) == (n+1)*(ac == 3 ? 63U : 64U));
    }
    assert(tx.checkProgress(0) && tx.checkProgress(Ring::StallMS * 3));
    const auto before = tx.issuedCount();
    for (unsigned fault = 0; fault < 2; ++fault) {
        assert(add(3) == Result::Submitted && add(1) == Result::Submitted);
        io.failPayloadSync = !fault;
        io.failRingSync = fault;
        assert(tx.publish(io) == (fault ? Result::RingSyncFailure : Result::PayloadSyncFailure));
        assert(!tx.staged() && !tx.pending() && tx.issuedCount() == before && io.publishCalls == 3);
        assert(tx.publish(io) == Result::InvalidBuffer);
    }
    io.failRingSync = false;
    assert(add(2) == Result::Submitted && tx.publish(io) == Result::Submitted);
    assert(tx.pending(2) == 1 && tx.pending() == 1 && !tx.pending(3) && !tx.pending(4));
    assert(tx.checkProgress(30000) && tx.checkProgress(30000 + Ring::StallMS - 1));
    assert(add(1) == Result::Submitted && tx.publish(io) == Result::Submitted);
    io.hwAdvanceTo((tx.writeIndex() + Ring::Count - 1) % Ring::Count);
    assert(tx.observe(io.readIndices()) && tx.checkProgress(30000 + Ring::StallMS));
    auto stuck = tx;
    assert(!stuck.checkProgress(30000 + 2 * Ring::StallMS) && stuck.faulted() && !stuck.available());
    io.hwAdvanceTo((tx.writeIndex() + 1) % Ring::Count);
    assert(!tx.observe(io.readIndices()) && tx.faulted() && !tx.available() && !tx.batchSpace());
}

int main() {
    RtwDataSequence seq;
    seq.commit(false,2); // M2 and M4
    assert(seq.next(false)==2 && seq.next(true)==0);
    seq.commit(true,4095);
    seq.commit(false,1); // GTK acknowledgement while TID 0 has active BA
    assert(seq.next(false)==3 && seq.next(true)==4095 && seq.next(true,1)==0);
    seq.commit(true,2);
    assert(seq.next(true)==1 && seq.next(false)==3);
    testBatchedOwnership();
    testEncapsulation();
    testCcmpData();
    testDecapsulationAndRoundTrip();
    testDataTxRingAndH2C();
    testHtAggregationDescriptor();
    testBlockAckNegotiation();
    testBlockAckRxOrdering();
    printf("Data path unit tests passed.\n");
    return 0;
}
