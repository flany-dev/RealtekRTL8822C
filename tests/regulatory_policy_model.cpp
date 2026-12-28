#include <cassert>
#include <cstdint>
#include <initializer_list>

#include "RtwStationSpectrum.hpp"
#include <cstring>
#include <cstdio>

using namespace RtwRegulatoryPolicy;

int main() {
    CountryProfile profile = {};
    assert(lookupCountry("US", &profile) == LookupResult::Supported);
    assert(profile.powerDomain2GHz == PowerDomain::Fcc);
    assert(profile.powerDomain5GHz == PowerDomain::Fcc);
    assert(profile.dfsRegion == DfsRegion::Fcc);

    assert(lookupCountry("CA", &profile) == LookupResult::Supported);
    assert(profile.powerDomain5GHz == PowerDomain::IndustryCanada);
    assert(profile.dfsRegion == DfsRegion::Fcc);
    assert(lookupCountry("DE", &profile) == LookupResult::Supported);
    assert(profile.powerDomain5GHz == PowerDomain::Etsi);
    assert(profile.dfsRegion == DfsRegion::Etsi);
    assert(lookupCountry("JP", &profile) == LookupResult::Supported);
    assert(profile.powerDomain5GHz == PowerDomain::JapanMkk);
    assert(profile.dfsRegion == DfsRegion::Japan);

    assert(lookupCountry("RU", &profile) == LookupResult::Supported);
    assert(profile.powerDomain5GHz == PowerDomain::Etsi);
    assert(profile.dfsRegion == DfsRegion::Unset);
    assert(lookupCountry("00", &profile) == LookupResult::UnsupportedRegion);
    assert(profile.powerDomain5GHz == PowerDomain::Unknown);
    assert(lookupCountry("ZZ", &profile) == LookupResult::UnsupportedRegion);
    assert(lookupCountry("us", &profile) == LookupResult::InvalidCode);
    assert(lookupCountry("USA", &profile) == LookupResult::InvalidCode);
    assert(lookupCountry(nullptr, &profile) == LookupResult::InvalidCode);

    for (uint16_t channel : {1, 6, 11, 12, 13})
        assert(classifyChannel(channel) == ChannelClass::TwoGHz);
    assert(classifyChannel(14) == ChannelClass::Unsupported);
    for (uint16_t channel : {36, 40, 44, 48, 149, 153, 157, 161, 165})
        assert(classifyChannel(channel) == ChannelClass::FiveGHzNonDfs);
    for (uint16_t channel : {52, 56, 60, 64, 100, 104, 108, 112,
                             116, 120, 124, 128, 132, 136, 140, 144}) {
        assert(classifyChannel(channel) == ChannelClass::FiveGHzDfs);
        assert(requiresDfs(channel));
    }
    for (uint16_t channel : {0, 49, 68, 96, 145, 148, 166, 177}) {
        assert(classifyChannel(channel) == ChannelClass::Unsupported);
        assert(!requiresDfs(channel));
    }

    Evaluation decision = evaluate("US", 36);
    assert(decision.regionResult == LookupResult::Supported);
    assert(decision.powerDomain == PowerDomain::Fcc);
    assert(decision.disposition ==
           TxDisposition::RequiresRegionalAndPowerValidation);

    decision = evaluate("US", 52);
    assert(decision.channelClass == ChannelClass::FiveGHzDfs);
    assert(decision.disposition == TxDisposition::RequiresRegionalAndPowerValidation);

    decision = evaluate("RU", 100);
    assert(decision.dfsRegion == DfsRegion::Unset);
    assert(decision.disposition == TxDisposition::ReceiveOnlyCurrentScope);

    decision = evaluate("RU", 1);
    assert(decision.powerDomain == PowerDomain::Etsi);
    assert(decision.disposition ==
           TxDisposition::RequiresRegionalAndPowerValidation);

    decision = evaluate("00", 36);
    assert(decision.regionResult == LookupResult::UnsupportedRegion);
    assert(decision.powerDomain == PowerDomain::Unknown);
    assert(decision.disposition == TxDisposition::DeniedUnknownRegion);

    decision = evaluate("US", 68);
    assert(decision.disposition == TxDisposition::DeniedUnsupportedChannel);
    ChannelPlan plan = {};
    assert(lookupCountry("US", &profile) == LookupResult::Supported);
    assert(hasDfsChannels(profile,0));
    assert(!passiveChannel(profile,36));
    for (unsigned center : {42,58,106,122,138,155}) {
        for (int delta : {-6,-2,2,6}) {
            const unsigned primary = unsigned(int(center)+delta);
            for (unsigned rfe : {0,5,6}) {
                assert(plan5GHz(profile,primary,center,2,rfe,0,plan));
                assert(plan.index == (delta == -6 ? 4 : delta == -2 ? 2 : delta == 2 ? 1 : 3));
                assert(plan.passive == (center != 42 && center != 155));
                assert(plan.passive == passiveChannel(profile,primary));
                assert(plan.group == (center==42 ? 0 : center==58 ? 2 : center==106 ? 4 :
                                      center==122 ? 6 : center==138 ? 8 : 10));
            }
        }
    }
    assert(plan5GHz(profile,100,106,2,0,0,plan));
    assert(plan.limits[0]==4 && plan.limits[1]==-6 && plan.limits[2]==-10 &&
           plan.limits[3]==-6 && plan.limits[4]==-14);
    assert(plan5GHz(profile,100,106,2,5,0,plan));
    assert(plan.limits[0]==0 && plan.limits[4]==-16);
    assert(!plan5GHz(profile,100,102,2,0,0,plan));
    assert(!plan5GHz(profile,100,106,1,0,0,plan));
    assert(!plan5GHz(profile,104,106,1,0,0,plan));
    assert(!plan5GHz(profile,104,106,3,0,0,plan));
    assert(!plan5GHz(profile,100,106,2,7,0,plan));
    assert(!plan5GHz(profile,100,106,2,0,255,plan));
    assert(!plan5GHz(profile,165,163,1,0,0,plan));
    assert(plan5GHz(profile,100,106,2,0,0,plan));
    const uint8_t country[] = {7,6,'U','S',' ',100,12,16,32,1,3};
    ApPower power = {};
    assert(parsePower(country,sizeof(country),104,power));
    assert(!parsePower(country,sizeof(country),52,power));
    assert(parsePower(country,sizeof(country),104,power) && applyPower(power,plan));
    assert(plan.dbm == 13 && plan.limits[0] == -16 && plan.limits[3] == -12);
    const uint8_t split[] = {7,10,'U','S','I',100,2,22,108,2,12,0,32,1,2};
    assert(parsePower(split,sizeof(split),100,power));
    ChannelPlan splitPlan = {};
    assert(plan5GHz(profile,100,106,2,0,0,splitPlan) && applyPower(power,splitPlan));
    assert(splitPlan.dbm==10);
    const uint8_t narrow[] = {7,6,'U','S','I',100,2,22};
    assert(parsePower(narrow,sizeof(narrow),100,power));
    assert(plan5GHz(profile,100,106,2,0,0,splitPlan) && !applyPower(power,splitPlan));
    assert(plan5GHz(profile,100,102,1,0,0,splitPlan) && applyPower(power,splitPlan));
    const uint8_t duplicate[] = {32,1,0,32,1,4};
    assert(!parsePower(duplicate,sizeof(duplicate),104,power));
    uint8_t board[768] = {};
    PowerTable tx = {};
    assert(!tx.calculate(plan, board, 2));
    for (unsigned offset : {0x22,0x4c}) {
        memset(board+offset,80,14);
        board[offset+5] = 84;
    }
    assert(tx.calculate(plan,board,2));
    assert(tx.reference[0] == 70 && tx.reference[1] == 70);
    board[0x4c+5] = 255;
    assert(!tx.calculate(plan,board,2) && tx.calculate(plan,board,1));
    board[0x4c+5] = 84;
    board[0x22+20] = 255;
    assert(!tx.calculate(plan,board,1));
    board[0x22+20] = 0;
    const uint8_t csa[] = {37,3,1,100,3,60,4,1,121,100,3,62,1,1,196,5,194,3,1,106,0};
    Switch change = {};
    assert(change.parse(csa,sizeof(csa)) && change.present && change.count==3 && change.mode==1);
    assert(change.allowed(profile,0));
    assert(change.matches(100,5,1,106));
    assert(!change.matches(104,5,1,106) && !change.matches(100,7,1,106));
    assert(!change.matches(100,5,1,122) && !change.matches(100,5,0,0));
    change.opClass = 115;
    assert(!change.allowed(profile,0));
    change.opClass = 128;
    assert(change.allowed(profile,0));
    change.secondary = 3;
    assert(!change.allowed(profile,0));
    assert(switchDeadline(100,3,0)==307200000);
    assert(switchDeadline(100,1,100000000,307200000)==202400000);
    assert(switchDeadline(100,3,100000000,307200000)==307200000);
    assert(!switchDeadline(100,0,0) && !switchDeadline(1000,31,0));
    assert(fifoEmpty(0x00400040) && !fifoEmpty(0x003f0040));
    assert(!fifoEmpty(0xffffffff) && !fifoEmpty(0));
    for (unsigned n : {1,2,3,4,6,7,8,9,10,12,13,15,16,17,18,19,20}) {
        change = {};
        assert(!change.parse(csa,n));
    }
    const uint8_t implicitWide[] = {60,4,1,128,104,3};
    change = {};
    assert(change.parse(implicitWide,sizeof(implicitWide)) && change.allowed(profile,0));
    assert(change.matches(104,7,1,106) && !change.matches(104,5,1,106));
    assert(!change.matches(104,7,1,122) && !change.matches(104,7,0,0));
    change.opClass = 123;
    assert(change.allowed(profile,0) && !change.matches(104,5,0,0));
    assert(change.matches(104,7,0,0));
    assert(waitForDestination(true,600000000000ULL));
    assert(!waitForDestination(true,610000000000ULL));
    assert(!waitForDestination(false,5000000000ULL));
    const uint8_t conflicting[] = {37,3,1,100,3,60,4,1,121,104,3};
    change = {};
    assert(!change.parse(conflicting,sizeof(conflicting)));
    change = {};
    assert(change.accept(0,100,0) && change.allowed(profile,5));
    assert(lookupCountry("RU",&profile)==LookupResult::Supported);
    assert(!change.allowed(profile,0));
    assert(!plan5GHz(profile,128,128,0,0,0,plan));
    // ETSI type0 has no channel 144 or center 138 power limits, even
    // where wireless-regdb permits that occupied bandwidth.
    assert(!plan5GHz(profile,132,138,2,0,0,plan));
    assert(!plan5GHz(profile,144,144,0,0,0,plan));
    assert(plan5GHz(profile,132,134,1,0,0,plan) && plan.indoor && plan.passive);
    assert(plan5GHz(profile,52,58,2,0,0,plan) && plan.indoor && plan.passive);
    assert(!applyPower({127,0,true},plan));
    const uint8_t foreignCountry[] = {7,6,'U','S',' ',52,4,18,32,1,2};
    const uint8_t vendorCountry[] = {7,6,'D','B',' ',52,4,18,32,1,2};
    for (const auto* ie : {foreignCountry, vendorCountry}) {
        assert(parsePower(ie, sizeof(foreignCountry), 52, power));
        assert(plan5GHz(profile,52,58,2,0,0,plan) && applyPower(power,plan));
        assert(plan.dbm == 16 && plan.passive && plan.indoor);
        assert(!plan5GHz(profile,100,106,2,0,0,plan));
    }
    const uint8_t usMidBand[] = {7,6,'U','S',' ',100,4,30};
    assert(parsePower(usMidBand,sizeof(usMidBand),100,power));
    assert(!plan5GHz(profile,100,106,2,0,0,plan));
    assert(lookupCountry("DB",&profile)==LookupResult::UnsupportedRegion);
    assert(!plan5GHz(profile,52,58,2,0,0,plan));
    assert(lookupCountry("DE",&profile)==LookupResult::Supported);
    assert(!plan5GHz(profile,132,138,2,0,0,plan));
    assert(plan5GHz(profile,132,134,1,0,0,plan) && plan.etsiWmm);
    uint8_t aifs = 1, cwMin = 0, cwMax = 2;
    uint16_t txop = 500;
    constrainEdca(0,aifs,cwMin,cwMax,txop);
    assert(aifs == 3 && cwMin == 4 && cwMax == 10 && txop == 187);
    constrainEdca(3,aifs,cwMin,cwMax,txop);
    assert(aifs == 3 && cwMin == 4 && cwMax == 10 && txop == 62);
    assert(!plan5GHz(profile,144,144,0,0,0,plan));
    assert(lookupCountry("00",&profile)==LookupResult::UnsupportedRegion);
    assert(!hasDfsChannels(profile,0) && !plan5GHz(profile,52,52,0,0,0,plan));
    assert(lookupCountry("",&profile)==LookupResult::InvalidCode);
    assert(lookupCountry("X",&profile)==LookupResult::InvalidCode);
    unsigned profiles = 0, plans = 0;
    for (char a='A'; a<='Z'; ++a) for (char b='A'; b<='Z'; ++b) {
        const char code[] = {a,b,0};
        if (lookupCountry(code,&profile)!=LookupResult::Supported) continue;
        ++profiles;
        for (unsigned ch=0;ch<=255;ch++) {
            for (unsigned bw=0;bw<=2;bw++) for (int off : {-6,-2,0,2,6}) {
                for (unsigned rfe : {0,5}) {
                    if (!plan5GHz(profile,ch,unsigned(int(ch)+off),bw,rfe,0,plan)) continue;
                    ++plans;
                    assert(plan.dbm && plan.group <= 12 && plan.primary == ch);
                    assert(!requiresDfs(ch) || plan.passive);
                    for (unsigned i=0; i<5; ++i)
                        assert(plan.limits[i] + (i ? 64 : 68) <= plan.dbm * 4);
                }
            }
        }
    }
    assert(profiles==178 && plans>10000);
    printf("Ethernet spectrum policy passed for %u profiles and %u channel plans\n",profiles,plans);
    return 0;
}
