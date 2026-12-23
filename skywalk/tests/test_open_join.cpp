#include "RtwOpenJoin.hpp"
#include "RtwStationPolicy.hpp"
#include "RtwJoinCompletion24G720.hpp"
#include <assert.h>
#include <stdio.h>
#include <array>
#include <vector>
#include <zlib.h>

static const uint8_t ap[6] = {2, 3, 4, 5, 6, 7}, station[6] = {2, 8, 9, 10, 11, 12};
static void put16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, uint16_t(v)); put16(p + 2, uint16_t(v >> 16)); }
using Stage = RtwOpenJoin::Stage;
using Outcome = RtwOpenJoin::Outcome;
static RtwJoinPlan plan(uint8_t channel = 11) {
    RtwJoinPlan p;
    memcpy(p.bssid, ap, 6); memcpy(p.ssid, "RtwNet", 6);
    p.ssidLength = 6; p.channel = channel; p.capabilities = 0x421;
    const uint8_t two[] = {0x82,0x84,0x8b,0x96,12,18,24,36,48,72,96,108};
    const uint8_t five[] = {0x8c,18,0x98,36,0xb0,72,96,108};
    p.rateCount = channel > 13 ? sizeof(five) : sizeof(two);
    memcpy(p.rates, channel > 13 ? five : two, p.rateCount);
    return p;
}
struct IO {
    RtwMgmtTx queue;
    std::vector<uint8_t> ring = std::vector<uint8_t>(128*16);
    std::vector<uint8_t> payload = std::vector<uint8_t>(128*2048);
    uint32_t indices = 0;
    unsigned tunes = 0, submits = 0, failTune = 0, failSubmit = 0;
    bool corruptReceipt = false;
    uint8_t channel = 6;
    std::vector<std::vector<uint8_t>> frames;
    uint32_t readIndices() { return indices; }
    bool syncPayload() { return submits != failSubmit; }
    bool syncRing() { return true; }
    void publishWrite(uint16_t next) { indices = (indices & 0xffff0000) | next; }
    uint64_t reclaimed() { return queue.reclaimedCount(); }
    uint16_t pending() { return queue.pending(); }
    void consume() { indices = (indices & 0xffff) | ((indices & 0xffff) << 16); assert(queue.observe(indices)); }
    bool tune(uint8_t next) {
        assert(!pending());
        if (++tunes == failTune) return false;
        channel = next; return true;
    }
    RtwMgmtTx::Result submit(const uint8_t *frame, size_t bytes, bool band5,
                             const RtwMgmtTx::ReportRequest &report, RtwMgmtTx::Receipt &receipt,
                             const RtwMgmtTx::FramePolicy &policy) {
        ++submits;
        RtwMgmtTx::Buffers b{ring.data(),ring.size(),payload.data(),payload.size(),0x100000};
        const auto result = queue.submit(b,frame,bytes,band5,*this,&report,&receipt,&policy);
        if (result == RtwMgmtTx::Result::Submitted) {
            frames.emplace_back(frame,frame+bytes);
            const auto *d = receipt.descriptor;
            assert(!(RtwJoinRequest::u32(d) & (1U<<24))); // Unicast.
            assert(RtwJoinRequest::u32(d+8) & (1U<<19));
            assert(RtwJoinRequest::u32(d+16) == policy.rate);
            assert(RtwJoinRequest::u32(d+32) == 0); // No HW sequence replacement.
            assert((RtwJoinRequest::u32(d+36)>>12) == (RtwJoinRequest::u16(frame+22)>>4));
            uint16_t checksum = 0;
            for (size_t i=0; i<48; i+=2) checksum ^= RtwJoinRequest::u16(d+i);
            assert(checksum == 0);
            if (corruptReceipt) receipt.sequence ^= 4;
        }
        return result;
    }
};
// Country IE with a global operating-class extension and synthetic station and AP identity.
static void countryAdmission() {
    RtwJoinRequest request = {};
    request.count = 1;
    request.authLower = 1;
    request.ssidLength = 3;
    memcpy(request.ssid, "AP1", 3);
    memcpy(request.candidates[0].bssid, ap, 6);
    request.candidates[0].chanspec = 0x100b;
    RtwRxScanResult24G720 bss = {};
    bss.metadata.channel = 11;
    bss.metadata.ssid_len = 3;
    bss.metadata.cap_info = 0x421;
    memcpy(bss.metadata.ssid, request.ssid, 3);
    memcpy(bss.metadata.bssid, ap, 6);
    const uint8_t ies[] = {0,3,'A','P','1',1,4,0x82,0x84,0x8b,0x96,3,1,11,7,6,'R','U',4,1,13,23};
    memcpy(bss.ies, ies, sizeof(ies));
    bss.metadata.ie_len = sizeof(ies);
    RtwJoinPlan selected;
    assert(RtwJoinPolicy::prepare(request, 0, bss, selected) == RtwJoinResult::Ready);
    assert(RtwStationPolicy::admitsBSS(bss.ies, bss.metadata.ie_len, selected.channel, 0));
    IO io;
    RtwOpenJoin join;
    assert(join.begin(selected, station, io.channel, 0));
    join.step(io, 1, true);
    assert(io.channel == 11 && io.submits == 1 && io.frames.front()[0] == 0xb0);
    assert(join.airPhase() == RtwJoin::Phase::AuthWait && !join.connected());
    RtwJoinStorage storage;
    storage.transaction = join;
    storage.deliveryFault = true;
    storage.candidate = bss;
    storage.pendingCandidate = bss;
    assert(!storage.restartAfterFirmwareLoad());
    for (int i = 0; i < 15; ++i) {
        const auto generation = storage.transaction.generation();
        storage.stop();
        // A failed firmware reload leaves tokens and the stopped flag intact.
        assert(storage.transaction.reports().used() == 1 && storage.transaction.stopped());
        assert(!storage.transaction.begin(selected, station, 6, 0));
        assert(storage.restartAfterFirmwareLoad() && !storage.restartAfterFirmwareLoad());
        assert(!storage.stopped && !storage.deliveryFault && !storage.transaction.reports().used());
        assert(!storage.candidate.metadata.ie_len && !storage.pendingCandidate.metadata.ie_len);
        IO next;
        assert(storage.transaction.begin(selected, station, 6, 0));
        assert(storage.transaction.generation() == generation + 1);
        storage.transaction.step(next, 1, true);
        assert(next.submits == 1 && next.frames.front()[0] == 0xb0);
    }
    bss.metadata.cap_info |= 0x10;
    assert(RtwJoinPolicy::prepare(request, 0, bss, selected) == RtwJoinResult::Security);
}
static void report(RtwOpenJoin &j, uint64_t now, uint8_t status = 0, size_t index = RtwMgmtTransaction::None) {
    if (index == RtwMgmtTransaction::None) index = j.lastRecord();
    const auto &r = j.reports().record(index);
    uint8_t slot[40] = {};
    put32(slot, 16); put32(slot+8, 1U<<28);
    slot[24]=0xff; slot[26]=0x0f; slot[34]=r.receipt.sequence; slot[35]=status;
    j.report(RtwMgmtReport::decode(slot,sizeof(slot)), now);
}
static std::vector<uint8_t> response(uint8_t subtype, uint16_t status = 0, uint8_t channel = 11) {
    const size_t n = subtype==0x10 ? 38 : subtype==0xb0 ? 34 : 30;
    std::vector<uint8_t> slot(24+8+n);
    put32(slot.data(), uint32_t(n) | (1U<<16) | (1U<<26));
    slot[24]=1; slot[25]=60; slot[26]=58; slot[30]=channel; // PHY page 1 channel.
    uint8_t *f=slot.data()+32;
    f[0]=subtype;
    memcpy(f+4,station,6); memcpy(f+10,ap,6); memcpy(f+16,ap,6);
    put16(f+22,0x1230);
    if(subtype==0xb0) { put16(f+26,2); put16(f+28,status); }
    else if(subtype==0x10) {
        put16(f+24,0x421); put16(f+26,status); put16(f+28,0xc123);
        f[30]=1; f[31]=2; f[32]=channel>13?0x8c:0x82; f[33]=channel>13?0x98:0x84;
    } else put16(f+24,status);
    put32(f+n-4, uint32_t(crc32(0,f,uInt(n-4))));
    return slot;
}
static void receive(RtwOpenJoin &j, uint8_t subtype, uint64_t now, uint16_t status=0, uint8_t channel=11) {
    auto slot=response(subtype,status,channel); j.receiveSlot(slot.data(),slot.size(),channel,now);
}
static void start(RtwOpenJoin &j, IO &io, uint64_t now=0, uint8_t channel=11) {
    assert(j.begin(plan(channel),station,io.channel,now));
    assert(j.ownsRadio() && j.stage()==Stage::Drain && io.submits==io.frames.size());
    j.step(io,now+1,true);
    assert(j.stage()==Stage::Exchange && j.airPhase()==RtwJoin::Phase::AuthWait);
}
static void finishDeparture(RtwOpenJoin &j,IO &io,uint64_t now,Outcome expected) {
    assert(j.stage()==Stage::Departure && io.frames.back()[0]==0xc0);
    assert(RtwJoinRequest::u16(io.frames.back().data()+24)==3);
    report(j,now);io.consume();j.step(io,now+1,true);
    RtwOpenJoin::Completion c;
    assert(j.takeCompletion(c) && c.outcome==expected);
    assert(!j.takeCompletion(c) && !j.active() && !j.ownsRadio() && !j.radioFault());
    assert(io.channel==6);
}
static void success(unsigned ordering,uint8_t channel) {
    RtwOpenJoin j;IO io;start(j,io,0,channel);
    if(ordering&1) {receive(j,0xb0,2,0,channel);j.step(io,3,true);assert(io.submits==1);}
    if(ordering&2) {report(j,4);j.step(io,5,true);assert(io.submits==1);io.consume();}
    else {io.consume();j.step(io,4,true);assert(io.submits==1);report(j,5);}
    if(!(ordering&1))receive(j,0xb0,6,0,channel);
    j.step(io,7,true);assert(io.submits==2 && io.frames.back()[0]==0);
    const auto assoc=io.frames.back();
    assert(assoc[28]==0 && assoc[29]==6 && !memcmp(assoc.data()+30,"RtwNet",6));
    assert(j.authObserved() && j.authStatus()==0);
    receive(j,0x10,8,0,channel);j.step(io,9,true);assert(io.submits==2 && j.aid()==0x123);
    report(j,10);io.consume();j.step(io,11,true);
    assert(j.stage()==Stage::NativeHandoff && j.assocObserved() && j.assocStatus()==0);
    RtwOpenJoin::Handoff h;
    assert(j.takeHandoff(h) && h.generation==j.generation() && h.generation>0);
    assert(!j.takeHandoff(h));
    assert(h.aid==0x123 && h.authStatus==0 && h.assocStatus==0 && !memcmp(h.bssid,ap,6));
    // This experiment has no native peer/data ownership.  A stale generation
    // must not be able to release the current radio transaction.
    assert(!j.finishHandoff(h.generation + 1, false, false, 12));
    assert(j.finishHandoff(h.generation, false, false, 12));
    j.step(io,12,true);
    assert(RtwJoinRequest::u16(io.frames.back().data()+22) != RtwJoinRequest::u16(assoc.data()+22));
    finishDeparture(j,io,13,Outcome::DataUnavailable);
    assert(j.reports().used()==3 && j.reports().stats().matched==3);
    // A late duplicate cannot complete the next operation or its TX.
    const auto generation=j.generation();start(j,io,20,channel);assert(j.generation()>generation);
    report(j,22,0,0);j.step(io,23,true);
    assert(j.reports().stats().duplicate==1 && j.airPhase()==RtwJoin::Phase::AuthWait);
    j.abort(24);report(j,25);io.consume();j.step(io,26,true);
    finishDeparture(j,io,27,Outcome::Cancelled);

    // A taken handoff that never gets its completion callback must still
    // release the radio through the bounded native-handoff timeout.
    RtwOpenJoin stalled; IO stalledIO; start(stalled, stalledIO, 0, channel);
    report(stalled, 2); stalledIO.consume(); receive(stalled, 0xb0, 3, 0, channel);
    stalled.step(stalledIO, 4, true); report(stalled, 5); stalledIO.consume();
    receive(stalled, 0x10, 6, 0, channel); stalled.step(stalledIO, 7, true);
    assert(stalled.stage() == Stage::NativeHandoff);
    RtwOpenJoin::Handoff stalledHandoff; assert(stalled.takeHandoff(stalledHandoff));
    stalled.step(stalledIO, RtwJoin::PortMS + 8, true);
    assert(stalled.stage() == Stage::Rollback && stalled.outcome() == Outcome::Timeout);
}
static void rejectionAndRetry() {
    for(unsigned phase=0;phase<2;++phase) {
        RtwOpenJoin j;IO io;start(j,io);
        if(phase) {report(j,2);io.consume();receive(j,0xb0,3);j.step(io,4,true);}
        report(j,5);io.consume();receive(j,phase?0x10:0xb0,6,phase?17:13);
        j.step(io,7,true);
        finishDeparture(j,io,8,phase?Outcome::AssocRejected:Outcome::AuthRejected);
    }
    RtwOpenJoin j;IO io;start(j,io);
    for(unsigned i=0;i<3;++i) {
        report(j,2+350*i);io.consume();j.step(io,351+350*i,true);
        if(i<2) {assert(io.frames.back()[1]&8);assert(RtwJoinRequest::u16(io.frames.back().data()+22)==0x10);}
    }
    assert(io.submits==4);
    finishDeparture(j,io,1052,Outcome::Timeout);
}
static void cancellationAndFaults() {
    for(unsigned point=0;point<4;++point) {
        RtwOpenJoin j;IO io;
        assert(j.begin(plan(),station,6,0));
        if(point)j.step(io,1,true);
        if(point>=2){report(j,2);io.consume();receive(j,0xb0,3);j.step(io,4,true);}
        if(point==3){report(j,5);io.consume();receive(j,0x10,6);j.step(io,7,true);}
        j.abort(8);j.abort(9);j.step(io,10,true);
        if(point){report(j,11);io.consume();j.step(io,12,true);if(j.stage()==Stage::Departure)finishDeparture(j,io,13,Outcome::Cancelled);}
        if(j.stage()==Stage::Ready) {RtwOpenJoin::Completion c;assert(j.takeCompletion(c)&&c.abort&&c.outcome==Outcome::Cancelled);}
        assert(!j.active()&&!j.radioFault());
    }
    for(unsigned fault=0;fault<6;++fault) {
        RtwOpenJoin j;IO io;start(j,io);
        if(fault==0)io.consume(); // Missing firmware report.
        if(fault==1)report(j,2); // Missing DMA reclamation.
        if(fault==2){report(j,2,0x40);io.consume();j.step(io,3,true);finishDeparture(j,io,4,Outcome::Transport);continue;}
        if(fault==3){j.step(io,2,false);}
        else if(fault==4) {j.abort(2);} // Cancel cannot discard uncertain TX lifetime.
        else if(fault==5){j.stop();j.step(io,1000,true);assert(!j.active()&&j.stopped());continue;}
        j.step(io,251,true);
        assert(j.stage()==Stage::Ready&&j.radioFault()&&io.tunes==1);
        RtwOpenJoin::Completion c;assert(j.takeCompletion(c)&&j.ownsRadio());
        assert(!j.begin(plan(),station,6,1000));
        report(j,1001);assert(j.reports().stats().late==1 || fault==1);
    }
    for(unsigned fail=1;fail<=2;++fail) {
        RtwOpenJoin j;IO io;io.failTune=fail;
        assert(j.begin(plan(),station,6,0));j.step(io,1,true);
        if(fail==1){assert(j.stage()==Stage::Ready && !j.radioFault() && io.tunes==2 && !io.submits);}
        else {report(j,2);io.consume();j.abort(3);j.step(io,4,true);report(j,5);io.consume();j.step(io,6,true);assert(j.radioFault());}
    }
    { RtwOpenJoin j;IO io;io.failSubmit=1;assert(j.begin(plan(),station,6,0));j.step(io,1,true);j.step(io,2,true);
      assert(j.stage()==Stage::Ready && !j.radioFault() && !io.pending()); }
    { RtwOpenJoin j;IO io;io.corruptReceipt=true;assert(j.begin(plan(),station,6,0));j.step(io,1,true);
      io.consume();j.step(io,2,true);assert(j.radioFault() && io.tunes==1); }
}
static void rxAndBudget() {
    uint8_t rate=0;
    for(uint8_t count:{uint8_t(0),uint8_t(13),uint8_t(255)}) {
        auto invalid=plan();invalid.rateCount=count;assert(!RtwOpenJoin::managementRate(invalid,rate));
    }
    auto basic=plan();for(auto &r:basic.rates)r&=0x7f;
    assert(!RtwOpenJoin::managementRate(basic,rate));
    basic.rates[4]|=0x80;assert(RtwOpenJoin::managementRate(basic,rate)&&rate==4);
    RtwOpenJoin j;IO io;start(j,io);
    auto good=response(0xb0);
    for(size_t n=0;n<good.size();++n)j.receiveSlot(good.data(),n,11,2);
    assert(!j.authObserved());
    for(unsigned kind=0;kind<8;++kind) {
        auto bad=good;
        if(kind==0)bad[1]|=0x40; // CRC descriptor error.
        if(kind==1)bad.back()^=1;
        if(kind==2)bad[36]^=2; // Wrong DA.
        if(kind==3)bad[30]=6; // Queued old-channel PHY.
        if(kind==4)bad[32+26]=3;
        if(kind==5)bad[32+1]=4;
        if(kind==6)bad[32+22]|=1;
        if(kind==7)bad[11]|=0x10; // C2H is not an 802.11 frame.
        j.receiveSlot(bad.data(),bad.size(),11,2);
        assert(!j.authObserved());
    }
    // Invalid PHY channel bytes (e.g., 0xff or 15) must not drop CRC-valid unicast join RX.
    for (uint8_t badPhyCh : {uint8_t(0xff), uint8_t(15)}) {
        RtwOpenJoin phyJoin; IO phyIO; start(phyJoin, phyIO);
        auto unpop = good; unpop[30] = badPhyCh;
        // First verify channel-6 mismatch STILL drops, then invalid PHY byte accepts.
        auto wrongCh = good; wrongCh[30] = 6;
        phyJoin.receiveSlot(wrongCh.data(), wrongCh.size(), 11, 2);
        assert(!phyJoin.authObserved() && phyJoin.rxCounts()[2] == 1);
        phyJoin.receiveSlot(unpop.data(), unpop.size(), 11, 2);
        assert(phyJoin.authObserved() && phyJoin.rxCounts()[5] == 1);
    }
    uint32_t seed=390;
    for(unsigned i=0;i<20000;++i) {
        auto bad=good;seed=seed*1664525+1013904223;bad[seed%bad.size()]^=uint8_t((seed>>24)|1);
        j.receiveSlot(bad.data(),bad.size(),11,2);
    }
    // Exhaust the finite token namespace with real cancellation transactions.
    j.abort(3);report(j,4);io.consume();j.step(io,5,true);finishDeparture(j,io,6,Outcome::Cancelled);
    uint64_t now=10;
    while(j.reports().available()>=RtwOpenJoin::MaxSubmissions) {
        start(j,io,now);j.abort(now+2);report(j,now+3);io.consume();j.step(io,now+4,true);
        finishDeparture(j,io,now+5,Outcome::Cancelled);now+=10;
    }
    assert(!j.begin(plan(),station,6,now));
    for(size_t i=0;i<j.reports().used();++i)assert(j.reports().record(i).receipt.sequence==uint8_t((i+1)<<2));
    const auto oldGeneration = j.generation();
    j.stop();
    assert(!j.begin(plan(),station,6,now));
    RtwOpenJoin next;
    next.startGenerationAfter(oldGeneration);
    assert(next.begin(plan(),station,6,now) && next.generation() == oldGeneration + 1);
    assert(!next.finishHandoff(oldGeneration, true, true, now));
    RtwJoinAuthAssoc24G720 assocEvent;
    assert(!assocEvent.build(nullptr));
    assert(assocEvent.build(ap));
    assert(RtwJoinRequest::u16(assocEvent.bytes + 0) == 0);
    assert(RtwJoinRequest::u16(assocEvent.bytes + 2) == 0xffff);
    assert(assocEvent.bytes[4] == 1 && !memcmp(assocEvent.bytes + 5, ap, 6));
    for (size_t i = 11; i < sizeof(assocEvent.bytes); ++i)
        assert(assocEvent.bytes[i] == 0);
    RtwJoinFailure24G720 native;
    assert(!native.build(ap,0,0xe00002c7) && !native.build(ap,1,0));
    assert(native.build(ap,1,0xe00002c7));
    assert(RtwJoinRequest::u16(native.bytes)==1 && !memcmp(native.bytes+4,ap,6));
    assert(RtwJoinRequest::u32(native.bytes+12)==0xe00002c7);
    RtwMgmtTransaction diagnostics;
    uint8_t slot[36]={};put32(slot,12);put32(slot+8,1U<<28);slot[24]=0xff;slot[26]=0x0f;slot[34]=0xfc;
    diagnostics.receive(RtwMgmtReport::decode(slot,sizeof(slot)),1);
    assert(diagnostics.stats().unmatched==1 && diagnostics.stats().c2h==1);
    assert(diagnostics.lastRejected().sequence==0xfc && diagnostics.lastRejected().raw[10]==0xfc);
    slot[26]=1;diagnostics.receive(RtwMgmtReport::decode(slot,sizeof(slot)),2);
    assert(diagnostics.stats().other==1 && diagnostics.lastRejected().kind==RtwMgmtReport::Kind::Other);
    put32(slot,1);diagnostics.receive(RtwMgmtReport::decode(slot,sizeof(slot)),3);
    assert(diagnostics.stats().malformed==1 && diagnostics.lastRejected().kind==RtwMgmtReport::Kind::Malformed);
}
static RtwRxScanResult24G720 makeOpenCandidate(uint8_t channel = 11) {
    RtwRxScanResult24G720 c;
    memset(&c, 0, sizeof(c));
    auto &m = c.metadata;
    const uint8_t rates[] = {1, 8, 0x82, 0x84, 0x8b, 0x96, 12, 18, 24, 36};
    size_t n = 0;
    c.ies[n++] = 0; c.ies[n++] = 6; memcpy(c.ies + n, "RtwNet", 6); n += 6;
    memcpy(c.ies + n, rates, sizeof(rates)); n += sizeof(rates);
    c.ies[n++] = 3; c.ies[n++] = 1; c.ies[n++] = channel;
    m.ie_len = uint32_t(n);
    m.chan_sw_spec = uint16_t((channel > 13 ? 0xd000 : 0x1000) | channel);
    memcpy(m.ssid, "RtwNet", 6); m.ssid_len = 6; m.channel = channel;
    memcpy(m.bssid, ap, 6);
    m.beacon_int = 100; m.cap_info = 0x0401; m.flags = 0x0006;
    return c;
}
static void toTakenHandoff(RtwOpenJoin &j, IO &io, uint8_t channel) {
    start(j, io, 0, channel);
    report(j, 2); io.consume(); receive(j, 0xb0, 3, 0, channel); j.step(io, 4, true);
    report(j, 5); io.consume(); receive(j, 0x10, 6, 0, channel); j.step(io, 7, true);
    assert(j.stage() == Stage::NativeHandoff);
}
static void associatedBssQuery() {
    for (uint8_t channel : {uint8_t(11), uint8_t(40)}) {
        const auto cand = makeOpenCandidate(channel);
        static uint8_t out[sizeof(RtwRxScanResult24G720)];
        auto fresh = [&] { memset(out, 0xa5, sizeof(out)); };
        RtwOpenJoin early; IO earlyIO; fresh();
        assert(!early.copyAssociatedBss(cand, out, sizeof(cand)));        // Idle.
        start(early, earlyIO, 0, channel); fresh();
        assert(!early.copyAssociatedBss(cand, out, sizeof(cand)));        // Exchange.

        RtwOpenJoin j; IO io;
        toTakenHandoff(j, io, channel);
        // Handoff active but not yet taken by the adapter.
        fresh(); assert(!j.copyAssociatedBss(cand, out, sizeof(cand)));
        RtwOpenJoin::Handoff h; assert(j.takeHandoff(h));

        fresh();
        assert(!j.copyAssociatedBss(cand, nullptr, sizeof(cand)));
        assert(!j.copyAssociatedBss(cand, out, sizeof(cand) - 1));
        assert(!j.copyAssociatedBss(cand, out, sizeof(cand) + 1));
        for (unsigned kind = 0; kind < 11; ++kind) {
            auto bad = cand;
            auto &m = bad.metadata;
            switch (kind) {
                case 0: m.channel ^= 1; break;
                case 1: m.chan_sw_spec ^= 0x0100; break;
                case 2: m.ssid_len = 5; break;
                case 3: m.ssid[0] ^= 1; break;
                case 4: m.bssid[5] ^= 1; break;
                case 5: m.cap_info |= 0x10; break;
                case 6: m.cap_info |= 0x02; break;
                case 7: m.beacon_int = 0; break;
                case 8: m.ie_len = 0; break;
                case 9: m.ie_len = sizeof(bad.ies) + 1; break;
                case 10: m.cap_info &= ~uint16_t(1); break;
            }
            fresh();
            assert(!j.copyAssociatedBss(bad, out, sizeof(bad)));
            for (size_t i = 0; i < sizeof(out); ++i) assert(out[i] == 0xa5); // Untouched on failure.
        }
        fresh();
        assert(j.copyAssociatedBss(cand, out, sizeof(cand)));
        assert(!memcmp(out, &cand, sizeof(cand)));                         // Payload plus zeroed tail.
        // A later runtime change to the owned record cannot leak stale bytes past ie_len.
        auto shorter = cand; shorter.metadata.ie_len -= 3;
        memset(shorter.ies + shorter.metadata.ie_len, 0xee, 3);
        fresh(); assert(j.copyAssociatedBss(shorter, out, sizeof(shorter)));
        assert(!memcmp(out, &shorter, sizeof(shorter) - 0x800 + shorter.metadata.ie_len) );
        for (size_t i = 0x40 + shorter.metadata.ie_len; i < sizeof(out); ++i) assert(out[i] == 0);

        assert(j.finishHandoff(h.generation, false, false, 12));
        fresh(); assert(!j.copyAssociatedBss(cand, out, sizeof(cand)));    // Closed after handoff.
        j.step(io, 12, true);
        finishDeparture(j, io, 13, Outcome::DataUnavailable);
        fresh(); assert(!j.copyAssociatedBss(cand, out, sizeof(cand)));
    }
}
static void extendedBssAndTrafficQueries() {
    static uint8_t extOut[RtwOpenJoin::ExtendedBssBytes];
    static uint8_t trafficOut[RtwOpenJoin::TrafficCountersBytes];
    auto freshExt = [&] { memset(extOut, 0xa5, sizeof(extOut)); };
    auto freshTraffic = [&] { memset(trafficOut, 0xa5, sizeof(trafficOut)); };

    // Traffic counters helper rejects null/wrong size and encodes exact ns timestamp at +0x30.
    freshTraffic();
    assert(!RtwOpenJoin::fillTrafficCounters(0x1122334455667788ULL, nullptr, sizeof(trafficOut), 7, 9, 31, 43));
    assert(!RtwOpenJoin::fillTrafficCounters(0x1122334455667788ULL, trafficOut, sizeof(trafficOut) - 1, 7, 9, 31, 43));
    assert(!RtwOpenJoin::fillTrafficCounters(0x1122334455667788ULL, trafficOut, sizeof(trafficOut) + 1, 7, 9, 31, 43));
    for (size_t i = 0; i < sizeof(trafficOut); ++i) assert(trafficOut[i] == 0xa5);
    assert(RtwOpenJoin::fillTrafficCounters(0x1122334455667788ULL, trafficOut, sizeof(trafficOut), 7, 9, 31, 43));
    const uint8_t counters[] = {7, 9, 31, 43, 0, 0};
    for (size_t i = 0; i < sizeof(counters); ++i) {
        assert(trafficOut[8*i] == counters[i]);
        for (size_t j = 1; j < 8; ++j) assert(trafficOut[8*i+j] == 0);
    }
    uint64_t ts = 0;
    for (size_t i = 0; i < 8; ++i) ts |= uint64_t(trafficOut[0x30 + i]) << (i * 8);
    assert(ts == 0x1122334455667788ULL);

    for (uint8_t channel : {uint8_t(11), uint8_t(40)}) {
        RtwOpenJoin early; IO earlyIO; freshExt();
        assert(!early.copyExtendedBssInfo(extOut, sizeof(extOut))); // Idle.
        start(early, earlyIO, 0, channel); freshExt();
        assert(!early.copyExtendedBssInfo(extOut, sizeof(extOut))); // Exchange.

        RtwOpenJoin j; IO io;
        toTakenHandoff(j, io, channel);
        freshExt(); assert(!j.copyExtendedBssInfo(extOut, sizeof(extOut))); // Before takeHandoff.
        RtwOpenJoin::Handoff h; assert(j.takeHandoff(h));

        freshExt();
        assert(!j.copyExtendedBssInfo(nullptr, sizeof(extOut)));
        assert(!j.copyExtendedBssInfo(extOut, sizeof(extOut) - 1));
        assert(!j.copyExtendedBssInfo(extOut, sizeof(extOut) + 1));
        for (size_t i = 0; i < sizeof(extOut); ++i) assert(extOut[i] == 0xa5);

        assert(j.copyExtendedBssInfo(extOut, sizeof(extOut)));
        const auto &p = j.plan();
        assert(RtwJoinRequest::u16(extOut + 0x04) == p.rateCount);
        for (size_t i = 0; i < p.rateCount; ++i) {
            assert(RtwJoinRequest::u32(extOut + 0x0c + i * 12) == uint32_t((p.rates[i] >> 1) & 0x3f));
            assert(RtwJoinRequest::u32(extOut + 0x10 + i * 12) == uint32_t((p.rates[i] >> 7) & 1));
        }
        // MCS/VHT/HE/MLO/RSN remain zeroed for 20 MHz legacy Open.
        for (size_t i = 0xbc; i < sizeof(extOut); ++i) assert(extOut[i] == 0);

        assert(j.finishHandoff(h.generation, true, false, 12)); // Native peer alone cannot open the port.
        assert(!j.connected());
        freshExt(); assert(!j.copyExtendedBssInfo(extOut, sizeof(extOut)));
        j.step(io, 12, true);
        finishDeparture(j, io, 13, Outcome::DataUnavailable);
        freshExt(); assert(!j.copyExtendedBssInfo(extOut, sizeof(extOut)));
    }
}
static void connectedAndDisconnectLifecycle() {
    RtwJoinLinkStatus24H32 linkUp;
    assert(linkUp.build(ap, true));
    static_assert(sizeof(linkUp.bytes) == 0x0c, "");
    assert(!memcmp(linkUp.bytes, ap, 6) && linkUp.bytes[6] == 1 && linkUp.bytes[7] == 0);
    assert(RtwJoinRequest::u32(linkUp.bytes + 8) == 0xff);

    RtwJoinLinkStatus24H32 linkDown;
    assert(linkDown.build(ap, false, 7));
    assert(!memcmp(linkDown.bytes, ap, 6) && linkDown.bytes[6] == 0 && linkDown.bytes[7] == 0);
    assert(RtwJoinRequest::u32(linkDown.bytes + 8) == 7);

    RtwJoinSuccess24H32 joinOk;
    assert(joinOk.build(ap));
    static_assert(sizeof(joinOk.bytes) == 0xa4, "");
    assert(RtwJoinRequest::u32(joinOk.bytes) == 0);
    assert(!memcmp(joinOk.bytes + 4, ap, 6));

    // Path A: NativeHandoff -> Stage::Connected -> explicit disconnect() -> Deauth + channel restore -> Idle.
    {
        RtwOpenJoin j; IO io; start(j, io, 0, 11);
        receive(j, 0xb0, 2, 0, 11); report(j, 3); io.consume(); j.step(io, 4, true);
        receive(j, 0x10, 5, 0, 11); report(j, 6); io.consume(); j.step(io, 7, true);
        RtwOpenJoin::Handoff h;
        assert(j.takeHandoff(h));
        assert(j.finishHandoff(h.generation, true, true, 8));
        assert(j.stage() == Stage::Connected && j.connected() && j.bssQueryActive() && j.ownsRadio());
        assert(io.submits == 2 && io.channel == 11);

        const auto bss = makeOpenCandidate(11);
        uint8_t out[sizeof(bss)] = {};
        assert(j.copyAssociatedBss(bss, out, sizeof(out)));
        uint8_t extOut[RtwOpenJoin::ExtendedBssBytes] = {};
        assert(j.copyExtendedBssInfo(extOut, sizeof(extOut)));

        j.step(io, 9, true);
        assert(j.stage() == Stage::Connected && io.submits == 2);

        assert(j.disconnect(10));
        assert(j.stage() == Stage::Rollback);
        j.step(io, 11, true);
        assert(j.stage() == Stage::Departure && io.submits == 3 && io.frames.back()[0] == 0xc0);
        report(j, 12); io.consume();
        j.step(io, 13, true);
        assert(j.stage() == Stage::Idle && !j.connected() && !j.bssQueryActive() && !j.ownsRadio());
        assert(io.channel == 6);
        RtwOpenJoin::Completion c;
        assert(!j.takeCompletion(c));
    }

    {
        RtwOpenJoin j; IO io;
        toTakenHandoff(j, io, 11);
        RtwOpenJoin::Handoff h;
        assert(j.takeHandoff(h) && j.finishHandoff(h.generation, true, true, 8));
        j.step(io, 9, false); // Persistent transport fault after association.
        uint8_t lost[6] = {}; uint16_t reason = 0;
        assert(j.radioFault() && !j.connected() && j.takeLinkLost(lost, reason));
        assert(!memcmp(lost, ap, 6) && reason == 1 && !j.takeLinkLost(lost, reason));
        RtwOpenJoin::Completion c;
        assert(!j.takeCompletion(c));
    }

    // Path B: Stage::Connected + AP Deauth (0xc0) -> LinkLost -> takeLinkLost -> channel restore -> Idle.
    {
        RtwOpenJoin j; IO io; start(j, io, 0, 40);
        receive(j, 0xb0, 2, 0, 40); report(j, 3); io.consume(); j.step(io, 4, true);
        receive(j, 0x10, 5, 0, 40); report(j, 6); io.consume(); j.step(io, 7, true);
        RtwOpenJoin::Handoff h;
        assert(j.takeHandoff(h));
        assert(j.finishHandoff(h.generation, true, true, 8));
        assert(j.connected() && io.channel == 40);

        receive(j, 0xc0, 9, 7, 40);
        assert(j.stage() == Stage::LinkLost && !j.connected() && j.ownsRadio());
        uint8_t lostBssid[6] = {};
        uint16_t lostReason = 0;
        assert(j.takeLinkLost(lostBssid, lostReason) && !memcmp(lostBssid, ap, 6) && lostReason == 7);
        assert(!j.takeLinkLost(lostBssid, lostReason));

        j.step(io, 10, true);
        assert(j.stage() == Stage::Idle && !j.ownsRadio() && io.channel == 6);
        RtwOpenJoin::Completion c;
        assert(!j.takeCompletion(c));
    }

    // Path C: Stage::Connected + AP Beacon / Data activity refresh + silent BeaconLossMS timeout -> LinkLost(4) -> Idle.
    {
        RtwOpenJoin j; IO io; start(j, io, 0, 11);
        receive(j, 0xb0, 2, 0, 11); report(j, 3); io.consume(); j.step(io, 4, true);
        receive(j, 0x10, 5, 0, 11); report(j, 6); io.consume(); j.step(io, 7, true);
        RtwOpenJoin::Handoff h;
        assert(j.takeHandoff(h));
        assert(j.finishHandoff(h.generation, true, true, 8));
        assert(j.connected() && io.channel == 11);

        // Almost timed out, then refreshed by an associated AP Beacon (broadcast DA, BSSID in Addr2/Addr3).
        j.step(io, 5000, true);
        assert(j.connected());
        {
            uint8_t slot[128] = {};
            const size_t offset = 24, n = 40;
            slot[0] = n & 0xff; slot[1] = (n >> 8) & 0x3f;
            slot[offset + 0] = 0x80;
            memset(slot + offset + 4, 0xff, 6);
            memcpy(slot + offset + 10, ap, 6);
            memcpy(slot + offset + 16, ap, 6);
            j.receiveSlot(slot, sizeof(slot), 11, 5000);
        }
        j.step(io, 7000, true);
        assert(j.connected());

        // Refreshed by Data activity, then disappears silently for BeaconLossMS.
        j.noteApActivity(8000);
        j.step(io, 13000, true);
        assert(j.connected());

        j.step(io, 8000 + RtwOpenJoin::BeaconLossMS, true);
        assert(j.stage() == Stage::LinkLost && !j.connected() && j.ownsRadio());
        uint8_t lostBssid[6] = {};
        uint16_t lostReason = 0;
        assert(j.takeLinkLost(lostBssid, lostReason) && !memcmp(lostBssid, ap, 6) && lostReason == 4);
        assert(!j.takeLinkLost(lostBssid, lostReason));

        j.step(io, 8001 + RtwOpenJoin::BeaconLossMS, true);
        assert(j.stage() == Stage::Idle && !j.ownsRadio() && io.channel == 6);
        RtwOpenJoin::Completion c;
        assert(!j.takeCompletion(c));
    }

    // Path D: Connected -> disconnect() (Stage::Rollback, ownsRadio=1) -> cancelDeparture() -> immediate rejoin.
    {
        RtwOpenJoin j; IO io; start(j, io, 0, 11);
        receive(j, 0xb0, 2, 0, 11); report(j, 3); io.consume(); j.step(io, 4, true);
        receive(j, 0x10, 5, 0, 11); report(j, 6); io.consume(); j.step(io, 7, true);
        RtwOpenJoin::Handoff h;
        assert(j.takeHandoff(h));
        assert(j.finishHandoff(h.generation, true, true, 8));
        const auto generation = j.generation();
        auto bad = plan(11); bad.rateCount = 0;
        assert(!j.begin(bad, station, io.channel, 9, true));
        assert(j.connected() && j.generation() == generation && j.bssQueryActive());
        assert(j.disconnect(9));
        assert(j.stage() == Stage::Rollback && j.ownsRadio());
        assert(j.begin(plan(11), station, io.channel, 10, true));
        assert(j.stage() == Stage::Drain && j.ownsRadio());
        j.step(io, 11, true);
        assert(j.stage() == Stage::Exchange && j.ownsRadio());
    }
}
int main() {
    countryAdmission();
    for(unsigned i=0;i<4;++i)for(uint8_t ch:{uint8_t(11),uint8_t(40)})success(i,ch);
    rejectionAndRetry();cancellationAndFaults();rxAndBudget();associatedBssQuery();
    extendedBssAndTrafficQueries();
    connectedAndDisconnectLifecycle();
    puts("open join: both bands, RX/report/DMA orderings, retry, AP rejection, cancel, departure, faults, token exhaustion, 0x1b1/0x1cc/0x1b2 queries, Gate 1 connected/link-lost teardown and 20000 RX mutations passed");
}
