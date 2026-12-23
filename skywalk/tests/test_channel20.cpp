#include "RtwChannel20.hpp"
#include <assert.h>
#include <stdio.h>
#include <map>

int main() {
    // Independent reference points: channel, RF controlled bits, OFDM AGC,
    // SCO low 12 bits, TXDFIR. Includes each transition around a used boundary.
    const uint32_t golden[][5] = {
        {1,0x03001,6,0x9aa,1}, {10,0x0300a,6,0x9aa,1},
        {11,0x0300b,6,0x96a,1}, {12,0x0300c,6,0x96a,1},
        {13,0x0300d,6,0x969,3}, {36,0x13124,1,0x494,3},
        {40,0x13128,1,0x494,3}, {44,0x1312c,1,0x494,3},
        {48,0x13130,1,0x494,3}, {52,0x13134,1,0x493,3},
        {56,0x13138,1,0x453,3}, {64,0x13140,1,0x453,3},
        {100,0x33164,2,0x453,3}, {108,0x3316c,2,0x453,3},
        {112,0x33170,2,0x452,3}, {116,0x33174,2,0x452,3},
        {120,0x33178,2,0x412,3}, {140,0x3318c,2,0x412,3},
        {144,0x33190,2,0x412,3}, {149,0x53195,3,0x412,3},
        {165,0x531a5,3,0x412,3}
    };
    // Exp376 captured A=0x33190, B=0x53190 on channel 144. The former
    // matches rtw88's actual 100..144 band, not its GT_CH140 constant name.
    RtwChannel20 channel144;
    assert(RtwChannel20::make(144,0,0,0,channel144));
    assert(channel144.matchesRF(0x33190));
    assert(!channel144.matchesRF(0x53190));
    assert(channel144.rfValue(0x53190) == 0x33190);
    for (auto previous : kRtwPassiveScanChannels) {
        RtwChannel20 before;
        assert(RtwChannel20::make(previous,0,0,0,before));
        for (const auto &row : golden) {
            RtwChannel20 next;
            assert(RtwChannel20::make(row[0],0,0,0,next));
            std::map<uint32_t,uint32_t> regs;
            for (const auto &f : before.fields) regs[f.address]=0xa5a5a5a5U;
            for (const auto &f : before.fields)
                regs[f.address]=(regs[f.address]&~f.mask)|RtwChannel20::shifted(f);
            const auto old=regs;
            for (const auto &f : next.fields) {
                regs[f.address]=(regs[f.address]&~f.mask)|RtwChannel20::shifted(f);
                assert((regs[f.address]&~f.mask)==(old.at(f.address)&~f.mask));
                assert(RtwChannel20::matches(f,regs[f.address]));
                assert(!RtwChannel20::matches(f,UINT32_MAX));
                assert(!RtwChannel20::matches(f,regs[f.address]^(f.mask&(~f.mask+1))));
            }
            assert(next.rfBits==row[1]);
            assert((regs[0x18ac]&0x1f0)==row[2]*16);
            assert((regs[0x41ac]&0x1f0)==row[2]*16);
            assert((regs[0xc30]&0xfff)==row[3]);
            assert((regs[0x808]&0x70)==row[4]*16);
            bool five=row[0]>14;
            assert((regs[0x1a14]&0x300)==(five?0x300U:0));
            assert((regs[0x1a9c]&0x100000)==(five?0:0x100000U));
            assert((regs[0x454]&0x80)==(five?0x80U:0));
            assert((regs[0x1a80]&0x40000)==(five?0x40000U:0));
            assert((regs[0x1c80]&0x3f000000)==(five?0x22000000U:0x0f000000U));
            for (uint32_t seed : {0U,0xfffffU,0x5a5a5U,0xa5a5aU}) {
                uint32_t rf=next.rfValue(before.rfValue(seed));
                assert((rf&~0x733ffU)==(seed&~0x733ffU));
                assert(next.matchesRF(rf));
                for (uint32_t bit=1;bit<=0x40000;bit<<=1)
                    if (bit&0x733ff) assert(!next.matchesRF(rf^bit));
            }
            assert(!next.matchesRF(0xfffff));
            assert(!next.matchesRF(UINT32_MAX));
        }
    }
    RtwChannel20 value;
    for (uint32_t channel=0;channel<256;++channel) {
        bool allowed=false;
        for (uint8_t c : kRtwPassiveScanChannels) allowed|=c==channel;
        assert(RtwChannel20::make(channel,0,0,0,value)==allowed);
        assert(!RtwChannel20::make(channel,0,1,0,value));
        assert(!RtwChannel20::make(channel,0,2,0,value));
        assert(!RtwChannel20::make(channel,0,0,1,value));
        assert(!RtwChannel20::make(channel,0x2000,0,0,value));
    }
    assert(!RtwChannel20::make(1,1,0,0,value));
    puts("20 MHz channel tests: 798 reference transitions, RF/BB readback faults, invalid inputs passed");
}
