#include "RtwJoin.hpp"
#include "RtwRxScanCache.hpp"
#include <assert.h>
#include <stdio.h>
#include <algorithm>
#include <array>

static const uint8_t ap[6] = {0x02, 0x31, 0x42, 0x53, 0x64, 0x75};
static const uint8_t local[6] = {0x02, 0x80, 0x81, 0x82, 0x83, 0x84};
static const uint8_t rsn[] = {48, 20, 1, 0, 0, 15, 172, 4, 1, 0,
    0, 15, 172, 4, 1, 0, 0, 15, 172, 2, 0, 0};
using Wire = std::array<uint8_t, RtwJoinRequest::WireBytes>;
static void put16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, uint16_t(v)); put16(p + 2, uint16_t(v >> 16)); }

static Wire wire(bool secure = false) {
    Wire w = {};
    put32(w.data() + 4, 0x78);
    put32(w.data() + 0x10, 1);
    put32(w.data() + 0x14, secure ? 8 : 0);
    put32(w.data() + 0x1c, 3);
    memcpy(w.data() + 0x20, "AP1", 3);
    put32(w.data() + 0x214, 1);
    memcpy(w.data() + 0x21c, ap, 6);
    put16(w.data() + 0x228, 0x1006);
    if (secure) {
        put32(w.data() + 0x44, 32);
        put32(w.data() + 0x48, 6);
        memset(w.data() + 0x50, 0xa5, 32); // Test-only PMK marker, never copied.
        put16(w.data() + 0xd4, sizeof(rsn));
        memcpy(w.data() + 0xd6, rsn, sizeof(rsn));
    }
    return w;
}
static RtwRxScanResult24G720 bss(bool secure = false) {
    RtwRxScanResult24G720 b = {};
    b.metadata.channel = 6;
    b.metadata.chan_sw_spec = 0x1006;
    b.metadata.ssid_len = 3;
    memcpy(b.metadata.ssid, "AP1", 3);
    memcpy(b.metadata.bssid, ap, 6);
    b.metadata.cap_info = secure ? 0x431 : 0x421;
    const uint8_t ies[] = {0, 3, 'A', 'P', '1', 1, 8, 0x82, 0x84, 0x8b,
        0x96, 12, 18, 24, 36, 50, 4, 48, 72, 96, 108};
    memcpy(b.ies, ies, sizeof(ies));
    b.metadata.ie_len = sizeof(ies);
    if (secure) {
        memcpy(b.ies + b.metadata.ie_len, rsn, sizeof(rsn));
        b.metadata.ie_len += sizeof(rsn);
    }
    return b;
}
static RtwJoinPlan plan(bool secure = false) {
    auto w = wire(secure);
    RtwJoinRequest r;
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    RtwJoinPlan p;
    assert(RtwJoinPolicy::prepare(r, 0, bss(secure), p) == RtwJoinResult::Ready);
    return p;
}
static std::array<uint8_t, 64> reply(uint8_t subtype, bool secure = false) {
    std::array<uint8_t, 64> f = {};
    f[0] = subtype;
    memcpy(f.data() + 4, local, 6);
    memcpy(f.data() + 10, ap, 6);
    memcpy(f.data() + 16, ap, 6);
    if (subtype == 0xb0) put16(f.data() + 26, 2);
    if (subtype == 0x10) {
        put16(f.data() + 24, secure ? 0x431 : 0x421);
        put16(f.data() + 28, 0xc123);
        f[30] = 1; f[31] = 2; f[32] = 0x82; f[33] = 0x84;
    }
    return f;
}
static void toAssociated(RtwJoin &j, bool secure = false) {
    assert(j.begin(plan(secure), local, 0));
    auto gen = j.generation();
    assert(j.submitted(gen, true, 1));
    auto a = reply(0xb0);
    assert(j.receive(gen, a.data(), 30, 2));
    assert(j.submitted(gen, true, 3));
    auto s = reply(0x10, secure);
    assert(j.receive(gen, s.data(), 34, 4));
    assert(j.phase() == RtwJoin::Phase::Associated && j.aid() == 0x123);
    assert(!j.dataAllowed());
}

static void decodeTests() {
    bool up = true;
    uint8_t link[16] = {};
    assert(rtwDecodeLinkUp(link, sizeof(link), up) && !up);
    link[6] = 1;
    assert(rtwDecodeLinkUp(link, sizeof(link), up) && up);
    link[7] = 2;
    assert(!rtwDecodeLinkUp(link, sizeof(link), up));
    assert(!rtwDecodeLinkUp(link, 15, up) && !rtwDecodeLinkUp(nullptr, 16, up));
    auto w = wire(true);
    RtwJoinRequest r;
    for (size_t n = 0; n < w.size(); ++n)
        assert(RtwJoinRequest::decode(w.data(), n, r) == RtwJoinResult::InvalidRequest);
    assert(RtwJoinRequest::decode(nullptr, w.size(), r) == RtwJoinResult::InvalidRequest);
    assert(RtwJoinRequest::decode(w.data(), w.size() + 1, r) == RtwJoinResult::InvalidRequest);
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    auto original = r;
    w.fill(0);
    assert(!memcmp(&original, &r, sizeof(r)) && r.ssid[0] == 'A');
    std::array<uint8_t, 32> marker; marker.fill(0xa5);
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&r);
    assert(std::search(p, p + sizeof(r), marker.begin(), marker.end()) == p + sizeof(r));
    for (auto offset : {0x1c, 0x214, 0x44}) {
        w = wire(); put32(w.data() + offset, UINT32_MAX);
        assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::InvalidRequest);
    }
    for (auto offset : {0xd4, 0x2cc}) {
        w = wire(); put16(w.data() + offset, 258);
        assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::InvalidRequest);
    }
    w = wire(); w[0x21c] |= 1;
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::InvalidRequest);
    for (auto spec : {0x1000, 0x9006, 0xd006, 0x10a5, 0xd024 | 0x2000}) {
        w = wire(); put16(w.data() + 0x228, uint16_t(spec));
        assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::InvalidRequest);
    }
    w = wire(); put32(w.data() + 0x214, 10);
    for (unsigned i = 1; i < 10; ++i) memcpy(w.data() + 0x218 + i * 18, w.data() + 0x218, 18);
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready && r.count == 10);
    // Every advertised primary channel has an exact wire representation.
    for (auto ch : kRtwPassiveScanChannels) {
        w = wire(); put16(w.data() + 0x228, uint16_t((ch > 13 ? 0xd000 : 0x1000) | ch));
        assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    }
}
static void policyTests() {
    RtwJoinRequest r;
    auto w = wire();
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    auto b = bss(); RtwJoinPlan p;
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Ready && p.rateCount == 12);
    b.metadata.channel = 1;
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Identity && p.rateCount == 0);
    b = bss(); b.metadata.ssid[1] = 0;
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Identity);
    b = bss(); b.ies[8] = 0xff;
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Rates);
    b.ies[8] = 127; // An unsupported non-basic rate is simply not offered.
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Ready && p.rateCount == 11);
    b = bss(); b.metadata.cap_info |= 0x10;
    assert(RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Security);
    for (uint32_t auth : {1U, 2U, 4U, 0x80U, 0x1000U}) {
        r.authUpper = auth;
        assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::UnsupportedMode);
    }
    w = wire(true); assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Ready);
    // Native 24H350 WPA2 request, including the nonzero context at +0x210.
    put32(w.data() + 0x210, 4);
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready && r.authContext == 4);
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Ready);
    assert(p.security == RtwJoinPlan::Security::WPA2PSK);
    auto open = wire();
    put32(open.data() + 0x210, 4);
    RtwJoinRequest invalid;
    assert(RtwJoinRequest::decode(open.data(), open.size(), invalid) == RtwJoinResult::Ready);
    assert(RtwJoinPolicy::prepare(invalid, 0, bss(), p) == RtwJoinResult::UnsupportedMode);
    for (uint32_t context : {1U, 2U, 5U, 0x104U}) {
        invalid = r;
        invalid.authContext = context;
        assert(RtwJoinPolicy::prepare(invalid, 0, bss(true), p) == RtwJoinResult::UnsupportedMode);
    }
    r.rsn[20] = 0x40; // MFPR cannot be implemented by this engine.
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Security);
    r.rsn[20] = 0x80; // The station must not advertise PMF capability either.
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Security);
    r.rsn[20] = 0; r.keyCipher = 10;
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Security);
    r.keyCipher = 6; r.rsn[19] = 8; // SAE is not PSK.
    assert(RtwJoinPolicy::prepare(r, 0, bss(true), p) == RtwJoinResult::Security);
    for (size_t n = 0; n < sizeof(rsn); ++n) {
        auto ie = std::array<uint8_t, sizeof(rsn)>(); memcpy(ie.data(), rsn, sizeof(rsn));
        if (n >= 2) ie[1] = uint8_t(n - 2);
        // The 20-byte form validly omits capabilities; all other truncations fail.
        assert(RtwJoinPolicy::rsnCCMPPSK(ie.data(), n, true) == (n == 20));
    }
    auto cache = new RtwRxScanCache;
    b = bss(); cache->insert(b, 1000);
    RtwRxScanResult24G720 copy = {};
    assert(!cache->copyCandidate(ap, 999, copy));
    assert(cache->copyCandidate(ap, 31000, copy));
    assert(!cache->copyCandidate(ap, 31001, copy));
    b.metadata.channel = 1; cache->insert(b, 2000);
    assert(copy.metadata.channel == 6); // The selected plan owns its bytes.
    assert(!cache->copyCandidate(local, 2000, copy));
    delete cache;
}
static void frameTests() {
    auto invalid = plan(); invalid.rates[0] = 0xff;
    RtwJoin rejected;
    assert(!rejected.begin(invalid, local, 0));
    RtwJoin j; auto p = plan(true);
    assert(j.begin(p, local, 0));
    std::array<uint8_t, RtwJoin::FrameBytes> tx;
    auto gen = j.generation();
    assert(j.frame(gen, tx.data(), tx.size() - 1) == 0);
    assert(j.frame(gen, tx.data(), tx.size()) == 30 && tx[0] == 0xb0 && tx[26] == 1);
    assert(!memcmp(tx.data() + 4, ap, 6) && !memcmp(tx.data() + 10, local, 6));
    const auto sequence = RtwJoinRequest::u16(tx.data() + 22);
    assert(j.submitted(gen, true, 1));
    j.tick(gen, 351);
    assert(j.frame(gen, tx.data(), tx.size()) == 30 && (tx[1] & 8));
    assert(RtwJoinRequest::u16(tx.data() + 22) == sequence);
    assert(j.submitted(gen, true, 352));
    auto auth = reply(0xb0);
    assert(j.receive(gen, auth.data(), 30, 353));
    const size_t n = j.frame(gen, tx.data(), tx.size());
    assert(n == 28 + 5 + 10 + 6 + sizeof(rsn) && tx[0] == 0 && !(tx[1] & 8));
    assert(RtwJoinRequest::u16(tx.data() + 22) != sequence);
    assert(RtwJoinRequest::u16(tx.data() + 24) == 0x431);
    assert(!memcmp(tx.data() + n - sizeof(rsn), rsn, sizeof(rsn)));
    p.ssid[0] = 'X'; // Later changes to a caller plan cannot modify transmitted SSID.
    assert(tx[30] == 'A');
}
static void stateTests() {
    RtwJoin j; toAssociated(j);
    auto gen = j.generation();
    assert(!j.authorize(gen, 5, true, false, false, false, false));
    assert(!j.authorize(gen, 5, false, true, false, false, false));
    assert(j.authorize(gen, 5, true, true, false, false, false));
    assert(j.dataAllowed() && j.ownsRadio());
    auto deauth = reply(0xc0); put16(deauth.data() + 24, 3);
    assert(j.receive(gen, deauth.data(), 26, 100000));
    assert(!j.dataAllowed() && !j.ownsRadio() && j.failure() == RtwJoin::Failure::PeerLeft);
    toAssociated(j, true); gen = j.generation();
    for (unsigned flags = 0; flags < 31; ++flags)
        assert(!j.authorize(gen, 5, flags & 1, flags & 2, flags & 4, flags & 8, flags & 16));
    assert(j.authorize(gen, 5, true, true, true, true, true));
    j.cancel();
    assert(!j.dataAllowed() && !j.ownsRadio() && j.generation() != gen);
    assert(!j.submitted(gen, true, 6));
    assert(!j.receive(gen, deauth.data(), 26, 7));
    toAssociated(j, true); gen = j.generation();
    j.tick(gen, 10004);
    assert(j.failure() == RtwJoin::Failure::Timeout && !j.ownsRadio());
    assert(j.begin(plan(), local, 0)); gen = j.generation();
    uint64_t now = 1;
    for (unsigned i = 0; i < RtwJoin::MaxAttempts; ++i) {
        assert(j.submitted(gen, true, now));
        now += RtwJoin::ResponseMS;
        j.tick(gen, now);
        ++now;
    }
    assert(j.failure() == RtwJoin::Failure::Timeout && !j.ownsRadio());
    assert(j.begin(plan(), local, 0)); gen = j.generation();
    assert(j.submitted(gen, false, 1));
    assert(j.failure() == RtwJoin::Failure::Transport);
    assert(j.begin(plan(), local, 0)); gen = j.generation();
    j.tick(gen, RtwJoin::ResponseMS);
    assert(j.failure() == RtwJoin::Failure::Timeout);
}
static void rxRejectionTests() {
    RtwJoin j; assert(j.begin(plan(), local, 0)); auto gen = j.generation();
    assert(j.submitted(gen, true, 1));
    const auto auth = reply(0xb0);
    for (size_t n = 0; n < 30; ++n) assert(!j.receive(gen, auth.data(), n, 2));
    for (size_t offset : {size_t(4), size_t(10), size_t(16), size_t(24), size_t(26)}) {
        auto f = auth; f[offset] ^= 2;
        assert(!j.receive(gen, f.data(), 30, 2));
    }
    for (uint8_t flags : {uint8_t(1), uint8_t(2), uint8_t(4), uint8_t(64), uint8_t(128)}) {
        auto f = auth; f[1] |= flags;
        assert(!j.receive(gen, f.data(), 30, 2));
    }
    auto a = auth; a[22] = 1;
    assert(!j.receive(gen, a.data(), 30, 2));
    a = auth; put16(a.data() + 28, 13);
    assert(j.receive(gen, a.data(), 30, 2) && j.failure() == RtwJoin::Failure::AuthRejected);
    assert(j.begin(plan(), local, 0)); gen = j.generation();
    assert(j.submitted(gen, true, 1));
    assert(j.receive(gen, auth.data(), 30, 2));
    assert(!j.receive(gen, auth.data(), 30, 2)); // Duplicate must not advance again.
    assert(j.submitted(gen, true, 3));
    const auto assoc = reply(0x10);
    for (uint16_t aid : {uint16_t(0), uint16_t(0xc000), uint16_t(0x123), uint16_t(0xc7d8)}) {
        auto f = assoc; put16(f.data() + 28, aid);
        assert(!j.receive(gen, f.data(), 34, 4));
    }
    auto f = assoc; f[32] = 0xff;
    assert(!j.receive(gen, f.data(), 34, 4));
    f = assoc; f[31] = 3;
    assert(!j.receive(gen, f.data(), 34, 4));
    assert(!j.receive(gen, assoc.data(), 30, 4));
    f = assoc; put16(f.data() + 26, 17);
    assert(j.receive(gen, f.data(), 30, 4) && j.failure() == RtwJoin::Failure::AssocRejected);
    assert(j.begin(plan(), local, 0)); const auto stale = gen; gen = j.generation();
    assert(j.submitted(gen, true, 1));
    assert(!j.receive(stale, auth.data(), 30, 2));
    j.tick(stale, 1000); assert(j.phase() == RtwJoin::Phase::AuthWait);
    assert(!j.receive(gen, auth.data(), 30, 351)); // An expired attempt cannot advance.
    assert(j.phase() == RtwJoin::Phase::AuthTx);
}
static void mutationTests() {
    uint32_t seed = 0x376;
    for (unsigned pass = 0; pass < 16000; ++pass) {
        auto w = wire(pass & 1);
        seed = seed * 1664525U + 1013904223U;
        const size_t at = seed % w.size();
        w[at] ^= uint8_t((seed >> 24) | 1);
        RtwJoinRequest r; RtwJoinPlan p;
        if (RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready) {
            auto b = bss(pass & 1);
            if (RtwJoinPolicy::prepare(r, 0, b, p) == RtwJoinResult::Ready) {
                RtwJoin j; assert(j.begin(p, local, 0));
                assert(!j.dataAllowed());
            }
        }
        auto b = bss(pass & 1);
        b.ies[at % b.metadata.ie_len] ^= uint8_t((seed >> 24) | 1);
        auto clean = wire(pass & 1);
        assert(RtwJoinRequest::decode(clean.data(), clean.size(), r) == RtwJoinResult::Ready);
        (void)RtwJoinPolicy::prepare(r, 0, b, p);
        assert(!RtwJoinPolicy::rsnCCMPPSK(w.data(), w.size(), true));
    }
}
static void wideTests() {
    using namespace RtwJoinPolicy;
    using namespace RtwStationPolicy;
    assert(RtwWmmParameters::regional(0xffff0000,0,true)==0x00bba42b);
    assert(RtwWmmParameters::regional(0xffff0000,3,true)==0x003e3222);
    assert(RtwWmmParameters::regional(0x005e4322,2,true)==0x005e4322);
    assert(RtwWmmParameters::regional(0xffff0000,0,false)==0xffff0000);
    const auto ru = code('R','U'), us = code('U','S');
    assert(vhtRates(0xfffa,0xfffe,2) == 0x003ff000);
    assert(vhtRates(0xfffa,0xfffa,0) == 0x7fdff000);
    assert(vhtRates(0xfffa,0xffff,2) == 0);
    for (unsigned primary : {36,40,44,48,149,153,157,161}) {
        const uint8_t ch = primary, center = ch < 100 ? 42 : 155;
        const uint8_t index = ch+6 == center ? 4 : ch+2 == center ? 2 : ch == center+2 ? 1 : 3;
        auto beacon = bss();
        auto w = wire(false);
        beacon.metadata.channel = ch;
        put16(w.data()+0x228,0xd000|ch);
        RtwJoinRequest request;
        assert(RtwJoinRequest::decode(w.data(),w.size(),request)==RtwJoinResult::Ready);
        const uint8_t rates[] = {1,8,0x8c,18,0x98,36,0xb0,72,96,108};
        memcpy(beacon.ies+5,rates,sizeof(rates));
        beacon.metadata.ie_len = 15;
        auto append = [&](const uint8_t *ie) {
            memcpy(beacon.ies+beacon.metadata.ie_len,ie,ie[1]+2);
            beacon.metadata.ie_len += ie[1]+2;
        };
        uint8_t ht[28]; htCapability(ht,true); append(ht);
        const uint8_t htOp[24] = {61,22,ch,uint8_t(index == 4 || index == 1 ? 5 : 7)};
        const uint8_t vhtOp[] = {192,5,1,center,0,0xff,0xff};
        const uint8_t wmm[] = {221,7,0,0x50,0xf2,2,0,1,0};
        append(htOp); append(StationVhtIE); append(vhtOp); append(wmm);
        const uint8_t country[] = {7,6,'D','B',' ',uint8_t(ch<100 ? 36 : 149),4,20};
        append(country);
        RtwJoinPlan plan;
        assert(prepare(request,0,beacon,plan)==RtwJoinResult::Ready && plan.width.bw==2 && plan.vht);
        RtwTxPower::Efuse board = {};
        for (auto &path : board.path) for (auto &v : path.base) v=80;
        const auto localCountry = ch<100 ? ru : us;
        assert(constrain(plan,board,localCountry,beacon.ies,beacon.metadata.ie_len));
        assert(plan.width.center==center && plan.width.index==index && plan.width.bw==2);
        RtwChannel20 config;
        assert(RtwChannel20::make(center,1,2,index,config));
        assert(config.rfBits == ((center==42 ? 0x11100U : 0x51100U)|center));
        assert(plan.width.dataSC() == (index | (index==4 || index==2 ? 0xa0 : 0x90)));
        RtwJoin j;
        assert(j.begin(plan,local,0));
        auto gen = j.generation();
        assert(j.submitted(gen,true,1) && j.receive(gen,reply(0xb0).data(),30,2));
        uint8_t frame[RtwJoin::FrameBytes];
        auto n = j.frame(gen,frame,sizeof(frame));
        assert(std::search(frame,frame+n,StationVhtIE,StationVhtIE+14) != frame+n);
        assert(j.submitted(gen,true,3));
        memcpy(frame,reply(0x10).data(),30);
        memcpy(frame+30,beacon.ies+5,beacon.metadata.ie_len-5);
        // The peer may narrow the operation or limit NSS in its response.
        auto narrower = j;
        auto single = j;
        auto malformed = j;
        const auto responseBytes = 25+beacon.metadata.ie_len;
        auto *htResponse = frame + 30 + sizeof(rates);
        auto *vhtResponse = htResponse + sizeof(ht) + sizeof(htOp);
        auto *operation = vhtResponse + sizeof(StationVhtIE);
        operation[2] = 0;
        assert(narrower.receive(gen,frame,responseBytes,4) && narrower.width().bw == 1);
        operation[2] = 1;
        vhtResponse[6] = 0xfe;
        assert(single.receive(gen,frame,responseBytes,4) && single.vhtMask() == 0x003ff000);
        vhtResponse[6] = 0xfa;
        htResponse[2] &= ~2U;
        assert(malformed.receive(gen,frame,responseBytes,4) && malformed.width().bw == 0 &&
               malformed.vhtMask() == 0x7fdff000);
        htResponse[2] |= 2;
        assert(j.receive(gen,frame,responseBytes,4));
        assert(j.htNegotiated() && j.shortGI() && j.width().bw==2 && j.vhtMask()==0xfffff000);
        board.path[0].wide=255;
        assert(constrain(plan,board,localCountry,beacon.ies,beacon.metadata.ie_len) && plan.width.bw==1);
        assert(plan.width.valid(ch) && !plan.vht);
        beacon.ies[beacon.metadata.ie_len-3]=ch;
        beacon.ies[beacon.metadata.ie_len-2]=1;
        assert(constrain(plan,board,localCountry,beacon.ies,beacon.metadata.ie_len) && !plan.width.bw);
    }
}
static void htNegotiationTests() {
    auto bHt = bss(false);
    const uint8_t apHtCap[] = {
        45, 26,
        0xef, 0x11, // HT Cap Info (with SGI20 bit 5)
        0x17,       // A-MPDU params
        0xff, 0x0f, // RX MCS0=0xff, MCS1=0x0f
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    const uint8_t apWmm[] = {
        221, 24, 0x00, 0x50, 0xf2, 0x02, 0x01, 0x01, 0x00, 0x00,
        0x62, 0x32, 47, 0, 0x03, 0xa4, 0, 0,
        0x27, 0xa4, 0, 0, 0x42, 0x43, 94, 0
    };
    memcpy(bHt.ies + bHt.metadata.ie_len, apHtCap, sizeof(apHtCap));
    bHt.metadata.ie_len += sizeof(apHtCap);
    memcpy(bHt.ies + bHt.metadata.ie_len, apWmm, sizeof(apWmm));
    bHt.metadata.ie_len += sizeof(apWmm);

    auto w = wire(false);
    RtwJoinRequest r;
    assert(RtwJoinRequest::decode(w.data(), w.size(), r) == RtwJoinResult::Ready);
    RtwJoinPlan p;
    assert(RtwJoinPolicy::prepare(r, 0, bHt, p) == RtwJoinResult::Ready);
    auto wide = bHt;
    const uint8_t htOp[24] = {61,22,6,5};
    memcpy(wide.ies + wide.metadata.ie_len,htOp,sizeof(htOp));
    wide.metadata.ie_len += sizeof(htOp);
    RtwJoinPlan widePlan;
    assert(RtwJoinPolicy::prepare(r,0,wide,widePlan) == RtwJoinResult::Ready);
    assert(!widePlan.vht && widePlan.width.bw == 1 && widePlan.width.center == 8);
    auto intolerant = wide;
    intolerant.ies[bHt.metadata.ie_len-sizeof(apWmm)-sizeof(apHtCap)+3] |= 0x40;
    assert(RtwJoinPolicy::prepare(r,0,intolerant,widePlan)==RtwJoinResult::Ready && !widePlan.width.bw);
    assert(p.htSupported && p.apHtMcs0 == 0xff && p.apHtMcs1 == 0x0f);

    RtwJoin j;
    assert(j.begin(p, local, 0));
    const auto gen = j.generation();
    assert(j.submitted(gen, true, 1));
    auto a = reply(0xb0);
    assert(j.receive(gen, a.data(), 30, 2));

    std::array<uint8_t, RtwJoin::FrameBytes> tx;
    const size_t n = j.frame(gen, tx.data(), tx.size());
    assert(n == 28 + 5 + 10 + 6 + 3 + 28 + 9);

    // HT20 can use both receive chains. No 40 MHz/MCS32 or 300 Mb/s claim.
    bool sawQos = false, sawHt = false, sawWmm = false;
    for (size_t pos = 28; pos + 2 <= n;) {
        const uint8_t tag = tx[pos], len = tx[pos + 1];
        assert(pos + 2 + len <= n);
        if (tag == 46 && len == 1) sawQos = true;
        if (tag == 45 && len == 26 && RtwJoinRequest::u16(&tx[pos + 2]) == 0x002c &&
            tx[pos + 5] == 0xff && tx[pos + 6] == 0xff && tx[pos + 9] == 0 &&
            RtwJoinRequest::u16(&tx[pos + 15]) == 144) sawHt = true;
        if (tag == 221 && len == 7 && !memcmp(&tx[pos + 2], "\x00\x50\xf2\x02\x00\x01\x00", 7))
            sawWmm = true;
        pos += size_t(len) + 2;
    }
    assert(sawQos && sawHt && sawWmm);
    assert(j.submitted(gen, true, 3));

    // AssocResp WITH HT + WMM negotiates 2x2 HT20 + SGI20.
    std::array<uint8_t, 128> resp = {};
    auto baseResp = reply(0x10, false);
    memcpy(resp.data(), baseResp.data(), 34);
    size_t rlen = 34;
    memcpy(resp.data() + rlen, apHtCap, sizeof(apHtCap));
    resp[rlen + 4] = 0x17; // AP can advertise a different A-MPDU capability at association.
    rlen += sizeof(apHtCap);
    memcpy(resp.data() + rlen, apWmm, sizeof(apWmm)); rlen += sizeof(apWmm);
    assert(j.receive(gen, resp.data(), rlen, 4));
    assert(j.phase() == RtwJoin::Phase::Associated);
    assert(j.htNegotiated() && j.htMcs0() == 0xff && j.htMcs1() == 0x0f && j.shortGI());
    assert(j.htAmpduParams() == 0x17);
    const auto edca = RtwWmmParameters::decode(apWmm + 2, 24, 11, 0x400);
    assert(edca.slotUS == 9 && edca.ac[0] == 0xa425 && edca.ac[3] == 0x002f321c);
    const auto &negotiated = j.wmm();
    assert(negotiated.slotUS && (negotiated.ac[2] >> 16) == 94);
    uint8_t duplicate[24]; memcpy(duplicate, apWmm + 2, sizeof(duplicate));
    duplicate[8] = duplicate[12];
    assert(!RtwWmmParameters::decode(duplicate, 24, 11, 0x400).slotUS);
    assert(!RtwWmmParameters::isWmm(apWmm + 2, 7)); // truncated parameter IE

    // AssocResp WITHOUT WMM cleanly downgrades to legacy.
    RtwJoin jDowngrade;
    assert(jDowngrade.begin(p, local, 0));
    const auto g2 = jDowngrade.generation();
    assert(jDowngrade.submitted(g2, true, 1));
    assert(jDowngrade.receive(g2, a.data(), 30, 2));
    assert(jDowngrade.submitted(g2, true, 3));
    rlen = 34;
    memcpy(resp.data() + rlen, apHtCap, sizeof(apHtCap)); rlen += sizeof(apHtCap);
    assert(jDowngrade.receive(g2, resp.data(), rlen, 4));
    assert(jDowngrade.phase() == RtwJoin::Phase::Associated && !jDowngrade.htNegotiated());
}
int main() {
    decodeTests(); policyTests(); frameTests(); stateTests(); rxRejectionTests(); mutationTests();
    wideTests(); htNegotiationTests();
    puts("Join tests passed including HT/VHT, WMM, lifecycle, RX rejection and 16000 mutations");
}
