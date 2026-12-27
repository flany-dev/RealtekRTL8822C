#include "RtwRxScanSnapshot.hpp"
#include "RtwRxScanCache.hpp"
#include <atomic>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <zlib.h>

using Bytes = std::vector<uint8_t>;

static void put16(Bytes &bytes, size_t at, uint16_t value) {
    bytes[at] = uint8_t(value);
    bytes[at + 1] = uint8_t(value >> 8);
}

static void put32(Bytes &bytes, size_t at, uint32_t value) {
    put16(bytes, at, uint16_t(value));
    put16(bytes, at + 2, uint16_t(value >> 16));
}

static void ie(Bytes &ies, uint8_t tag, const Bytes &data) {
    assert(data.size() <= 255);
    ies.push_back(tag);
    ies.push_back(uint8_t(data.size()));
    ies.insert(ies.end(), data.begin(), data.end());
}

static Bytes rsn() {
    return {1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4,
            1, 0, 0, 0x0f, 0xac, 2, 0x80, 0};
}

static Bytes commonIEs(uint8_t channel = 6, bool protectedBSS = true) {
    Bytes ies;
    ie(ies, 0, {'N', 'e', 't', 'w', 'o', 'r', 'k', 'i', 'n', 'g'});
    ie(ies, 1, {0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24});
    ie(ies, 3, {channel});
    ie(ies, 50, {0x30, 0x48, 0x60, 0x6c});
    if (protectedBSS) ie(ies, 48, rsn());
    return ies;
}

static Bytes frameFor(const Bytes &ies, uint16_t cap = 0x0411) {
    Bytes frame(36, 0);
    frame[0] = 0x80;
    memset(frame.data() + 4, 0xff, 6);
    const uint8_t bssid[] = {0x02, 0x00, 0x00, 0x00, 0x37, 0x01};
    memcpy(frame.data() + 10, bssid, 6);
    memcpy(frame.data() + 16, bssid, 6);
    put16(frame, 32, 123);
    put16(frame, 34, cap);
    frame.insert(frame.end(), ies.begin(), ies.end());
    return frame;
}

static Bytes slotFor(Bytes frame, unsigned driverInfo = 16, unsigned shift = 3) {
    // Independent FCS oracle; not the implementation under test.
    uint32_t fcs = uint32_t(crc32(0, frame.data(), uInt(frame.size())));
    frame.resize(frame.size() + 4);
    put32(frame, frame.size() - 4, fcs);
    size_t offset = 24 + driverInfo + shift;
    Bytes slot(offset + frame.size(), 0);
    put32(slot, 0, uint32_t(frame.size()) | ((driverInfo / 8) << 16) | (shift << 24));
    memcpy(slot.data() + offset, frame.data(), frame.size());
    return slot;
}

static RtwRxScanResult24G720 accepted(const Bytes &slot) {
    RtwRxScanResult24G720 result;
    RtwRxScanInspection inspection;
    assert(prepareRtwNetworkingRx24G720(slot.data(), slot.size(), result, inspection) ==
           RtwRxScanStatus::Accepted);
    assert(inspection.targetBSSID && inspection.frameBytes >= 40);
    assert(inspection.frameCopied && inspection.fcs == inspection.computedFCS);
    assert(memcmp(inspection.frame, slot.data() + inspection.frameOffset, inspection.frameBytes) == 0);
    assert(result.metadata.flags == 6);
    assert(result.metadata.rssi == 0 && result.metadata.noise == 0 && result.metadata.noise0 == 0);
    assert(result.metadata.ie_len <= sizeof(result.ies));
    assert(memcmp(result.ies, slot.data() + inspection.frameOffset + 36, result.metadata.ie_len) == 0);
    return result;
}

static RtwRxScanInspection rejected(const Bytes &slot, RtwRxScanStatus expected) {
    RtwRxScanResult24G720 result;
    memset(&result, 0x5a, sizeof(result));
    const RtwRxScanResult24G720 before = result;
    RtwRxScanInspection inspection;
    assert(prepareRtwNetworkingRx24G720(slot.data(), slot.size(), result, inspection) == expected);
    assert(memcmp(&result, &before, sizeof(result)) == 0);
    return inspection;
}

static void completeOwnedPayload() {
    Bytes ies = commonIEs();
    ie(ies, 45, Bytes(26, 0));
    Bytes ht(22, 0); ht[0] = 6;
    ie(ies, 61, ht);
    ie(ies, 221, {0, 0x50, 0xf2, 2, 0, 1, 0});
    ie(ies, 221, {0, 0x50, 0xf2, 4, 0x10, 0x11, 0, 3, 'A', 'P', '1'});
    Bytes slot = slotFor(frameFor(ies));
    auto result = accepted(slot);
    memset(slot.data(), 0, slot.size());
    assert(memcmp(result.ies, ies.data(), ies.size()) == 0);
    assert(result.metadata.beacon_int == 123 && result.metadata.cap_info == 0x0411);
    assert(result.metadata.channel == 6 && result.metadata.chan_sw_spec == 0x1006);
    assert(result.metadata.ssid_len == 10 && memcmp(result.metadata.ssid, "Networking", 10) == 0);
    for (size_t i = 10; i < 32; ++i) assert(result.metadata.ssid[i] == 0);
    assert(result.metadata.pad == 0 && result.metadata.pad2 == 0);
}

static void primaryChannelAndProbe() {
    Bytes ies = commonIEs(36);
    Bytes ht(22, 0); ht[0] = 36;
    ie(ies, 61, ht);
    ie(ies, 191, Bytes(12, 0));
    ie(ies, 192, {1, 42, 0, 0xff, 0xff});
    Bytes frame = frameFor(ies); frame[0] = 0x50;
    auto result = accepted(slotFor(frame));
    assert(result.metadata.channel == 36 && result.metadata.chan_sw_spec == 0xd024);
    ies = commonIEs();
    ie(ies, 61, ht);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Channel);
    rejected(slotFor(frameFor(commonIEs(0))), RtwRxScanStatus::Channel);
    rejected(slotFor(frameFor(commonIEs(14))), RtwRxScanStatus::Channel);
    ies = commonIEs(36);
    ies.erase(ies.begin() + 22, ies.begin() + 25); // Omit DS; receive HT primary channel.
    ie(ies, 61, ht);
    result = accepted(slotFor(frameFor(ies)));
    assert(result.metadata.channel == 36);
    ies = commonIEs();
    ies.erase(ies.begin() + 22, ies.begin() + 25);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Channel);
}

static void fullSizePayload() {
    Bytes ies = commonIEs();
    while (ies.size() < 2048) {
        size_t remaining = 2048 - ies.size();
        size_t total = remaining > 257 ? 257 : remaining;
        if (remaining > total && remaining - total < 6) total -= 6;
        assert(total >= 6);
        Bytes vendor(total - 2, 0x55);
        vendor[0] = 0x12; vendor[1] = 0x34; vendor[2] = 0x56; vendor[3] = 0x78;
        ie(ies, 221, vendor);
    }
    auto result = accepted(slotFor(frameFor(ies)));
    assert(result.metadata.ie_len == 2048 && memcmp(result.ies, ies.data(), 2048) == 0);
    ies.push_back(0);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::FrameBounds);
}

static void descriptorAndHeader() {
    Bytes slot = slotFor(frameFor(commonIEs()));
    for (uint32_t bit : {1U << 14, 1U << 15}) {
        Bytes bad = slot; bad[1] |= uint8_t(bit >> 8);
        rejected(bad, RtwRxScanStatus::Descriptor);
    }
    Bytes bad = slot; bad[11] |= 0x10;
    rejected(bad, RtwRxScanStatus::Descriptor);
    bad = slot; put16(bad, 0, 0x3fff);
    rejected(bad, RtwRxScanStatus::FrameBounds);
    bad = slot; bad.back() ^= 1;
    rejected(bad, RtwRxScanStatus::FCS);
    for (size_t end = 0; end < slot.size(); ++end) {
        bad.assign(slot.begin(), slot.begin() + end);
        rejected(bad, RtwRxScanStatus::FrameBounds);
    }
    Bytes frame = frameFor(commonIEs()); frame[16] ^= 2;
    assert(!rejected(slotFor(frame), RtwRxScanStatus::NotTarget).targetBSSID);
    frame = frameFor(commonIEs()); frame[1] = 0x40;
    rejected(slotFor(frame), RtwRxScanStatus::FrameHeader);
    frame = frameFor(commonIEs()); frame[22] = 1;
    rejected(slotFor(frame), RtwRxScanStatus::FrameHeader);
    frame = frameFor(commonIEs()); frame[10] ^= 2;
    rejected(slotFor(frame), RtwRxScanStatus::FrameHeader);
    frame = frameFor(commonIEs()); frame[32] = 0;
    rejected(slotFor(frame), RtwRxScanStatus::FrameHeader);
    rejected(slotFor(frameFor(commonIEs(), 0x12)), RtwRxScanStatus::FrameHeader);
}

static void identityAndTLVs() {
    Bytes ies = commonIEs(); ies[2] = 'n';
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Identity);
    ies = commonIEs(); ies.erase(ies.begin(), ies.begin() + 12);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Identity);
    ies = commonIEs(); ie(ies, 3, {6});
    assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::DuplicateIE).tag == 3);
    ies = commonIEs(); ies.push_back(221);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::TruncatedIE);
    ies.push_back(255);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::TruncatedIE);
    ies = commonIEs(); ie(ies, 45, Bytes(25, 0));
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE);
}

static void protectedNetwork() {
    rejected(slotFor(frameFor(commonIEs(), 1)), RtwRxScanStatus::Security);
    rejected(slotFor(frameFor(commonIEs(6, false))), RtwRxScanStatus::Security);
    accepted(slotFor(frameFor(commonIEs(6, false), 1)));
    for (size_t countOffset : {size_t(6), size_t(12)}) {
        Bytes ies = commonIEs(6, false), data = rsn();
        put16(data, countOffset, 65535); ie(ies, 48, data);
        rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Security);
    }
    Bytes ies = commonIEs(6, false), data = rsn();
    data.push_back(1); data.push_back(0); // PMKID count without its 16 bytes.
    ie(ies, 48, data);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Security);
    ies = commonIEs(6, false); data = rsn();
    data.insert(data.end(), {0, 0, 0, 0x0f, 0xac, 6}); // No PMKIDs, group management suite.
    ie(ies, 48, data); accepted(slotFor(frameFor(ies)));
    Bytes wpa = rsn();
    for (size_t at : {size_t(2), size_t(8), size_t(14)}) {
        wpa[at + 1] = 0x50; wpa[at + 2] = 0xf2;
    }
    wpa.insert(wpa.begin(), {0, 0x50, 0xf2, 1});
    ies = commonIEs(6, false); ie(ies, 221, wpa);
    accepted(slotFor(frameFor(ies)));
    ie(ies, 221, wpa);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::DuplicateIE);
}

static void vendorAndExtensionBounds() {
    Bytes ies = commonIEs();
    ie(ies, 221, {0, 0x50, 0xf2, 4, 0x10, 0x11, 0, 10, 'A'});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE);
    for (const auto &vendor : {Bytes{0, 0x17, 0xf2, 13}, Bytes{0, 0xa0, 0x40, 0},
                               Bytes{0, 3, 0x93, 1}, Bytes{0x50, 0x6f, 0x9a, 0x1c}}) {
        ies = commonIEs(); ie(ies, 221, vendor);
        assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE).tag == 221);
    }
    for (uint8_t tag : {71, 201, 244}) {
        ies = commonIEs(); ie(ies, tag, {1});
        auto inspection = rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
        assert(inspection.tag == tag && inspection.frameCopied);
        assert(memcmp(inspection.frame + 36, ies.data(), ies.size()) == 0);
    }
    ies = commonIEs();
    Bytes he(22, 0); he[0] = 35;
    ie(ies, 255, he); ie(ies, 255, {36, 0, 0, 0, 0, 0, 0});
    accepted(slotFor(frameFor(ies)));
    ies = commonIEs(); ie(ies, 255, {36, 0, 0, 2, 0, 0, 0});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
    ies = commonIEs(); ie(ies, 255, {107, 0, 0});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
}

static void malformedCorpus() {
    uint32_t rng = 0x368;
    Bytes seed = frameFor(commonIEs());
    for (unsigned run = 0; run < 4000; ++run) {
        Bytes frame = seed;
        rng = rng * 1664525U + 1013904223U;
        size_t at = 36 + rng % (frame.size() - 36);
        frame[at] ^= uint8_t((rng >> 24) | 1);
        Bytes slot = slotFor(frame);
        RtwRxScanResult24G720 result;
        memset(&result, 0x5a, sizeof(result));
        const auto before = result;
        RtwRxScanInspection inspection;
        auto status = prepareRtwNetworkingRx24G720(slot.data(), slot.size(), result, inspection);
        if (status == RtwRxScanStatus::Accepted) {
            assert(result.metadata.ie_len == frame.size() - 36);
            assert(memcmp(result.ies, frame.data() + 36, result.metadata.ie_len) == 0);
        } else {
            assert(memcmp(&result, &before, sizeof(result)) == 0);
        }
    }
}

static void firstEligibleSnapshot() {
    RtwRxScanSnapshot snapshot;
    RtwRxScanInspection inspection;
    RtwRxScanStatus status;
    Bytes otherFrame = frameFor(commonIEs());
    otherFrame[16] ^= 2;
    Bytes otherSlot = slotFor(otherFrame);
    for (uint64_t i = 0; i < 16; ++i) {
        assert(snapshot.tryCapture(otherSlot.data(), otherSlot.size(), i, status, inspection));
        assert(status == RtwRxScanStatus::NotTarget && !snapshot.get());
    }

    Bytes slot = slotFor(frameFor(commonIEs()));
    Bytes bad = slot; bad.back() ^= 1;
    assert(snapshot.tryCapture(bad.data(), bad.size(), 16, status, inspection));
    assert(status == RtwRxScanStatus::FCS && !snapshot.get());
    bad = slotFor(frameFor(commonIEs(6, false)));
    assert(snapshot.tryCapture(bad.data(), bad.size(), 17, status, inspection));
    assert(status == RtwRxScanStatus::Security && !snapshot.get());

    const auto expected = accepted(slot);
    assert(snapshot.tryCapture(slot.data(), slot.size(), 18, status, inspection));
    assert(status == RtwRxScanStatus::Accepted);
    const auto *value = snapshot.get();
    assert(value && value->capturedAt == 18);
    memset(slot.data(), 0xa5, slot.size());
    assert(memcmp(&value->result, &expected, sizeof(expected)) == 0);

    Bytes later = slotFor(frameFor(commonIEs(11)));
    status = RtwRxScanStatus::Security;
    inspection.tag = 0x369;
    assert(!snapshot.tryCapture(later.data(), later.size(), 19, status, inspection));
    assert(!snapshot.tryCapture(nullptr, 0, 20, status, inspection));
    assert(status == RtwRxScanStatus::Security && inspection.tag == 0x369);
    assert(snapshot.get() == value && value->capturedAt == 18);
    assert(memcmp(&value->result, &expected, sizeof(expected)) == 0);
}

static void concurrentPublication() {
    constexpr unsigned writers = 4, readers = 3;
    const uint8_t channels[writers] = {1, 6, 11, 36};
    Bytes slots[writers];
    RtwRxScanResult24G720 expected[writers];
    for (unsigned w = 0; w < writers; ++w) {
        Bytes ies = commonIEs(channels[w]);
        while (ies.size() < kRtwRxScanMaxIEBytes) {
            size_t remaining = kRtwRxScanMaxIEBytes - ies.size();
            size_t total = remaining > 257 ? 257 : remaining;
            if (remaining > total && remaining - total < 6) total -= 6;
            Bytes vendor(total - 2, uint8_t(w + 0x40));
            vendor[0] = 0x12; vendor[1] = 0x34; vendor[2] = 0x56; vendor[3] = 0x78;
            ie(ies, 221, vendor);
        }
        slots[w] = slotFor(frameFor(ies));
        expected[w] = accepted(slots[w]);
    }

    for (unsigned round = 0; round < 32; ++round) {
        RtwRxScanSnapshot snapshot;
        std::atomic<unsigned> arrived{0}, finished{0}, winners{0};
        std::atomic<bool> start{false};
        std::vector<std::thread> threads;
        auto awaitStart = [&] {
            arrived.fetch_add(1);
            while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        };
        auto check = [&](const RtwRxScanSnapshot::Value *value) {
            assert(value && value->capturedAt >= 1000 && value->capturedAt < 1000 + writers);
            unsigned w = unsigned(value->capturedAt - 1000);
            assert(memcmp(&value->result, &expected[w], sizeof(expected[w])) == 0);
        };
        for (unsigned w = 0; w < writers; ++w) {
            threads.emplace_back([&, w] {
                RtwRxScanInspection inspection;
                RtwRxScanStatus status;
                awaitStart();
                if (snapshot.tryCapture(slots[w].data(), slots[w].size(), 1000 + w,
                                        status, inspection)) {
                    assert(status == RtwRxScanStatus::Accepted);
                    winners.fetch_add(1);
                }
                finished.fetch_add(1);
            });
        }
        for (unsigned r = 0; r < readers; ++r) {
            threads.emplace_back([&] {
                awaitStart();
                do {
                    // Inspect before synchronizing on writer completion.
                    const auto *value = snapshot.get();
                    if (value) check(value);
                } while (finished.load(std::memory_order_relaxed) < writers);
                check(snapshot.get());
            });
        }
        while (arrived.load() != writers + readers) std::this_thread::yield();
        start.store(true, std::memory_order_release);
        for (auto &thread : threads) thread.join();
        assert(winners.load() == 1);
        check(snapshot.get());
    }
}

static Bytes frameForBSS(const Bytes &ssid, uint8_t id, uint8_t channel = 6,
                         bool protectedBSS = true, bool fullSize = false) {
    Bytes ies;
    ie(ies, 0, ssid);
    Bytes tail = commonIEs(channel, protectedBSS);
    ies.insert(ies.end(), tail.begin() + 12, tail.end());
    while (fullSize && ies.size() < 2048) {
        size_t remaining = 2048 - ies.size();
        size_t total = remaining > 257 ? 257 : remaining;
        if (remaining > total && remaining - total < 6) total -= 6;
        Bytes vendor(total - 2, ssid.back());
        vendor[0] = 0x12; vendor[1] = 0x34; vendor[2] = 0x56; vendor[3] = 0x78;
        ie(ies, 221, vendor);
    }
    Bytes frame = frameFor(ies, protectedBSS ? 0x0411 : 1);
    const uint8_t bssid[] = {0x02, 0x11, 0x22, 0x33, 0x44, id};
    memcpy(frame.data() + 10, bssid, 6);
    memcpy(frame.data() + 16, bssid, 6);
    return frame;
}

static RtwRxScanResult24G720 acceptedGeneric(const Bytes &slot) {
    RtwRxScanResult24G720 result;
    RtwRxScanInspection inspection;
    assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection) ==
           RtwRxScanStatus::Accepted);
    assert(inspection.frameCopied && inspection.fcs == inspection.computedFCS);
    assert(result.metadata.flags == 6 && result.metadata.rssi == 0 && result.metadata.noise == 0);
    assert(result.metadata.ie_len == inspection.frameBytes - 40U);
    assert(memcmp(result.ies, inspection.frame + 36, result.metadata.ie_len) == 0);
    return result;
}

static void rejectedGeneric(const Bytes &slot, RtwRxScanStatus expected) {
    RtwRxScanResult24G720 result;
    memset(&result, 0xa5, sizeof(result));
    const auto before = result;
    RtwRxScanInspection inspection;
    assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection) == expected);
    assert(memcmp(&result, &before, sizeof(result)) == 0);
}

static void genericBSSIdentitiesAndOwnership() {
    const std::vector<Bytes> names = {{'G','u','e','s','t'}, {'A',0,0xff,'B'}, Bytes(32, 'L')};
    for (uint8_t id = 0; id < names.size(); ++id) {
        Bytes frame = frameForBSS(names[id], id, id ? 36 : 2);
        if (id == 1) frame[0] = 0x50;
        Bytes slot = slotFor(frame);
        rejected(slot, RtwRxScanStatus::NotTarget); // The old control is still selective.
        auto result = acceptedGeneric(slot);
        assert(result.metadata.ssid_len == names[id].size());
        assert(memcmp(result.metadata.ssid, names[id].data(), names[id].size()) == 0);
        assert(memcmp(result.metadata.bssid, frame.data() + 16, 6) == 0);
        assert(result.metadata.channel == (id ? 36 : 2));
        assert(result.metadata.chan_sw_spec == (id ? 0xd024 : 0x1002));
        memset(slot.data(), 0, slot.size());
        assert(memcmp(result.ies, frame.data() + 36, frame.size() - 36) == 0);
        for (size_t i = result.metadata.ie_len; i < sizeof(result.ies); ++i)
            assert(result.ies[i] == 0);
    }
    auto open = acceptedGeneric(slotFor(frameForBSS({'O','p','e','n'}, 4, 11, false)));
    assert((open.metadata.cap_info & 0x10) == 0);
}

static void genericValidationStillRejects() {
    for (const auto &ssid : {Bytes{}, Bytes(10, 0), Bytes(33, 'L')})
        rejectedGeneric(slotFor(frameForBSS(ssid, 1)), RtwRxScanStatus::Identity);
    Bytes frame = frameForBSS({'A'}, 1);
    frame[10] |= 1; frame[16] |= 1;
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::FrameHeader);
    frame = frameForBSS({'A'}, 1); memset(frame.data() + 10, 0, 12);
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::FrameHeader);
    frame = frameForBSS({'A'}, 1); frame[10] ^= 2;
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::FrameHeader);
    Bytes slot = slotFor(frameForBSS({'A'}, 1)); slot.back() ^= 1;
    rejectedGeneric(slot, RtwRxScanStatus::FCS);
    for (size_t end = 0; end < slot.size(); ++end) {
        Bytes shortSlot(slot.begin(), slot.begin() + end);
        rejectedGeneric(shortSlot, RtwRxScanStatus::FrameBounds);
    }
    slot = slotFor(frameForBSS({'A'}, 1)); slot[1] |= 0x40;
    rejectedGeneric(slot, RtwRxScanStatus::Descriptor);
    frame = frameForBSS({'A'}, 1, 6, false); put16(frame, 34, 0x0411);
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::Security);
    frame = frameForBSS({'A'}, 1); put16(frame, 34, 1);
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::Security);
    frame = frameForBSS({'A'}, 1); frame.insert(frame.end(), {244, 1, 0});
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::UnauditedIE);
    frame = frameForBSS({'A'}, 1); frame.insert(frame.end(), {221, 255});
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::TruncatedIE);
    frame = frameForBSS({'A'}, 1); frame.insert(frame.end(), {3, 1, 6});
    rejectedGeneric(slotFor(frame), RtwRxScanStatus::DuplicateIE);
}

static void genericMalformedCorpus() {
    uint32_t rng = 0x371;
    const Bytes seed = frameForBSS({'T',0,'E','S','T'}, 7, 36);
    for (unsigned run = 0; run < 4000; ++run) {
        Bytes frame = seed;
        rng = rng * 1664525U + 1013904223U;
        size_t at = rng % frame.size();
        frame[at] ^= uint8_t((rng >> 24) | 1);
        Bytes slot = slotFor(frame);
        RtwRxScanResult24G720 result;
        memset(&result, 0x5a, sizeof(result));
        const auto before = result;
        RtwRxScanInspection inspection;
        auto status = prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection);
        if (status == RtwRxScanStatus::Accepted) {
            assert(result.metadata.ie_len == frame.size() - 36);
            assert(memcmp(result.ies, frame.data() + 36, result.metadata.ie_len) == 0);
        } else assert(memcmp(&result, &before, sizeof(result)) == 0);
    }
}

static void cacheDedupFreshnessAndOwnership() {
    auto cache = std::make_unique<RtwRxScanCache>();
    auto batch = std::make_unique<RtwRxScanCache::Batch>();
    auto a = acceptedGeneric(slotFor(frameForBSS({'A'}, 1, 2)));
    auto b = acceptedGeneric(slotFor(frameForBSS({'B'}, 2, 36)));
    RtwRxSignal signal;
    signal.status = RtwRxSignal::Status::Measured;
    signal.dbm = -48;
    cache->insert(a, 100, signal); cache->insert(b, 200);
    int32_t rssi = 0;
    assert(cache->copyMeasuredRssi(a.metadata.bssid, 30100, rssi) && rssi == -48);
    assert(!cache->copyMeasuredRssi(a.metadata.bssid, 30101, rssi));
    assert(!cache->copyMeasuredRssi(b.metadata.bssid, 200, rssi));
    cache->copyFresh(*batch, 100, 200);
    assert(batch->count == 2);
    assert(memcmp(&batch->entries[0].result, &a, sizeof(a)) == 0);
    assert(memcmp(&batch->entries[1].result, &b, sizeof(b)) == 0);
    memset(&a, 0, sizeof(a)); // Producer scratch cannot affect the cache/batch.
    cache->copyFresh(*batch, 101, 199); assert(batch->count == 0);
    cache->copyFresh(*batch, 200, 200); assert(batch->count == 1);
    assert(batch->entries[0].capturedMS == 200);
    cache->copyFresh(*batch, 201, 200); assert(batch->count == 0);
    cache->copyFresh(*batch, 0, 30200); assert(batch->count == 1);
    assert(batch->entries[0].result.metadata.bssid[5] == 2);
    cache->copyFresh(*batch, 0, 30201); assert(batch->count == 0);
    cache->copyVisible(*batch, 30201); assert(batch->count == 2);
    RtwRxScanResult24G720 stale = {};
    assert(!cache->copyCandidate(b.metadata.bssid, 30201, stale));
    bool wait = false;
    assert(cache->copyCandidate(b.metadata.bssid, 30201, stale, &wait) && wait);
    assert(cache->copyCandidate(b.metadata.bssid, 30200, stale, &wait) && !wait);
    assert(!cache->copyCandidate(b.metadata.bssid, 90201, stale, &wait));
    cache->copyVisible(*batch, 90200); assert(batch->count == 1);
    assert(batch->entries[0].capturedMS == 200);
    cache->copyVisible(*batch, 90201); assert(!batch->count);
    cache->copyVisible(*batch, 99); assert(!batch->count);

    cache->copyFresh(*batch, 100, 200);
    auto preserved = std::make_unique<RtwRxScanCache::Batch>(*batch);
    a = acceptedGeneric(slotFor(frameForBSS({'N','e','w'}, 1, 149)));
    cache->insert(a, 300); // Same BSSID replaces channel, SSID and all IEs.
    cache->copyFresh(*batch, 0, 300);
    assert(batch->count == 2 && cache->stats().updated == 1);
    assert(batch->entries[0].capturedMS == 300);
    assert(memcmp(&batch->entries[0].result, &a, sizeof(a)) == 0);
    assert(preserved->entries[0].capturedMS == 100);
    assert(preserved->entries[0].result.metadata.channel == 2);
    assert(preserved->entries[0].result.metadata.ssid[0] == 'A');
    cache->copyFresh(*batch, 301, 400); assert(batch->count == 0); // No frozen replay.
}

static void cacheCapacityEvictsOldest() {
    auto cache = std::make_unique<RtwRxScanCache>();
    auto batch = std::make_unique<RtwRxScanCache::Batch>();
    for (uint8_t id = 0; id < 64; ++id)
        cache->insert(acceptedGeneric(slotFor(frameForBSS({'S','a','m','e'}, id))), 100 + id);
    auto updated = acceptedGeneric(slotFor(frameForBSS({'U'}, 0, 36)));
    cache->insert(updated, 1000);
    cache->insert(acceptedGeneric(slotFor(frameForBSS({'N'}, 64, 149))), 2000);
    cache->copyFresh(*batch, 0, 3000);
    assert(batch->count == 64 && cache->stats().evicted == 1);
    assert(cache->stats().inserted == 65 && cache->stats().updated == 1);
    bool found[65] = {};
    for (size_t i = 0; i < batch->count; ++i) {
        uint8_t id = batch->entries[i].result.metadata.bssid[5];
        assert(id <= 64 && !found[id]); found[id] = true;
        if (id == 0) assert(memcmp(&batch->entries[i].result, &updated, sizeof(updated)) == 0);
    }
    assert(!found[1]);
    for (uint8_t id = 0; id <= 64; ++id) if (id != 1) assert(found[id]);
}

static void concurrentOwnedCacheBatches() {
    constexpr unsigned writers = 4, readers = 3;
    RtwRxScanResult24G720 expected[writers][2];
    for (unsigned w = 0; w < writers; ++w)
        for (unsigned phase = 0; phase < 2; ++phase)
            expected[w][phase] = acceptedGeneric(slotFor(frameForBSS(
                {'S', uint8_t(w), uint8_t(0x40 + phase)}, uint8_t(w), phase ? 36 : 2, true, true)));

    for (unsigned round = 0; round < 8; ++round) {
        auto cache = std::make_unique<RtwRxScanCache>();
        std::mutex mutex;
        std::atomic<unsigned> arrived{0}, finished{0};
        std::atomic<bool> start{false};
        std::vector<std::thread> threads;
        auto awaitStart = [&] {
            arrived.fetch_add(1);
            while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        };
        for (unsigned w = 0; w < writers; ++w) threads.emplace_back([&, w] {
            awaitStart();
            for (unsigned update = 0; update < 128; ++update) {
                unsigned phase = update % 2;
                std::lock_guard<std::mutex> guard(mutex);
                cache->insert(expected[w][phase], 1000 + w * 2 + phase);
            }
            finished.fetch_add(1);
        });
        for (unsigned r = 0; r < readers; ++r) threads.emplace_back([&] {
            auto batch = std::make_unique<RtwRxScanCache::Batch>();
            awaitStart();
            do {
                {
                    std::lock_guard<std::mutex> guard(mutex);
                    cache->copyFresh(*batch, 1000, 2000);
                }
                // Consumers use the entire copied input after releasing the cache mutex.
                assert(batch->count <= writers);
                bool found[writers] = {};
                for (size_t i = 0; i < batch->count; ++i) {
                    const auto &entry = batch->entries[i];
                    assert(entry.capturedMS >= 1000 && entry.capturedMS < 1000 + writers * 2);
                    unsigned w = unsigned(entry.capturedMS - 1000) / 2;
                    unsigned phase = unsigned(entry.capturedMS - 1000) % 2;
                    assert(!found[w]); found[w] = true;
                    assert(memcmp(&entry.result, &expected[w][phase], sizeof(entry.result)) == 0);
                }
            } while (finished.load(std::memory_order_relaxed) < writers);
        });
        while (arrived.load() != writers + readers) std::this_thread::yield();
        start.store(true, std::memory_order_release);
        for (auto &thread : threads) thread.join();
        auto final = std::make_unique<RtwRxScanCache::Batch>();
        cache->copyFresh(*final, 1000, 2000);
        assert(final->count == writers && cache->stats().updated == writers * 127);
    }
}

static void phySignalDecoder() {
    Bytes phy(32, 0);
    phy[0] = 1; phy[1] = 65; phy[2] = 40; phy[6] = 36;
    auto signal = rtwDecodeRxSignal(phy.data(), phy.size(), true);
    assert(signal.measured() && signal.dbm == -45 && signal.channel == 36);
    phy[1] = 20; phy[2] = 40;
    assert(rtwDecodeRxSignal(phy.data(), 8, true).dbm == -70);
    phy[1] = 255; // Reject an invalid path, keep the other measured path.
    assert(rtwDecodeRxSignal(phy.data(), 8, true).dbm == -70);
    phy[2] = 238; // int8 narrowing would have produced a plausible -128.
    assert(rtwDecodeRxSignal(phy.data(), 8, true).status == RtwRxSignal::Status::Power);
    assert(rtwDecodeRxSignal(nullptr, 0, false).status == RtwRxSignal::Status::NoPHY);
    assert(rtwDecodeRxSignal(phy.data(), 32, false).status == RtwRxSignal::Status::NoPHY);
    assert(rtwDecodeRxSignal(nullptr, 32, true).status == RtwRxSignal::Status::ShortPHY);
    for (size_t n = 0; n < 8; ++n)
        assert(rtwDecodeRxSignal(phy.data(), n, true).status == RtwRxSignal::Status::ShortPHY);
    phy[0] = 15;
    assert(rtwDecodeRxSignal(phy.data(), 32, true).status == RtwRxSignal::Status::UnknownPage);
    phy[0] = 1; phy[1] = 60; phy[2] = 50;
    for (uint8_t ch : {0, 15, 35, 166, 255}) {
        phy[6] = ch;
        const auto bad = rtwDecodeRxSignal(phy.data(), 32, true);
        assert(bad.status == RtwRxSignal::Status::Channel && bad.channel == 0);
    }
    phy[6] = 149;
    // Every raw OFDM byte pair exercises signed range and path selection.
    for (unsigned a = 0; a < 256; ++a) for (unsigned b = 0; b < 256; ++b) {
        phy[1] = uint8_t(a); phy[2] = uint8_t(b);
        signal = rtwDecodeRxSignal(phy.data(), 32, true);
        assert(signal.measured() == (a <= 110 || b <= 110));
        if (signal.measured()) {
            int expected = a <= 110 ? int(a) - 110 : -120;
            if (b <= 110 && int(b) - 110 > expected) expected = int(b) - 110;
            assert(signal.dbm == expected && signal.dbm >= -110 && signal.dbm <= 0);
        }
    }
    phy[1] = 65; phy[2] = 40;
    signal = rtwDecodeRxSignal(phy.data(), phy.size(), true);
    memset(phy.data(), 0x55, phy.size());
    assert(signal.dbm == -45 && signal.phy[1] == 65); // Own the PHY evidence.
}

static void cckSignalCalibration() {
    // Independently encode lower=18, upper=37 into the three BB registers.
    const auto cal = rtwRxCCKCalibration((1U << 6) | (2U << 14), 5U << 16, 2U << 24);
    assert(cal.valid && cal.lower == 18 && cal.upper == 37);
    assert(!rtwRxCCKCalibration(UINT32_MAX, 0, 0).valid);
    assert(!rtwRxCCKCalibration(0, UINT32_MAX, 0).valid);
    assert(!rtwRxCCKCalibration(0, 0, UINT32_MAX).valid);
    assert(!rtwRxCCKCalibration(3U << 6, 0, 0).valid); // lower > upper
    Bytes phy(32, 0); phy[1] = 50; phy[2] = 20; phy[6] = 6;
    phy[16] = 100; phy[19] = 20; // CCK signal uses A, not the stronger B path.
    assert(rtwDecodeRxSignal(phy.data(), 32, true).status == RtwRxSignal::Status::Calibration);
    auto signal = rtwDecodeRxSignal(phy.data(), 32, true, cal);
    assert(signal.measured() && signal.dbm == -60);
    phy[2] = 16;
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).dbm == -56);
    phy[2] = 40;
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).dbm == -66);
    phy[2] = uint8_t(40 | 0xc0);
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).dbm == -66);
    phy[1] = 0; phy[2] = 63;
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).dbm == -120);
    phy[1] = 127; phy[2] = 0;
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).status == RtwRxSignal::Status::Power);
    phy[1] = 255;
    assert(rtwDecodeRxSignal(phy.data(), 32, true, cal).status == RtwRxSignal::Status::Power);
    for (size_t n = 0; n < 20; ++n)
        assert(rtwDecodeRxSignal(phy.data(), n, true, cal).status == RtwRxSignal::Status::ShortPHY);
    phy[6] = 36;
    const auto badCck = rtwDecodeRxSignal(phy.data(), 32, true, cal);
    assert(badCck.status == RtwRxSignal::Status::Channel && badCck.channel == 0);
}

static void signalMetadataAndBatchOwnership() {
    const Bytes frame = frameFor(commonIEs(36));
    RtwRxScanInspection inspection;
    RtwRxScanResult24G720 result;
    for (unsigned shift = 0; shift <= 3; ++shift) {
        for (unsigned driverInfo = 8; driverInfo <= 120; driverInfo += 8) {
            Bytes slot = slotFor(frame, driverInfo, shift);
            slot[3] |= 4; // Descriptor PHYST at bit 26.
            uint8_t *phy = slot.data() + 24 + shift;
            phy[0] = 1; phy[1] = 28; phy[2] = 36; phy[6] = 36;
            assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection) ==
                   RtwRxScanStatus::Accepted);
            assert(result.metadata.rssi == -74 && result.metadata.flags == 0x4046);
            assert(result.metadata.noise0 == 0 && result.metadata.noise == 0);
            assert(memcmp(result.ies, frame.data() + 36, result.metadata.ie_len) == 0);
            phy[6] = 40; // Adjacent-channel reception is not marked on-channel.
            assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection) ==
                   RtwRxScanStatus::Accepted);
            assert(result.metadata.rssi == -74 && result.metadata.flags == 0x4006);
            slot[3] &= ~4;
            assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection) ==
                   RtwRxScanStatus::Accepted);
            assert(result.metadata.rssi == 0 && result.metadata.flags == 6);
        }
    }
    Bytes slot = slotFor(frameFor(commonIEs()), 32, 0);
    slot[3] |= 4; slot[25] = 50; slot[26] = 20; slot[30] = 6;
    const auto cal = rtwRxCCKCalibration((1U << 6) | (2U << 14), 5U << 16, 2U << 24);
    assert(prepareRtwRxScanResult24G720(slot.data(), slot.size(), result, inspection, cal) ==
           RtwRxScanStatus::Accepted);
    assert(result.metadata.rssi == -60 && result.metadata.flags == 0x4046);
    auto cache = std::make_unique<RtwRxScanCache>();
    auto batch = std::make_unique<RtwRxScanCache::Batch>();
    cache->insert(result, 1234, inspection.signal);
    cache->copyFresh(*batch, 1230, 1240);
    memset(slot.data(), 0x55, slot.size());
    inspection.signal = {};
    assert(batch->count == 1 && batch->entries[0].signal.measured());
    assert(batch->entries[0].signal.dbm == -60 && batch->entries[0].signal.phy[1] == 50);
    assert(batch->entries[0].result.metadata.rssi == -60);
    assert(batch->entries[0].capturedMS == 1234 && cache->stats().signal[0] == 1);
}

static void tpcAndMuEdcaAdmission() {
    Bytes ies = commonIEs();
    ie(ies, 35, {20, 0});
    const Bytes muEdca = {38, 1, 0x00, 0xa4, 0xff, 0x21, 0xa4, 0xff,
                         0x42, 0x43, 0xff, 0x62, 0x32, 0xff};
    ie(ies, 255, muEdca);
    const auto result = accepted(slotFor(frameFor(ies)));
    assert(result.metadata.cap_info & 0x10);
    assert(result.metadata.ie_len == ies.size());
    assert(memcmp(result.ies, ies.data(), ies.size()) == 0); // Security and new IEs intact.
    for (size_t bytes = 0; bytes <= 8; ++bytes) {
        if (bytes == 2) continue;
        ies = commonIEs(); ie(ies, 35, Bytes(bytes, 0));
        assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE).tag == 35);
    }
    for (size_t bytes = 1; bytes <= 32; ++bytes) {
        if (bytes == 14) continue;
        Bytes bad(bytes, 0); bad[0] = 38;
        ies = commonIEs(); ie(ies, 255, bad);
        const auto inspection = rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE);
        assert(inspection.tag == 255 && inspection.vendor == 38);
    }
    ies = commonIEs(); ie(ies, 255, {38, 1});
    Bytes broken = frameFor(ies);
    broken[broken.size() - 3] = 14; // Claimed MU EDCA exceeds the complete frame.
    rejected(slotFor(broken), RtwRxScanStatus::TruncatedIE);
    // Admission does not permit incomplete security metadata or unknown extensions.
    ies = commonIEs(6, false); ie(ies, 35, {20, 0}); ie(ies, 255, muEdca);
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::Security);
    ies = commonIEs(); ie(ies, 255, {39, 1});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
}

static void hotspotInterworkingAndAdvertisement() {
    // The received hotspot combination, exercised for Open and WPA2 inputs.
    // The original RF frame is replayed separately from local evidence.
    for (bool secure : {false, true}) {
        Bytes ies = commonIEs(11, secure);
        ie(ies, 107, {2});
        ie(ies, 108, {0x7f, 0});
        const auto result = accepted(slotFor(frameFor(ies, secure ? 0x0411 : 0x0401)));
        assert(result.metadata.channel == 11);
        assert(bool(result.metadata.cap_info & 0x10) == secure);
        assert(result.metadata.ie_len == ies.size());
        assert(memcmp(result.ies, ies.data(), ies.size()) == 0);
    }
    for (size_t bytes = 0; bytes <= 12; ++bytes) {
        Bytes ies = commonIEs();
        ie(ies, 107, Bytes(bytes, 2));
        ie(ies, 108, {0x7f, 0});
        if (bytes == 1 || bytes == 3 || bytes == 7 || bytes == 9)
            accepted(slotFor(frameFor(ies)));
        else
            assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE).tag == 107);
    }
    for (size_t bytes = 0; bytes <= 255; ++bytes) {
        Bytes ies = commonIEs();
        ie(ies, 108, Bytes(bytes, 0));
        if (bytes >= 2 && bytes % 2 == 0)
            accepted(slotFor(frameFor(ies)));
        else
            assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::InvalidIE).tag == 108);
    }
    Bytes ies = commonIEs();
    ie(ies, 107, {2}); // Valid IEEE form, but native reads beyond this last IE.
    assert(rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE).tag == 107);
    ies.push_back(108); // No complete next header to contain the native lookahead.
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
    ies.push_back(2); ies.push_back(0x7f); // Header present, payload truncated.
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::TruncatedIE);
    ies.push_back(0);
    accepted(slotFor(frameFor(ies)));
    ie(ies, 107, {2});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::DuplicateIE);
    ies = commonIEs(); ie(ies, 108, {0x7f, 0}); ie(ies, 108, {0, 1});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::DuplicateIE);
    ies = commonIEs(); ie(ies, 108, {0x7f, 221, 5, 0x50, 0x6f, 0x9a, 0x1a, 1});
    rejected(slotFor(frameFor(ies)), RtwRxScanStatus::UnauditedIE);
}

int main() {
    assert(rtwScanFrameCRC32(reinterpret_cast<const uint8_t *>("123456789"), 9) == 0xcbf43926U);
    completeOwnedPayload();
    primaryChannelAndProbe();
    fullSizePayload();
    descriptorAndHeader();
    identityAndTLVs();
    protectedNetwork();
    vendorAndExtensionBounds();
    malformedCorpus();
    firstEligibleSnapshot();
    concurrentPublication();
    genericBSSIdentitiesAndOwnership();
    genericValidationStillRejects();
    genericMalformedCorpus();
    cacheDedupFreshnessAndOwnership();
    cacheCapacityEvictsOldest();
    concurrentOwnedCacheBatches();
    phySignalDecoder();
    cckSignalCalibration();
    signalMetadataAndBatchOwnership();
    tpcAndMuEdcaAdmission();
    hotspotInterworkingAndAdvertisement();
    puts("RX scan payload/snapshot/cache/signal: 22 check groups passed, including 8000 malformed inputs, 65536 OFDM pairs, TPC/MU EDCA/Interworking/Advertisement bounds, 32 snapshot and 8 cache concurrency rounds (no native execution).");
}
