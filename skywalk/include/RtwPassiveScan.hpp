#ifndef RTW_PASSIVE_SCAN_HPP
#define RTW_PASSIVE_SCAN_HPP

#include <stdint.h>
#include <stddef.h>
#include "RtwStationPolicy.hpp"

// Internal linkage also supplies storage with the kernel's pre-C++17 dialect.
constexpr uint8_t kRtwPassiveScanChannels[] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,
    36,40,44,48,52,56,60,64,100,104,108,112,116,120,124,128,132,136,140,144,
    149,153,157,161,165
};

// Audited driver-request channel prefix, not the unrelated legacy scan-data ABI.
class RtwPassiveScan {
public:
    static constexpr size_t WirePrefixBytes = 0x1318;
    static constexpr uint32_t MaxDurationMS = 10000;
    // A connected scan alternates short passive visits with time for the
    // associated BSS. WCL's scan_home_away_time is a maximum in ms.
    static constexpr uint32_t HomeMS = 75, AwayMS = 32;
    static uint32_t awayTime(uint32_t requested) {
        return requested && requested < AwayMS ? requested : AwayMS;
    }
    struct Plan {
        uint8_t channels[sizeof(kRtwPassiveScanChannels)] = {};
        uint32_t count = 0;
        uint32_t dwellMS = 110;
        bool contains(uint8_t channel) const {
            for (uint32_t i = 0; i < count; ++i) if (channels[i] == channel) return true;
            return false;
        }
        void restrictToStationChannels(uint16_t country = 0) {
            uint32_t kept = 0;
            for (uint32_t i = 0; i < count; ++i)
                if (RtwStationPolicy::visible(channels[i],country)) channels[kept++] = channels[i];
            count = kept;
        }
        void connectedVisits(uint8_t home, uint32_t limit) {
            uint32_t kept = 0;
            for (uint32_t i = 0; i < count; ++i)
                if (channels[i] != home) channels[kept++] = channels[i];
            count = kept;
            dwellMS = awayTime(limit);
        }
    };

    // WCL may split a sweep across multiple one-channel requests. Throttle
    // only actual visits and enforce a home interval across request boundaries.
    struct Visits {
        uint64_t visited[sizeof(RtwStationPolicy::Channels)] = {};
        uint64_t returned = 0;
        static size_t slot(uint8_t ch) {
            size_t i = 0;
            while (i < sizeof(RtwStationPolicy::Channels) && RtwStationPolicy::Channels[i] != ch) ++i;
            return i;
        }
        void record(uint8_t ch, uint64_t now) {
            const auto i = slot(ch);
            if (i < sizeof(RtwStationPolicy::Channels)) visited[i] = now;
            returned = now;
        }
        uint32_t schedule(Plan &plan, uint64_t now) const {
            uint32_t kept = 0;
            for (uint32_t j = 0; j < plan.count; ++j) {
                const auto ch = plan.channels[j];
                const auto i = slot(ch);
                if (i < sizeof(RtwStationPolicy::Channels) &&
                    (!visited[i] || now < visited[i] || now - visited[i] >= 4000))
                    plan.channels[kept++] = ch;
            }
            plan.count = kept;
            if (!kept) return 25;
            if (returned && now >= returned && now - returned < HomeMS)
                return HomeMS - static_cast<uint32_t>(now - returned);
            return 1;
        }
    };

    // Transactional decode: invalid input leaves the previous plan untouched.
    static bool decode(const void *input, size_t bytes, Plan &out) {
        if (!input || bytes < WirePrefixBytes) return false;
        const auto *p = static_cast<const uint8_t *>(input);
        uint32_t count = word(p + 0x54), dwell = word(p + 0x4c);
        if (count > 400 || dwell > 1000) return false;
        Plan plan;
        plan.dwellMS = dwell < 110 ? 110 : dwell;
        if (count == 0) {
            for (uint8_t channel : kRtwPassiveScanChannels) plan.channels[plan.count++] = channel;
        } else {
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t channel = word(p + 0x58 + i * 12 + 4);
                uint32_t flags = word(p + 0x58 + i * 12 + 8);
                bool allowed = false;
                for (uint8_t c : kRtwPassiveScanChannels) allowed |= channel == c;
                // Native frequency conversion: bit 4 = 5 GHz, bit 13 = 6 GHz.
                if (!allowed || (flags & 0x2000) ||
                    (flags & 0x18) != (channel > 13 ? 0x10U : 0x8U)) return false;
                if (!plan.contains(static_cast<uint8_t>(channel)))
                    plan.channels[plan.count++] = static_cast<uint8_t>(channel);
            }
        }
        if (plan.count * plan.dwellMS > MaxDurationMS) return false;
        out = plan;
        return true;
    }

    void begin(const Plan &plan) { _plan = plan; _index = 0; _dwelling = false; _active = true; }
    bool active() const { return _active; }
    bool dwelling() const { return _dwelling; }
    uint8_t channel() const { return _plan.channels[_index]; }
    uint32_t completed() const { return _index; }
    const Plan &plan() const { return _plan; }
    void tuned() { _dwelling = true; }
    void received() {
        _dwelling = false;
        if (++_index == _plan.count) _active = false;
    }
    void cancel() { _active = false; _dwelling = false; }

private:
    static uint32_t word(const uint8_t *p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
               (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }
    Plan _plan;
    uint32_t _index = 0;
    bool _dwelling = false, _active = false;
};

#endif
