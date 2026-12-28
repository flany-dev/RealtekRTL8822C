// SPDX-License-Identifier: BSD-3-Clause
#include "RtwEthernetWpa.hpp"
#include <CommonCrypto/CommonSymmetricKeywrap.h>
#include <CommonCrypto/CommonHMAC.h>
#include <cassert>
#include <cstdio>
#include <vector>

using Bytes = std::vector<uint8_t>;
using Exchange = RtwEthernetWpa;
using Result = Exchange::Result;
static const uint8_t ap[] = {2,1,2,3,4,5}, sta[] = {2,6,7,8,9,10};
static const uint8_t rsn[] = {48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};

struct Fixture {
    Exchange w = {};
    uint8_t pmk[32] = {}, ptk[64] = {}, snonce[32] = {};
    Bytes first = Bytes(99), last;
    bool send = true, drain = true, held = false, encrypted = false, entropy = true, erase = true;
    unsigned inserts = 0, clears = 0, resets = 0, randomCalls = 0, failSlot = 5;
    Fixture() {
        memset(pmk,0x11,32);
        memset(snonce,0x55,32);
        first[0]=2; first[1]=3; first[3]=95; first[4]=2; first[6]=0x8a; first[8]=16;
        challenge(1,0x33);
        w.start();
    }
    void challenge(uint8_t seq, uint8_t value) {
        first[16]=seq;
        memset(first.data()+17,value,32);
        RtwWpaCrypto::derivePtk(pmk,ap,sta,first.data()+17,snonce,ptk);
    }
    bool fillNonce(uint8_t* nonce) { ++randomCalls; memcpy(nonce,snonce,32); return entropy; }
    bool sendKey(const uint8_t* p, unsigned n, bool protect) {
        if (!send) return false;
        encrypted = protect;
        last.assign(p,p+n);
        return true;
    }
    bool programKey(unsigned id, const uint8_t* key) {
        if (id == failSlot) return false;
        if (id == 4) {
            assert(!memcmp(key,ptk+32,16));
            assert(last.size()==99 && last[5]==3 && last[6]==10);
            if (w.installed) assert(drain && held && encrypted);
        }
        ++inserts;
        return true;
    }
    bool eraseKey(unsigned id) { assert(id < 4); ++clears; return erase; }
    void startGroupGrace() {}
    void resetPairwiseCounters() { ++resets; }
    void holdOutput(bool hold) { held=hold; }
    bool keyQueueEmpty() { return drain; }
    void sign(Bytes& frame) const {
        uint8_t digest[20];
        memset(frame.data()+81,0,16);
        CCHmac(kCCHmacAlgSHA1,ptk,16,frame.data(),frame.size(),digest);
        memcpy(frame.data()+81,digest,16);
    }
    Result rx(const Bytes& frame, bool protect = false) {
        return w.receive(*this,frame.data(),frame.size(),protect,pmk,ap,sta,rsn,sizeof(rsn),rsn,sizeof(rsn));
    }
    Bytes key(uint8_t counter, bool group = false, uint8_t slot = 1, uint8_t value = 0xaa,
              bool omit = false, bool mismatch = false, bool duplicate = false) const {
        Bytes plain;
        if (!group) {
            plain.assign(rsn,rsn+sizeof(rsn));
            if (mismatch) plain[20] ^= 1;
        }
        if (!omit) for (int i=0; i<1+int(duplicate); ++i) {
            plain.insert(plain.end(),{221,22,0,15,172,1,slot,0});
            plain.insert(plain.end(),16,value);
        }
        if (plain.size()%8) plain.push_back(221);
        while (plain.size()%8) plain.push_back(0);
        Bytes frame = first;
        size_t bytes = plain.size()+8;
        frame.resize(99+bytes);
        assert(!CCSymmetricKeyWrap(kCCWRAPAES,CCrfc3394_iv,CCrfc3394_ivLen,ptk+16,16,
            plain.data(),plain.size(),frame.data()+99,&bytes));
        frame[3] = uint8_t(95+bytes); frame[98] = uint8_t(bytes);
        frame[5]=0x13; frame[6]=group ? 0x82 : 0xca; frame[16]=counter;
        frame[65]=7;
        sign(frame);
        return frame;
    }
    void join() {
        assert(rx(first)==Result::Reply && !encrypted);
        assert(rx(key(2))==Result::Authorized && inserts==2 && resets==1 && !encrypted);
    }
};

int main() {
    Fixture a;
    const auto m3 = a.key(2);
    for (size_t n = 0; n < a.first.size(); ++n) assert(a.rx(Bytes(a.first.begin(),a.first.begin()+n))==Result::Rejected);
    assert(a.rx(m3)==Result::Rejected);
    for (unsigned pos : {0,1,3,4,5,6,8,98}) {
        auto bad = a.first;
        bad[pos] ^= 0x40;
        assert(a.rx(bad)==Result::Rejected);
    }
    for (unsigned bit=0; bit<16; ++bit) {
        auto bad = a.first;
        bad[6-bit/8] ^= 1U << (bit%8);
        assert(a.rx(bad)==Result::Rejected);
    }
    a.send = false;
    assert(a.rx(a.first)==Result::Pending);
    a.send = true;
    assert(a.w.retry(a));
    const auto m2 = a.last;
    assert(m2.size()==99+sizeof(rsn) && !memcmp(m2.data()+99,rsn,sizeof(rsn)));
    assert(m2[5]==1 && m2[6]==10 && !memcmp(m2.data()+17,a.snonce,32));
    auto check = m2;
    a.sign(check);
    assert(check==m2);
    assert(a.rx(a.first)==Result::Reply && a.last==m2 && a.randomCalls==1);
    auto conflict = a.first;
    conflict[17] ^= 1;
    assert(a.rx(conflict)==Result::Rejected);
    for (size_t n=0; n<m3.size(); ++n) assert(a.rx(Bytes(m3.begin(),m3.begin()+n))==Result::Rejected);
    for (unsigned pos : {5,6,8,17,81,98,99}) {
        auto bad = m3;
        bad[pos] ^= 0x40;
        assert(a.rx(bad)==Result::Rejected);
    }
    assert(a.rx(a.key(1))==Result::Rejected);
    assert(a.rx(a.key(2,false,1,0xaa,true))==Result::Rejected);
    assert(a.rx(a.key(2,false,1,0xaa,false,true))==Result::Rejected);
    assert(a.rx(a.key(2,false,1,0xaa,false,false,true))==Result::Rejected);
    assert(!a.w.installed && !a.inserts);
    a.send = false;
    assert(a.rx(m3)==Result::Pending && !a.inserts);
    a.send = true;
    assert(a.rx(m3)==Result::Authorized && a.w.installed);
    assert(a.w.acceptPn(false,0,0,10) && a.w.acceptPn(false,0,4,1));
    assert(a.w.acceptPn(false,0,16,1) && !a.w.acceptPn(false,0,16,1));
    assert(!a.w.acceptPn(false,0,17,50) && !a.w.acceptPn(false,0,3,Exchange::MaxPn+1));
    assert(!a.w.acceptPn(true,1,0,7) && a.w.acceptPn(true,1,0,8));
    assert(a.rx(m3)==Result::Reply && a.rx(a.key(3))==Result::Reply);
    assert(!a.w.acceptPn(false,0,0,10) && !a.w.acceptPn(true,1,0,8));
    assert(a.inserts==2 && a.resets==1);
    const auto g1 = a.key(4,true,2,0xbb);
    assert(a.rx(g1)==Result::Rejected);
    a.send=false;
    assert(a.rx(g1,true)==Result::Pending && a.inserts==3 && a.clears==0);
    a.send=true;
    assert(!a.w.acceptPn(true,1,0,8) && a.w.acceptPn(true,1,0,9));
    assert(a.w.retireGroup(a,Exchange::GroupGraceNs-1) && a.clears==0);
    assert(!a.w.acceptPn(true,2,0,7) && a.w.acceptPn(true,2,0,12));
    assert(!a.w.acceptPn(true,1,0,10));
    assert(a.w.retireGroup(a,0) && a.clears==1);
    assert(a.rx(g1,true)==Result::Reply && a.encrypted && a.last[6]==2);
    assert(a.rx(a.key(4,true,2,0xcc),true)==Result::Rejected);
    assert(a.rx(a.key(5,true,2,0xbb),true)==Result::Group);
    assert(!a.w.acceptPn(true,2,0,12) && a.inserts==3 && a.w.groupCount==1);
    assert(a.rx(a.key(6,true,1,0xaa),true)==Result::Rejected);
    assert(a.rx(a.key(6,true,1,0xbb),true)==Result::Rejected);
    assert(a.rx(a.key(6),true)==Result::Rejected);
    assert(a.rx(a.key(6,true,2,0xcc),true)==Result::Group && a.inserts==4 && a.clears==1);
    a.challenge(7,0x44);
    assert(a.rx(a.first)==Result::Rejected && a.w.installed);
    a.first[5] = 2; // hostapd Secure bit during PTK rotation
    assert(a.rx(a.first,true)==Result::Reply && a.encrypted && !a.held);
    assert(a.last[5]==3 && a.last[6]==10);
    a.first[5] = 0;
    assert(a.rx(a.key(8,false,2,0xcc))==Result::Rejected);
    assert(a.w.acceptPn(true,2,0,21));
    a.drain=false;
    assert(a.rx(a.key(8,false,2,0xcc),true)==Result::Pending && a.held && a.inserts==4);
    assert(a.w.finish(a)==Result::Pending);
    assert(!a.w.acceptPn(false,0,0,1));
    a.drain=true;
    assert(a.w.finish(a)==Result::Rekeyed && !a.held && a.inserts==5 && a.resets==2);
    assert(a.w.acceptPn(false,0,0,1) && !a.w.acceptPn(true,2,0,21));
    assert(a.rx(a.key(8,false,2,0xcc),true)==Result::Reply && a.resets==2);
    assert(a.rx(a.key(9,true,3,0xdd),true)==Result::Group);
    a.w.clear();
    assert(!a.w.installed && !a.w.acceptPn(false,0,0,2));
    const auto* raw = reinterpret_cast<const uint8_t*>(&a.w);
    for (size_t i=0;i<sizeof(a.w);++i) assert(raw[i]==0);
    a.w.start();
    a.challenge(1,0x33);
    assert(a.rx(a.first)==Result::Reply && a.rx(m3)==Result::Authorized);
    for (unsigned fail : {1,4}) {
        Fixture b;
        b.failSlot=fail;
        assert(b.rx(b.first)==Result::Reply && b.rx(b.key(2))==Result::Fatal && !b.w.installed);
    }
    for (unsigned fail : {2,4}) {
        Fixture b;
        b.join();
        b.challenge(3,0x44);
        assert(b.rx(b.first,true)==Result::Reply);
        b.failSlot = fail;
        assert(b.rx(b.key(4,false,2,0xbb),true)==Result::Fatal);
        assert(b.held && b.resets==1 && b.w.phase==Exchange::Phase::Failed);
        assert(b.rx(b.first,true)==Result::Rejected);
    }
    Fixture repeated;
    repeated.join();
    // The fixture's deterministic SNonce reproduces an unchanged PTK.
    repeated.challenge(3,0x33);
    assert(repeated.rx(repeated.first,true)==Result::Fatal);
    assert(repeated.inserts==2 && repeated.resets==1);
    Fixture c;
    c.entropy=false;
    assert(c.rx(c.first)==Result::Fatal && !c.inserts);
    Fixture d;
    d.join(); d.erase=false;
    assert(d.rx(d.key(3,true,2,0xbb),true)==Result::Group);
    assert(!d.w.retireGroup(d,Exchange::GroupGraceNs));
    Fixture e;
    e.join();
    assert(e.rx(e.key(3,true,2,0xbb),true)==Result::Group);
    assert(e.w.retireGroup(e,Exchange::GroupGraceNs) && e.clears==1);
    assert(!e.w.acceptPn(true,1,0,50) && e.w.acceptPn(true,2,0,8));
    assert(e.rx(e.key(3,true,2,0xbb),true)==Result::Reply);
    assert(e.inserts==3 && !e.w.acceptPn(true,2,0,8));
    assert(e.rx(e.key(4,true,1,0xcc),true)==Result::Group);
    assert(e.rx(e.key(5,true,2,0xdd),true)==Result::Group && e.clears==2);
    assert(!e.w.acceptPn(false,0,0,0));
    assert(e.w.acceptPn(false,0,0,Exchange::MaxPn));
    assert(!e.w.acceptPn(false,0,0,1));
    puts("Ethernet WPA2 handshake, retries, PTK/GTK rotation and reconnect passed");
}
