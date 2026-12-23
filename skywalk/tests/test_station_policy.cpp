#include "RtwStationPolicy.hpp"
#include "RtwPassiveScan.hpp"
#include "RtwScanCompletion.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace RtwStationPolicy;
    constexpr uint32_t chip = 0x0c493d39;
    assert(qualifiedSilicon(chip));
    assert(!qualifiedSilicon(UINT32_MAX) && !qualifiedSilicon(0));
    for (uint32_t cut = 0; cut < 16; ++cut)
        assert(qualifiedSilicon((chip & ~0xf000U) | cut << 12) == (cut == 3));
    assert(!qualifiedSilicon(chip & ~(1U << 27)) && !qualifiedSilicon(chip | (1U << 23)));
    for (unsigned ch = 0; ch < 256; ++ch) assert(allows(ch) == (ch >= 1 && ch <= 11));
    RtwPassiveScan::Plan plan;
    uint8_t request[RtwPassiveScan::WirePrefixBytes] = {};
    assert(RtwPassiveScan::decode(request, sizeof(request), plan));
    plan.restrictToStationChannels();
    assert(plan.count == 11 && plan.contains(11) && !plan.contains(12) && !plan.contains(36));
    plan.channels[0] = 13; plan.channels[1] = 149; plan.count = 2;
    plan.restrictToStationChannels();
    assert(!plan.count);
    const uint16_t us = code('U','S');
    const uint8_t noCountry[] = {3,1,6};
    assert(!admitsBSS(nullptr, 0, 6, us));
    assert(!admitsBSS(noCountry, sizeof(noCountry), 6, 0));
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
    assert(!admits(restricted,11));
    assert(admits(good, 11) && admits(good, 6, us) && !admits(good, 12, us));
    assert(!admits(good, 6, code('X','X')));
    for (unsigned end = 0; end < good.size(); ++end) assert(!admitsBSS(good.data(), end, 6, 0));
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
