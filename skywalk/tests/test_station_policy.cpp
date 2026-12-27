#include "RtwStationPolicy.hpp"
#include "RtwPassiveScan.hpp"
#include "RtwScanCompletion.hpp"
#include "RtwWlanTypes.hpp"
#include "RtwTxPower.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

struct PowerIO {
    unsigned corrupt = 255, rate = 0, writes = 0;
    uint32_t registers[4] = {};
    uint8_t diff[64] = {};
    bool enabled = false;
    void sync() {}
    unsigned index(unsigned reg) {
        assert(reg == 0x18e8 || reg == 0x41e8 || reg == 0x18a0 || reg == 0x41a0);
        return 2*(reg > 0x4000) + ((reg & 255) == 0xa0);
    }
    uint32_t read(unsigned reg) {
        if (reg != 0x2de8) return registers[index(reg)];
        assert(enabled && (rate < 28 || (rate >= 44 && rate <= 63)));
        return diff[rate] ^ unsigned(corrupt == rate);
    }
    void masked(unsigned reg, unsigned mask, unsigned value) {
        if (reg == 0x1c7c && mask == (1U<<23)) enabled = value;
        else if (reg == 0x1c7c) { assert(!enabled && mask == 0x7f000000); rate = value; }
        else if (reg == 0x1c90) assert(mask == (1U<<15) && !value);
        else {
            bool cck = (reg & 255) == 0xa0;
            assert(mask == (cck ? 0x7f0000U : 0x1fc00U));
            registers[index(reg)] = value << (cck ? 16 : 10);
        }
    }
    void write(unsigned reg, unsigned value) {
        assert(reg >= 0x3a00 && (reg <= 0x3a18 || reg >= 0x3a2c) && reg <= 0x3a3c && !(reg % 4));
        ++writes;
        for (unsigned i=0; i<4; ++i) diff[reg-0x3a00+i] = uint8_t(value >> (i*8));
    }
};

int main() {
    using namespace RtwStationPolicy;
    constexpr uint32_t chip = 0x0c493d39;
    assert(qualifiedSilicon(chip));
    assert(!qualifiedSilicon(UINT32_MAX) && !qualifiedSilicon(0));
    for (uint32_t cut = 0; cut < 16; ++cut)
        assert(qualifiedSilicon((chip & ~0xf000U) | cut << 12) == (cut == 3));
    assert(!qualifiedSilicon(chip & ~(1U << 27)) && !qualifiedSilicon(chip | (1U << 23)));
    for (unsigned ch = 0; ch < 256; ++ch) {
        const bool five = (ch >= 36 && ch <= 48 && !(ch % 4)) || (ch >= 149 && ch <= 165 && ch % 4 == 1);
        assert(allows(ch) == ((ch >= 1 && ch <= 13) || five));
        if (allows(ch)) assert(rtwChannelFlags20(ch) == (five ? 0x12 : 0x0a));
    }
    RtwPassiveScan::Plan plan;
    uint8_t request[RtwPassiveScan::WirePrefixBytes] = {};
    assert(RtwPassiveScan::decode(request, sizeof(request), plan));
    plan.restrictToStationChannels();
    assert(plan.count == 22 && plan.contains(11) && plan.contains(12) && plan.contains(36) && plan.contains(165));
    for (auto home : Channels) {
        auto visits = plan;
        visits.connectedVisits(home,0);
        assert(visits.count == 21 && !visits.contains(home) && visits.dwellMS == 32);
        assert(plan.contains(home));
        visits.connectedVisits(home,12);
        assert(visits.dwellMS == 12 && visits.count == 21);
        assert(RtwPassiveScan::awayTime(UINT32_MAX) == 32);
    }
    plan.channels[0] = 13; plan.channels[1] = 52; plan.count = 2;
    plan.restrictToStationChannels(code('U','S'));
    assert(!plan.count);
    const uint16_t us = code('U','S');
    assert(ceiling(42,2,code('D','Z'))==23);
    assert(etsiWmm(36,code('D','E')) && !etsiWmm(36,us));
    assert(indoorOnly(36,code('R','U')) && !indoorOnly(36,us));
    const uint8_t noCountry[] = {3,1,6};
    assert(!admitsBSS(nullptr, 0, 6, us));
    assert(admitsBSS(noCountry, sizeof(noCountry), 6, 0));
    assert(admitsBSS(noCountry, sizeof(noCountry), 6, us));
    std::vector<uint8_t> good = {3,1,6,7,6,'R','U',' ',1,11,20};
    auto admits = [](const std::vector<uint8_t> &ies, uint8_t ch, uint16_t country = 0) {
        return admitsBSS(ies.data(), ies.size(), ch, country);
    };
    // Regulatory triplet from the Exp411 capture, without the AP identity.
    const std::vector<uint8_t> global = {3,1,11,7,6,'R','U',0x04,1,13,23,42,1,0};
    assert(admits(global,11) && admits(global,11,us) && !admits(global,12,us));
    for (unsigned env = 0; env < 256; ++env) {
        auto withEnv = global;
        withEnv[7] = static_cast<uint8_t>(env);
        assert(admits(withEnv,11) == (env == 4 || env == ' ' || env == 'I' || env == 'O'));
    }
    auto restricted = global;
    restricted[9] = 10;
    assert(!admits(restricted,11) && !admits(restricted,11,us));
    restricted = global;
    restricted[5] = 'X';
    assert(admits(restricted,11));
    assert(admits(good, 11) && admits(good, 6, us) && !admits(good, 12, us));
    assert(!admits(good, 6, code('X','X')));
    for (unsigned end = 0; end < good.size(); ++end) assert(admitsBSS(good.data(),end,6,0) == (end == 3));
    for (unsigned i : {4,5,6,7,8,9}) {
        auto bad = good; bad[i] = 0;
        assert(!admits(bad, 6, us));
    }
    auto bad = good; bad[9] = 255; assert(!admits(bad, 6));
    bad = good; bad[9] = 5; assert(!admits(bad, 6, us));
    bad = good; bad.push_back(7); assert(!admits(bad, 6));
    bad = good; bad.insert(bad.end(),good.begin()+3,good.end()); assert(!admits(bad, 6));
    good[4] = 10; good.insert(good.end(),{36,4,20,0}); assert(admits(good, 6));
    good.back() = 1; assert(!admits(good, 6));
    const std::vector<uint8_t> both = {7,10,'U','S',' ',36,4,20,149,5,20,0};
    assert(admits(both,36,us) && admits(both,48,us) && admits(both,165,us));
    assert(!admits(both,36) && admits(both,36,code('D','E')) && !admits(both,52,us));
    // Observed lower-band Country IE. The AP cannot select the FCC profile.
    const uint16_t ru = code('R','U');
    assert(countryChannel(40,ru,ru) && countryChannel(149,us,us));
    assert(countryChannel(149,us,ru) && !countryChannel(149,code('J','P'),us));
    assert(!countryChannel(52,ru,ru) && !countryChannel(40,us,0));
    // Observed Country elements from two radios on the same site.
    const std::vector<uint8_t> db24 = {7,6,'D','B',' ',1,14,20};
    const std::vector<uint8_t> db5 = {7,6,'D','B',' ',36,24,20};
    assert(admits(db24,2,ru) && admits(db5,40,ru));
    assert(fallbackCountry(0,0xffff) == us && fallbackCountry(0,0) == us);
    assert(fallbackCountry(0,ru) == ru && fallbackCountry(ru,us) == ru);
    assert(fallbackCountry(World,ru) == World && fallbackCountry(code('D','B'),ru) == World);
    for (auto cc : {fallbackCountry(0,0xffff),fallbackCountry(ru,0xffff)}) {
        assert(admits(db5,40,cc) && admits(db24,2,cc));
        const Width block{42,2,2};
        assert(block.allowed(40,cc) && block.dataSC() == 0xa2);
    }
    assert(!admits(db5,40,World));
    assert(admits(db24,2) && !admits(db5,40) && !knownCountry(code('D','B')));
    assert(admits(db24,12,ru) && !admits(db5,52,ru) && !admits(db5,149,ru));
    assert(!admits(db24,40,ru) && !admits(db5,2,ru));
    auto badDb = db5;
    badDb[7] = 0;
    assert(!admits(badDb,40,ru));
    badDb = db5; badDb[4] = 'O';
    assert(!admits(badDb,40,ru));
    badDb = db5; badDb.insert(badDb.end(), db5.begin(), db5.end());
    assert(!admits(badDb,40,ru));
    std::vector<uint8_t> lower = {7,6,'U','S',' ',36,17,23};
    assert(admits(lower,36,ru) && admits(lower,48,ru));
    assert(!admits(lower,36) && !admits(lower,52,ru) && admits(both,149,ru));
    lower[7] = 10;
    uint8_t cap = 0;
    assert(admitsBSS(lower.data(),lower.size(),36,ru,&cap) && cap == 10);
    lower[7] = 23;
    lower[4] = 'O';
    assert(!admits(lower,36,ru));
    lower[4] = ' ';
    lower[5] = 40;
    assert(!admits(lower,36,ru));
    auto wrong = both;
    wrong[5] = 37;
    assert(!admits(wrong,40,us));
    assert(!admits(global,36,us) && !admits(good,36,us));
    RtwTxPower::Efuse board = {};
    for (auto &path : board.path) {
        for (auto &base : path.base) base = 80;
        path.delta = 2;
    }
    for (auto &path : board.low) {
        for (auto &base : path.base) base = 80;
        for (auto &base : path.cck) base = 82;
    }
    board.path[1].base[0] = 86;
    RtwTxPower p = {};
    for (auto ch : Channels) assert(RtwTxPower::make(board, ch, us, p) == (ch != 12 && ch != 13));
    assert(RtwTxPower::make(board, 36, us, p) && p.ref[0] == 80 && p.ref[1] == 86);
    assert(p.diff[0] == 0x7e && p.diff[15] == 0 && p.diff[16] == 0x78);
    assert(!RtwTxPower::make(board, 52, us, p));
    for (auto cc : {code('D','E'),code('R','U'),code('F','R'),code('G','B'),code('C','A'),code('J','P')}) {
        std::vector<uint8_t> indoor = {7,6,uint8_t(cc),uint8_t(cc >> 8),'I',36,4,20};
        for (uint8_t ch : {36,40,44,48}) {
            assert(admits(indoor,ch,cc) && RtwTxPower::make(board,ch,cc,p));
            const bool jp = cc == code('J','P');
            assert(p.ref[0] == 78 && p.diff[15] == 0);
            assert(p.diff[0] == ((jp && ch == 36) ? 0x72 : 0x74));
            assert(p.diff[16] == (jp ? 0x68 : 0x5c));
        }
        indoor[4] = 'O';
        assert(admits(indoor,36,cc) == !indoorOnly(36,cc));
        assert(!RtwTxPower::make(board,52,cc,p));
    }
    assert(!RtwTxPower::make(board,36,0,p));
    RtwTxPowerState state;
    PowerIO io;
    assert(state.apply(io,board,6,us,p) && io.writes==7);
    assert(!state.apply(io,board,52,us,p) && io.writes==7);
    assert(state.apply(io,board,36,us,p) && io.writes==18 && p.ref[1]==86);
    assert(state.apply(io,board,149,us,p) && io.writes==29 && !io.enabled);
    for (unsigned r : {4,19,27,44,63}) {
        io.corrupt = r;
        assert(!state.apply(io,board,40,us,p) && !io.enabled);
    }
    io.corrupt = 0;
    assert(!state.apply(io,board,6,us,p));
    io.corrupt = 255;
    assert(state.apply(io,board,6,us,p) && !io.enabled && p.cck[0]==82);
    assert(state.apply(io,board,40,ru,p,{42,2,2}));
    assert(p.ref[0] == 78 && p.ref[1] == 81);
    assert(state.apply(io,board,36,us,p,{42,2,4}) && p.ref[0] == 80 && p.ref[1] == 83);
    assert(state.apply(io,board,149,us,p,{155,2,4}));
    assert(!state.apply(io,board,165,us,p,{155,2,4}));
    assert(state.apply(io,board,13,ru,p,{11,1,1}));
    assert(!state.apply(io,board,13,us,p,{11,1,1}));
    assert(!state.apply(io,board,11,us,p,{13,1,2}));
    assert(normalize('r','u') == ru && !profile(code('D','B')));
    assert(state.apply(io,board,149,code('D','E'),p,{155,2,4}));
    assert(p.ref[0] == 44 && p.diff[16] == 0x5c);
    // 10 dBm is 40 in the type0 units, below the US cap on channel 36.
    assert(RtwTxPower::make(board,36,us,p,{},10) && p.ref[0] == 56);
    assert(!RtwTxPower::make(board,36,us,p,{},0));
    unsigned countries = 0, qualified = 0;
    for (const auto &row : RtwStationRules::Countries) {
        auto country = code(row.cc[0],row.cc[1]);
        assert(profile(country)==&row);
        ++countries;
        unsigned count = 0;
        bool seen[3][256][4] = {};
        channelInfo(country,[&](uint8_t ch, Width width) {
            const unsigned spec = width.appleSpec(), side = (spec>>8)&7;
            const unsigned bw = ((spec>>11)&7)-2;
            assert(bw == width.bw && side < (1U<<bw) && width.valid(ch));
            assert((spec&255) - 2*((1U<<bw)-1) + 4*side == ch);
            assert((spec>>14) == (ch > 14 ? 3U : 0U));
            assert(!seen[bw][spec&255][side]);
            seen[bw][spec&255][side] = true;
            if (bw || country != World) assert(width.allowed(ch,country));
            if (width.allowed(ch,country)) {
                assert(RtwTxPower::make(board,ch,country,p,width));
                ++qualified;
            }
            ++count;
        });
        assert(count <= 56);
        if (country == ru) assert(count == 56);
        for (auto ch : Channels) {
            if (!ceiling(ch,0,country)) assert(!RtwTxPower::make(board,ch,country,p));
            for (uint8_t i=1; i<=4; ++i) {
                Width w{uint8_t(ch < 100 ? 42 : 155),2,i};
                if (w.allowed(ch,country)) assert(w.valid(ch) && ceiling(ch,0,country));
            }
        }
    }
    assert(countries == 183 && qualified == 9161);
    for (unsigned a='A'; a<='Z'; ++a) for (unsigned b='A'; b<='Z'; ++b) {
        auto tagged = db5;
        tagged[2] = a; tagged[3] = b;
        assert(admits(tagged,40,ru) && !admits(tagged,40,World));
    }
    board.path[0].base[10] = 0xff;
    assert(!RtwTxPower::make(board, 149, us, p) && RtwTxPower::make(board, 161, us, p));
    board.path[1].delta2 = 0xff;
    assert(!RtwTxPower::make(board, 36, us, p));
    board.path[1].delta2 = 0x08;
    board.path[1].base[0] = 2;
    assert(!RtwTxPower::make(board, 36, us, p));
    Power power;
    assert(power.wantsRadio(false) && !power.wantsRadio(true));
    power.requested = false;
    for (bool awake : {false,true,false,true}) {
        power.awake = awake;
        assert(!power.wantsRadio(false));
    }
    power.awake = false;
    power.requested = true;
    assert(!power.wantsRadio(false));
    power.awake = true;
    assert(power.wantsRadio(false));
    PendingPower pm;
    assert(!pm.pending());
    pm.post(false);
    assert(pm.take(false, false) == PendingPower::None && pm.pending()); // Before start finishes.
    assert(pm.take(true, false) == PendingPower::Down);
    assert(pm.take(true, false) == PendingPower::None); // Coalesced startup callback.
    for (unsigned i = 0; i < 15; ++i) {
        power.requested = (i & 1) != 0;
        for (bool up : {false, true}) {
            pm.post(up);
            auto request = pm.take(true, false);
            assert(request == (up ? PendingPower::Up : PendingPower::Down));
            power.awake = request == PendingPower::Up;
            assert(power.wantsRadio(false) == (up && power.requested));
            assert(!pm.pending() && pm.take(true, true) == PendingPower::None);
        }
    }
    pm.post(false);
    assert(pm.take(false, false) == PendingPower::None);
    assert(pm.take(false, true) == PendingPower::Down); // Stop during startup.
    assert(!pm.pending() && pm.take(false, true) == PendingPower::None);
    RtwScanCompletion scan;
    RtwScanCompletion::Delivery delivery;
    assert(scan.schedule(5,0,false) && scan.takeDue(5,delivery));
    scan.stop(); scan.restart();
    assert(!scan.isCurrent(delivery) && scan.schedule(50,0,false));
    scan.deliveryFailed(delivery);
    assert(!scan.takeDue(49,delivery) && scan.takeDue(50,delivery));
    puts("Station policy: cut/RF, passive channels, country IE, deferred PM, user-off through sleep and scan restart passed.");
}
