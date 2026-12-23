#pragma once

#include <stdint.h>

// Only the WLAN gate changes the watchdog cadence. A registered vector alone
// is insufficient evidence of delivery. Fall back on the first missed event.
class RtwRxSchedule {
public:
    static constexpr uint32_t PollMS = 20;
    void start() { _running = true; _delivering = false; }
    void stop() { _running = _delivering = false; }
    void observe(bool interrupt, bool devicePending) {
        if (_running && devicePending) _delivering = interrupt;
    }
    bool delivering() const { return _delivering; }
    uint32_t intervalMS(bool connected) const {
        if (!_running) return 0;
        if (!connected) return PollMS;
        return _delivering ? 4U : 1U;
    }
private:
    bool _running = false, _delivering = false;
};
