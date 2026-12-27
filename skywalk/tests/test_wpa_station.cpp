// SPDX-License-Identifier: BSD-3-Clause
#include "RtwWpaStation.hpp"
#include <CommonCrypto/CommonSymmetricKeywrap.h>
#include <CommonCrypto/CommonHMAC.h>
#include <cassert>
#include <cstdio>
#include <array>
#include <vector>

namespace {
using Bytes = std::vector<uint8_t>;
const uint8_t ap[] = {2,1,2,3,4,5}, sta[] = {2,6,7,8,9,10};
const uint8_t rsn[] = {48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
struct Radio {
    bool entropy = true, canSend = true, canErase = true;
    unsigned rejectSlot = 5, installations = 0, erasures = 0;
    uint8_t installed[5][16] = {};
    Bytes last;
    bool nonce(uint8_t *out) { memset(out,0x55,32); return entropy; }
    bool install(uint8_t slot, const uint8_t *key) {
        assert(slot < 5);
        if (slot == rejectSlot) return false;
        // M4 must already have been published when hardware sees a PTK.
        if (slot == 4) assert(last.size() == 99 && last[5] == 3 && last[6] == 10);
        memcpy(installed[slot],key,16);
        ++installations;
        return true;
    }
    bool erase(uint8_t slot) { assert(slot < 4); ++erasures; return canErase; }
    bool send(const uint8_t *p, size_t n, bool encrypted) {
        assert((p[6] == 2) == encrypted);
        if (canSend) last.assign(p,p+n);
        return canSend;
    }
};
struct Exchange {
    Radio radio;
    RtwWpaStation wpa;
    RtwJoinPlan plan;
    RtwRxScanResult24G720 bss = {};
    uint8_t wire[RtwJoinRequest::WireBytes] = {}, ptk[64] = {};
    Bytes first = Bytes(99);
    explicit Exchange(uint8_t channel) {
        wire[0x10] = 1; wire[0x14] = 8; wire[0x1c] = 2;
        wire[0x20] = 'A'; wire[0x21] = 'P';
        wire[0x44] = 32; wire[0x48] = 6;
        memset(wire+0x50,0x11,32);
        wire[0xd4] = sizeof(rsn); memcpy(wire+0xd6,rsn,sizeof(rsn));
        wire[0x210] = 4; wire[0x214] = 1; memcpy(wire+0x21c,ap,6);
        wire[0x228] = channel; wire[0x229] = channel > 14 ? 0xd0 : 0x10;
        bss.metadata.ssid_len = 2; memcpy(bss.metadata.ssid,"AP",2);
        memcpy(bss.metadata.bssid,ap,6); bss.metadata.channel = channel; bss.metadata.cap_info = 0x11;
        const uint8_t ies[] = {0,2,'A','P',1,8,0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0x6c};
        memcpy(bss.ies,ies,sizeof(ies)); memcpy(bss.ies+sizeof(ies),rsn,sizeof(rsn));
        bss.metadata.ie_len = sizeof(ies)+sizeof(rsn);
        if (channel == 2 || channel == 40) {
            const uint8_t country[] = {7,6,'D','B',' ',uint8_t(channel==2 ? 1 : 36),
                                       uint8_t(channel==2 ? 14 : 24),20};
            memcpy(bss.ies+bss.metadata.ie_len,country,sizeof(country));
            bss.metadata.ie_len += sizeof(country);
            assert(RtwStationPolicy::admitsBSS(bss.ies,bss.metadata.ie_len,channel,
                                               RtwStationPolicy::code('R','U')));
        }
        RtwJoinRequest r;
        assert(RtwJoinRequest::decode(wire,sizeof(wire),r) == RtwJoinResult::Ready);
        assert(RtwJoinPolicy::prepare(r,0,bss,plan) == RtwJoinResult::Ready);
        assert(plan.rateCount == 8 && plan.channel == channel);
        if (channel == 40) {
            // The reference boot had an unprogrammed board region, no
            // Apple80211 SET and a lower-band AP with a DB Country IE.
            using namespace RtwStationPolicy;
            using namespace RtwJoinPolicy;
            auto append = [&](const uint8_t *ie) {
                memcpy(bss.ies+bss.metadata.ie_len,ie,ie[1]+2);
                bss.metadata.ie_len += ie[1]+2;
            };
            uint8_t ht[28]; htCapability(ht,true);
            const uint8_t htOp[24] = {61,22,40,7};
            const uint8_t vhtOp[] = {192,5,1,42,0,0xff,0xff};
            const uint8_t wmm[] = {221,7,0,0x50,0xf2,2,0,1,0};
            append(ht); append(htOp); append(StationVhtIE); append(vhtOp); append(wmm);
            RtwTxPower::Efuse board = {};
            for (auto &path : board.path) for (auto &base : path.base) base = 80;
            assert(prepare(r,0,bss,plan)==RtwJoinResult::Ready);
            assert(!constrain(plan,board,World,bss.ies,bss.metadata.ie_len));
            for (auto local : {fallbackCountry(0,0xffff),fallbackCountry(code('R','U'),0xffff)}) {
                assert(constrain(plan,board,local,bss.ies,bss.metadata.ie_len));
                assert(plan.vht && plan.width.bw==2 && plan.width.center==42 && plan.width.index==2);
            }
        }
        assert(wpa.begin(wire,sizeof(wire),plan,bss,12));
        first[0]=2; first[1]=3; first[3]=95; first[4]=2; first[6]=0x8a; first[8]=16; first[16]=1;
        memset(first.data()+17,0x33,32);
        uint8_t nonce[32]; memset(nonce,0x55,32);
        RtwWpaCrypto::derivePtk(wire+0x50,ap,sta,first.data()+17,nonce,ptk);
        memset(wire+0x50,0,32); // Native setter input has expired.
    }
    void mic(Bytes &frame) const {
        uint8_t digest[20]; memset(frame.data()+81,0,16);
        CCHmac(kCCHmacAlgSHA1,ptk,16,frame.data(),frame.size(),digest);
        memcpy(frame.data()+81,digest,16);
    }
    Bytes key(bool group = false, bool badRsn = false, bool omitGtk = false) const {
        Bytes plain;
        if (!group) {
            plain.assign(rsn,rsn+sizeof(rsn));
            if (badRsn) plain[20] ^= 1;
        }
        if (!omitGtk) {
            plain.insert(plain.end(),{221,22,0,15,172,1,uint8_t(group ? 2 : 1),0});
            plain.insert(plain.end(),16,group ? 0xbb : 0xaa);
        }
        if (plain.size()%8) plain.push_back(221);
        while (plain.size()%8) plain.push_back(0);
        Bytes frame = first;
        size_t bytes = plain.size()+8;
        frame.resize(99+bytes);
        assert(!CCSymmetricKeyWrap(kCCWRAPAES,CCrfc3394_iv,CCrfc3394_ivLen,ptk+16,16,
            plain.data(),plain.size(),frame.data()+99,&bytes));
        frame[3] = uint8_t(95+bytes); frame[98] = uint8_t(bytes);
        frame[5]=0x13; frame[6]=group ? 0x82 : 0xca; frame[16]=group ? 3 : 2;
        frame[65]=7;
        mic(frame);
        return frame;
    }
    bool rx(const Bytes &frame, bool encrypted = false) {
        return wpa.receive(radio,plan,sta,frame.data(),frame.size(),encrypted);
    }
};
void exchange(uint8_t channel) {
    Exchange x(channel);
    auto &w = x.wpa;
    const auto m3 = x.key();
    assert(!x.rx(m3) && !w.authorized());
    w.rememberM1(x.first.data(),x.first.size());
    w.start(x.radio,x.plan,sta);
    assert(w.waitingForKeyProof() && w.m2Sent == 1);
    auto m2 = x.radio.last;
    assert(m2.size()==99+sizeof(rsn) && !memcmp(m2.data()+99,rsn,sizeof(rsn)));
    assert(m2[5]==1 && m2[6]==10 && m2[17]==0x55 && !w.authorized());
    x.mic(m2); assert(m2==x.radio.last && x.rx(x.first) && m2==x.radio.last);
    auto wrong = x.first; wrong[17] ^= 8; assert(!x.rx(wrong));
    for (size_t n = 0; n < m3.size(); ++n) assert(!x.rx(Bytes(m3.begin(),m3.begin()+n)));
    wrong = m3; wrong[82] ^= 1; assert(!x.rx(wrong) && w.micFailures == 1);
    assert(w.waitingForKeyProof());
    wrong = m3; wrong[110] ^= 1; x.mic(wrong); assert(!x.rx(wrong));
    assert(!w.waitingForKeyProof()); // Correct MIC proves key agreement even on invalid data.
    wrong = m3; wrong[17] ^= 1; x.mic(wrong); assert(!x.rx(wrong));
    wrong = m3; wrong[5] &= ~0x10; x.mic(wrong); assert(!x.rx(wrong));
    assert(!x.rx(x.key(false,true)) && !x.rx(x.key(false,false,true)));
    assert(!w.authorized() && !x.radio.installations);
    x.radio.canSend = false;
    assert(!x.rx(m3) && !x.radio.installations);
    x.radio.canSend = true;
    assert(x.rx(m3) && w.authorized() && x.radio.installations==2);
    assert(!memcmp(x.ptk+32,x.radio.installed[4],16) && x.radio.installed[1][0]==0xaa);
    auto m4=x.radio.last; x.mic(m4); assert(m4==x.radio.last);
    assert(w.accept({1,0,0,false}) && w.accept({1,1,0,false}));
    assert(!w.accept({7,0,1,true}) && w.accept({8,0,1,true}));
    assert(x.rx(m3) && x.radio.installations==2 && !w.accept({1,0,0,false}) && !w.accept({8,0,1,true}));
    auto retry = m3;
    retry[16] = 3;
    x.mic(retry);
    assert(x.rx(retry) && x.radio.installations == 2 && !w.accept({1,0,0,false}));
    auto g1 = x.key(true);
    g1[16] = 4;
    x.mic(g1);
    assert(!x.rx(g1) && x.rx(g1,true));
    assert(x.radio.installations==3 && x.radio.erasures==1 && w.groupUpdates==1);
    assert(x.radio.last[6]==2 && !w.accept({9,0,1,true}) && w.accept({8,0,2,true}));
    assert(x.rx(g1,true) && x.radio.installations==3 && !w.accept({8,0,2,true}));
    assert(!x.rx(m3) && !x.rx(x.first));
    w.clear();
    assert(!w.active() && !w.authorized() && !w.accept({2,0,0,false}));
    assert(!RtwJoinRequest::nonzero(reinterpret_cast<const uint8_t *>(&w),sizeof(w)));
}
}
int main() {
    assert(RtwWpaCrypto::selfTest());
    for (auto ch : RtwStationPolicy::Channels) exchange(ch);
    Exchange invalid(6);
    assert(!invalid.wpa.begin(invalid.wire,sizeof(invalid.wire)-1,invalid.plan,invalid.bss,13));
    invalid.wire[0x44] = 31;
    assert(!invalid.wpa.begin(invalid.wire,sizeof(invalid.wire),invalid.plan,invalid.bss,13));
    invalid.wire[0x44] = 32;
    invalid.plan.apRsnOffset = 65535;
    assert(!invalid.wpa.begin(invalid.wire,sizeof(invalid.wire),invalid.plan,invalid.bss,13));
    assert(!invalid.wpa.active());
    Exchange changed(40);
    assert(changed.rx(changed.first) && changed.wpa.waitingForKeyProof());
    changed.radio.canSend=false;
    assert(!changed.rx(changed.first) && changed.wpa.waitingForKeyProof());
    changed.first[16]++;
    assert(!changed.rx(changed.first) && !changed.wpa.waitingForKeyProof());
    changed.radio.canSend=true;
    assert(changed.rx(changed.first) && changed.wpa.waitingForKeyProof());
    Exchange rotation(40);
    assert(rotation.rx(rotation.first) && rotation.rx(rotation.key()));
    rotation.radio.canErase=false;
    assert(!rotation.rx(rotation.key(true),true) && !rotation.wpa.authorized());
    assert(rotation.wpa.state()==RtwWpaStation::State::Failed && !rotation.wpa.accept({2,0,0,false}));
    Exchange retry(2);
    assert(retry.rx(retry.first) && retry.rx(retry.key()));
    retry.radio.canSend=false;
    assert(!retry.rx(retry.key(true),true) && retry.wpa.authorized());
    assert(retry.wpa.accept({9,0,2,true}));
    retry.radio.canSend=true;
    assert(retry.rx(retry.key(true),true) && retry.radio.installations==3);
    assert(!retry.wpa.accept({9,0,2,true}) && retry.wpa.groupUpdates==1);
    Exchange fail(36); fail.radio.entropy=false;
    Exchange blocked(40); blocked.radio.canSend=false;
    assert(!blocked.rx(blocked.first) && !blocked.wpa.waitingForKeyProof());
    assert(!fail.rx(fail.first) && fail.wpa.state()==RtwWpaStation::State::Failed);
    for (unsigned slot : {1U,4U}) {
        Exchange x(6); x.radio.rejectSlot=slot;
        assert(x.rx(x.first) && !x.rx(x.key()) && !x.wpa.authorized());
    }
    puts("WPA2-Personal: WCL PMK, M1-M4, CCMP replay, GTK rotation, MIC/RSN and failure cases passed.");
}
