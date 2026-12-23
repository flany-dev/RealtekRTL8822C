#include "RtwMgmtReport.hpp"
#include <assert.h>
#include <stdio.h>
#include <vector>
#include <string>

using State = RtwManagementProbe::State;
using Kind = RtwMgmtReport::Kind;
using Result = RtwMgmtTx::Result;
static const uint8_t station[] = {0x6a,0x45,0x71,0x8a,0xbf,0xc5};
static uint32_t u32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (i * 8));
}
static RtwProbeRequest::Target target(uint64_t now = 1000) {
    RtwProbeRequest::Target t;
    const uint8_t bssid[] = {0x02,0x11,0x22,0x33,0x44,0x55};
    memcpy(t.bssid, bssid, 6); memcpy(t.ssid, "probe-test", 10);
    t.ssidLength = 10; t.channel = 11; t.rssi = -40; t.seenMS = now;
    return t;
}
static std::vector<uint8_t> rxReport(uint8_t sequence, uint8_t status, bool extended,
                                     unsigned info = 0, unsigned shift = 0) {
    const size_t offset = 24 + info * 8 + shift, bytes = extended ? 12 : 9;
    std::vector<uint8_t> slot(offset + bytes, 0);
    put32(slot.data(), uint32_t(bytes) | (info << 16) | (shift << 24));
    put32(slot.data() + 8, 1U << 28);
    uint8_t *p = slot.data() + offset;
    p[0] = extended ? 0xff : 0x03; p[1] = 0x99; // Envelope sequence is unrelated.
    if (extended) { p[2] = 0x0f; p[10] = sequence | 3; p[11] = status; }
    else { p[8] = sequence | 1; p[2] = status; }
    return slot;
}
static RtwMgmtReport report(uint8_t sequence, uint8_t status = 0, bool extended = true) {
    const auto bytes = rxReport(sequence, status, extended);
    return RtwMgmtReport::decode(bytes.data(), bytes.size());
}
struct IO {
    uint32_t indices = 0;
    bool failPayload = false, failRing = false;
    unsigned bells = 0;
    std::string order;
    std::vector<uint8_t> descriptors = std::vector<uint8_t>(128 * 16);
    std::vector<uint8_t> payload = std::vector<uint8_t>(128 * 2048);
    RtwMgmtTx::Buffers buffers() {
        return {descriptors.data(),descriptors.size(),payload.data(),payload.size(),0x100000};
    }
    uint32_t readIndices() { order = "i"; return indices; }
    bool syncPayload() { order += 'p'; return !failPayload; }
    bool syncRing() { order += 'r'; return !failRing; }
    void publishWrite(uint16_t index) {
        assert(order == "ipr"); ++bells; order += 'd';
        indices = (indices & 0xffff0000) | index;
    }
    void consumeAll(RtwMgmtTx &q) { indices = q.writeIndex() * 0x10001U; assert(q.observe(indices)); }
};
static void sendPair(RtwManagementProbe &p, RtwMgmtTx &q, IO &io, uint64_t now) {
    const size_t first = p.beginPair(11, station, now);
    assert(first < RtwManagementProbe::Count);
    for (size_t i = first; i < first + 2; ++i) {
        uint8_t frame[RtwProbeRequest::Capacity];
        const auto &r = p.record(i);
        const size_t bytes = RtwProbeRequest::build(frame,sizeof(frame),station,11,r.unicast ? &p.target() : nullptr);
        assert(bytes);
        RtwMgmtTx::ReportRequest request{r.sequence};
        RtwMgmtTx::Receipt receipt;
        const auto result = q.submit(io.buffers(),frame,bytes,false,io,&request,&receipt);
        p.submitted(i,result,receipt,frame,bytes,now);
        if (result != Result::Submitted) continue;
        assert(receipt.serial == q.issuedCount());
        assert(u32(receipt.descriptor + 8) == (1U << 19));
        assert(u32(receipt.descriptor + 24) == request.sequence);
        assert(bool(u32(receipt.descriptor) & (1U << 24)) == !r.unicast);
        assert(!memcmp(receipt.descriptor,io.payload.data() + receipt.slot * 2048,48));
        uint16_t checksum = 0;
        for (size_t j = 0; j < 48; j += 2)
            checksum ^= uint16_t(receipt.descriptor[j] | (uint16_t(receipt.descriptor[j + 1]) << 8));
        assert(!checksum);
    }
}

static void parser() {
    for (bool ext : {false,true}) for (unsigned info = 0; info < 16; ++info)
        for (unsigned shift = 0; shift < 4; ++shift) for (uint8_t status : {0,0x40,0x80,0xc0}) {
            auto bytes = rxReport(0x24,status,ext,info,shift);
            const auto r = RtwMgmtReport::decode(bytes.data(),bytes.size());
            assert(r.kind == Kind::Report && r.sequence == 0x24 && r.status == status);
            assert(r.format == ext && r.offset == 24 + info * 8 + shift);
            assert(r.length == (ext ? 12 : 9)); // No fictitious FCS subtraction.
            assert(RtwMgmtReport::decode(bytes.data(),bytes.size() - 1).kind == Kind::Malformed);
        }
    for (bool ext : {false,true}) {
        const auto good = rxReport(4,0,ext);
        for (size_t length = 0; length < (ext ? 12U : 9U); ++length) {
            auto bad = good;
            put32(bad.data(),uint32_t(length)); bad.resize(24 + length);
            assert(RtwMgmtReport::decode(bad.data(),bad.size()).kind == Kind::Malformed);
        }
    }
    auto bytes = rxReport(4,0,false);
    for (unsigned error : {1U << 14,1U << 15}) {
        put32(bytes.data(),9 | error);
        assert(RtwMgmtReport::decode(bytes.data(),bytes.size()).kind == Kind::Malformed);
    }
    put32(bytes.data(),9); put32(bytes.data() + 8,0);
    assert(RtwMgmtReport::decode(bytes.data(),bytes.size()).kind == Kind::Data);
    put32(bytes.data() + 8,1U << 28); bytes[24] = 0x09;
    assert(RtwMgmtReport::decode(bytes.data(),bytes.size()).kind == Kind::Other);
    bytes = rxReport(4,0,true); bytes[26] = 0x22;
    assert(RtwMgmtReport::decode(bytes.data(),bytes.size()).kind == Kind::Other);
    assert(RtwMgmtReport::decode(nullptr,24).kind == Kind::Malformed);
    assert(RtwMgmtReport::decode(bytes.data(),12289).kind == Kind::Malformed);
    uint32_t seed = 0x389;
    for (size_t i = 0; i < 20000; ++i) {
        std::vector<uint8_t> fuzz(i % 513);
        for (auto &b : fuzz) { seed = seed * 1664525U + 1013904223U; b = uint8_t(seed >> 24); }
        (void)RtwMgmtReport::decode(fuzz.data(),fuzz.size());
    }
}

static void framesAndTargets() {
    const uint8_t rates[] = {0,1,'x',1,2,0x82,0x84,50,1,0x8c};
    assert(RtwProbeRequest::supports6Mbps(rates,sizeof(rates)));
    assert(!RtwProbeRequest::supports6Mbps(rates,sizeof(rates) - 1));
    assert(!RtwProbeRequest::supports6Mbps(rates,7));
    assert(!RtwProbeRequest::supports6Mbps(nullptr,9));
    uint8_t frame[97]; auto t = target();
    for (uint8_t ch : {1,6,11,36,40,44,48,149}) {
        t.channel = ch;
        for (bool directed : {false,true}) {
            memset(frame,0xa5,sizeof(frame));
            const size_t bytes = RtwProbeRequest::build(frame,96,station,ch,directed ? &t : nullptr);
            assert(bytes == size_t(36 + (ch <= 14 ? 3 : 0) + (directed ? 10 : 0)));
            assert(frame[bytes] == 0xa5 && frame[0] == 0x40 && frame[1] == 0);
            assert(!memcmp(frame + 10,station,6));
            assert(frame[25] == (directed ? 10 : 0));
            if (directed) {
                assert(!memcmp(frame + 4,t.bssid,6) && !memcmp(frame + 16,t.bssid,6));
                assert(!memcmp(frame + 26,t.ssid,10));
            } else for (unsigned j = 0; j < 6; ++j) assert(frame[4 + j] == 0xff && frame[16 + j] == 0xff);
            memset(frame,0xa5,sizeof(frame));
            assert(!RtwProbeRequest::build(frame,bytes - 1,station,ch,directed ? &t : nullptr));
            for (auto b : frame) assert(b == 0xa5);
        }
    }
    t = target(); t.ssidLength = 32;
    assert(RtwProbeRequest::build(frame,96,station,11,&t) == 71);
    t.ssidLength = 33; assert(!RtwProbeRequest::build(frame,96,station,11,&t));
    t = target(); t.bssid[0] |= 1; assert(!RtwProbeRequest::build(frame,96,station,11,&t));
    t = target(); assert(!RtwProbeRequest::build(frame,96,station,52,&t));
    RtwManagementProbe p;
    assert(p.beginPair(11,station,1000) == p.Count);
    t.rssi = -71; p.consider(t); assert(!p.target().ssidLength);
    t.rssi = -40; p.consider(t);
    assert(p.beginPair(6,station,1000) == p.Count);
    assert(p.beginPair(11,station,999) == p.Count);
    assert(p.beginPair(11,station,31001) == p.Count);
    assert(p.beginPair(11,station,31000) == 0);
    t.bssid[5]++; t.rssi = -20; p.consider(t);
    assert(p.target().bssid[5] == 0x55); // Target stays fixed across pairs.
}

static void lifetime() {
    RtwManagementProbe p; RtwMgmtTx q; IO io; p.consider(target());
    sendPair(p,q,io,1000);
    assert(p.beginPair(11,station,1001) == p.Count);
    p.receive(report(4),1010);
    assert(p.record(0).state == State::FirmwareSuccess && !p.record(0).reclaimed);
    assert(!p.record(0).reportAfterReclaim);
    io.consumeAll(q); p.poll(1020,q.reclaimedCount(),11,station);
    p.receive(report(8,0,false),1021);
    assert(p.record(1).state == State::FirmwareSuccess && p.record(1).reportAfterReclaim);
    p.receive(report(4,0xc0),1022); // Contradictory duplicate cannot overwrite success.
    p.receive(report(0xfc),1022);
    assert(p.stats().duplicate == 1 && p.stats().unmatched == 1 && p.stats().matched == 2);
    p.response(p.target().bssid,station,11,1030);
    assert(p.record(0).responses == 1 && p.record(1).responses == 1);
    auto wrong = target(); wrong.bssid[5]++;
    p.response(wrong.bssid,station,11,1040); p.response(p.target().bssid,station,6,1040);
    assert(p.record(1).responses == 1);
    // Reuse all ring slots with ordinary, unreported TX. Old records own copies.
    const auto before = p.record(0).receipt;
    for (unsigned i = 0; i < 260; ++i) {
        uint8_t frame[96]; size_t n = RtwProbeRequest::build(frame,96,station,11);
        assert(q.submit(io.buffers(),frame,n,false,io) == Result::Submitted);
        io.consumeAll(q);
    }
    assert(!memcmp(before.descriptor,p.record(0).receipt.descriptor,48));
    sendPair(p,q,io,2000);
    assert(p.record(2).receipt.serial == 263 && p.record(2).sequence == 12);
    p.receive(report(4),2010); // Old software sequence cannot complete this pair.
    assert(p.record(2).state == State::Waiting && p.stats().duplicate == 2);
    p.poll(2499,q.reclaimedCount(),6,station);
    assert(p.record(2).channelChanged && p.record(2).state == State::Waiting);
    p.poll(2500,q.reclaimedCount(),11,station);
    assert(p.record(2).state == State::TimedOut && !p.record(2).reclaimed);
    p.receive(report(12),2501);
    assert(p.record(2).state == State::TimedOut && p.record(2).report.bytes == 12);
    io.consumeAll(q); p.poll(2510,q.reclaimedCount(),11,station);
    assert(p.record(2).reclaimed && p.record(2).state == State::TimedOut);
    sendPair(p,q,io,3000);
    p.receive(report(20,0x40),3010); // Explicit firmware failure, not timeout.
    assert(p.record(4).state == State::FirmwareError && p.record(4).report.status == 0x40);
    uint8_t newMac[6]; memcpy(newMac,station,6); newMac[5]++;
    p.poll(3020,q.reclaimedCount(),11,newMac);
    assert(p.record(5).macChanged);
    p.cancel(); p.receive(report(24),3030);
    assert(p.record(5).state == State::Cancelled && p.stats().late == 2);
    assert(p.beginPair(11,station,4000) == p.Count && p.rounds() == 3);
    auto malformed = report(4); malformed.kind = Kind::Malformed;
    auto other = report(4); other.kind = Kind::Other;
    p.receive(malformed,4000); p.receive(other,4000);
    assert(p.stats().malformed == 1 && p.stats().other == 1);
}

static void failuresAndLimits() {
    for (unsigned failure = 0; failure < 3; ++failure) {
        RtwManagementProbe p; RtwMgmtTx q; IO io; p.consider(target());
        io.failPayload = failure == 0; io.failRing = failure == 1;
        uint8_t frame[96]; const size_t bytes = RtwProbeRequest::build(frame,96,station,11);
        if (failure == 2) for (unsigned i = 0; i < 127; ++i)
            assert(q.submit(io.buffers(),frame,bytes,false,io) == Result::Submitted);
        const unsigned bells = io.bells; const uint64_t issued = q.issuedCount();
        sendPair(p,q,io,1000);
        assert(io.bells == bells && q.issuedCount() == issued);
        assert(p.record(0).state == State::SubmitFailed && !p.record(0).receipt.serial);
        p.receive(report(4),1010); assert(p.stats().unmatched == 1);
    }
    RtwManagementProbe p; RtwMgmtTx q; IO io; p.consider(target());
    for (unsigned pair = 0; pair < 3; ++pair) {
        const uint64_t now = 1000 + pair * 1000;
        sendPair(p,q,io,now); io.consumeAll(q); p.poll(now + 1,q.reclaimedCount(),11,station);
        p.receive(report(uint8_t((pair * 2 + 1) * 4)),now + 2);
        p.receive(report(uint8_t((pair * 2 + 2) * 4)),now + 2);
    }
    assert(p.beginPair(11,station,5000) == p.Count && io.bells == 6 && p.stats().matched == 6);
    uint8_t frame[96]; const size_t bytes = RtwProbeRequest::build(frame,96,station,11);
    for (uint8_t badSeq : {0,1,5,0xff}) {
        RtwMgmtTx::Receipt receipt; receipt.serial = 123;
        const RtwMgmtTx::ReportRequest request{badSeq};
        assert(q.submit(io.buffers(),frame,bytes,false,io,&request,&receipt) == Result::InvalidBuffer);
        assert(!receipt.serial && io.bells == 6);
    }
    RtwMgmtTx::ReportRequest request{4};
    assert(q.submit(io.buffers(),frame,bytes,false,io,&request) == Result::InvalidBuffer);
}

int main() {
    parser(); framesAndTargets(); lifetime(); failuresAndLimits();
    puts("Management reports: both C2H layouts, 512 descriptor cases, 20000 malformed inputs, broadcast/unicast frames, DMA publication failures/full ring, report/reclaim ordering, wrap/late/duplicate/timeout/cancel and six-probe limit passed.");
}
