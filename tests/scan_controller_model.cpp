// SPDX-License-Identifier: BSD-3-Clause
#include "RTL8822CScanController.hpp"

#include <cassert>
#include <initializer_list>
#include <string>
#include <vector>

using Scan = RTL8822CScanController;
using Phase = Scan::Phase;
using Mode = Scan::Mode;
using Failure = Scan::Failure;

static const Scan::Channel channels[] = {{1, true, 55}, {52, false, 110}};

// Separate contexts model a common radio backend and a selectable frontend.
struct Radio {
    std::vector<std::string> events;
    Scan::DrainResult drainResult = Scan::DrainResult::Ready;
    bool enterOK = true, tuneOK = true, probeOK = true, leaveOK = true;
    unsigned leavePending = 0, leavePollPending = 0, leavePolls = 0;
    unsigned restoreFailures = 0, restores = 0, leaves = 0;
    bool completed = false;
};
struct Transport {
    Radio* radio;
    bool paused = false;
};
struct Harness {
    Radio radio;
    Transport transport{&radio, false};
    Scan scan;

    static bool enter(void* context, Mode mode) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back(mode == Mode::Connected ? "enter-connected" : "enter-disconnected");
        return r.enterOK;
    }
    static Scan::DrainResult drain(void* context) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back("drain");
        return r.drainResult;
    }
    static bool tune(void* context, const Scan::Channel& channel) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back("tune-" + std::to_string(channel.primary));
        return r.tuneOK;
    }
    static bool probe(void* context) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back("probe");
        return r.probeOK;
    }
    static bool restore(void* context) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back("restore");
        return ++r.restores > r.restoreFailures;
    }
    static Scan::LeaveResult leave(void* context, bool completed) {
        auto& r = *static_cast<Radio*>(context);
        r.events.push_back(completed ? "leave-complete" : "leave-cancel");
        ++r.leaves;
        r.completed = completed;
        if (r.leavePending != 0) {
            --r.leavePending;
            return Scan::LeaveResult::Pending;
        }
        return r.leaveOK ? Scan::LeaveResult::Closed : Scan::LeaveResult::Failed;
    }
    static Scan::LeaveResult pollLeave(void* context) {
        auto& r = *static_cast<Radio*>(context);
        ++r.leavePolls;
        r.events.push_back("poll-leave");
        if (r.leavePollPending != 0) {
            --r.leavePollPending;
            return Scan::LeaveResult::Pending;
        }
        return r.leaveOK ? Scan::LeaveResult::Closed : Scan::LeaveResult::Failed;
    }
    static void pause(void* context, bool paused) {
        auto& t = *static_cast<Transport*>(context);
        t.radio->events.push_back(paused ? "pause" : "resume");
        t.paused = paused;
    }
    Scan::HardwareOperations hardware() {
        return {enter, drain, tune, probe, restore, leave, pollLeave, &radio};
    }
    Scan::TransportOperations frontend() { return {pause, &transport}; }
    bool begin(Mode mode = Mode::Connected) {
        return scan.begin(mode, channels, 2, hardware(), frontend());
    }
    void state(Phase phase, unsigned delay) const {
        assert(scan.phase() == phase);
        assert(scan.nextDelayMs() == delay);
    }
    void expect(std::initializer_list<const char*> events) const {
        std::vector<std::string> expected(events.begin(), events.end());
        assert(radio.events == expected);
    }
    void terminal(Failure failure) {
        state(failure == Failure::None ? Phase::Complete : Phase::Cancelled, 0);
        assert(scan.failure() == failure);
        const unsigned expectedLeaves = failure == Failure::Enter ? 0U : 1U;
        assert(!scan.entered() && radio.leaves == expectedLeaves);
        const auto events = radio.events;
        scan.cancel();
        assert(scan.advance() == (failure == Failure::None));
        scan.cancel(false);
        assert(radio.events == events); // stale timer/cancel cannot repeat cleanup
    }
};

static void connectedAndDisconnected() {
    for (Mode mode : {Mode::Connected, Mode::Disconnected}) {
        Harness h;
        const bool connected = mode == Mode::Connected;
        assert(h.begin(mode));
        h.state(Phase::Drain, 1);
        assert(h.transport.paused == connected);
        assert(!h.begin()); // active transaction cannot be replaced
        for (unsigned index = 0; index < 2; ++index) {
            assert(h.scan.advance());
            h.state(Phase::Dwell, index == 0 ? 55 : 110);
            assert(h.scan.index() == index && h.scan.channel() == &channels[index]);
            assert(h.scan.homeRestored() == !connected);
            assert(h.scan.advance());
            assert(h.scan.homeRestored());
            if (connected) {
                h.state(Phase::Home, 65);
                assert(!h.transport.paused);
                assert(h.scan.advance());
            }
            h.state(Phase::Drain, 1);
        }
        assert(h.scan.advance());
        h.terminal(Failure::None);
        assert(h.radio.completed && !h.transport.paused);
        assert(h.scan.channel() == nullptr);
        assert(h.scan.probeRequests() == 1 && h.scan.probeFailures() == 0);
        assert(h.scan.passiveDwells() == 1);
        if (connected) {
            h.expect({"pause", "enter-connected", "drain", "tune-1", "probe",
                      "drain", "restore", "resume", "pause", "drain", "tune-52",
                      "drain", "restore", "resume", "pause", "drain",
                      "leave-complete", "resume"});
        } else {
            h.expect({"enter-disconnected", "drain", "tune-1", "probe", "drain",
                      "drain", "tune-52", "drain", "drain", "leave-complete"});
        }
        // A new request has its own counters and starts at the first channel.
        assert(h.begin(mode));
        assert(h.scan.index() == 0 && h.scan.probeRequests() == 0);
        assert(h.scan.passiveDwells() == 0 && h.scan.failure() == Failure::None);
        h.scan.cancel();
        assert(h.radio.leaves == 2);
    }
}

static void boundedDrain() {
    for (bool dwell : {false, true}) {
        Harness h;
        assert(h.begin());
        if (dwell) assert(h.scan.advance());
        h.radio.drainResult = Scan::DrainResult::Busy;
        for (unsigned attempt = 1; attempt < 40; ++attempt) {
            assert(h.scan.advance());
            h.state(dwell ? Phase::Dwell : Phase::Drain, 5);
            assert(h.transport.paused);
        }
        assert(!h.scan.advance());
        h.terminal(dwell ? Failure::DwellDrainTimeout : Failure::DrainTimeout);
        assert(h.scan.homeRestored() && !h.transport.paused);
        assert(h.radio.restores == (dwell ? 1U : 0U));
    }
    Harness h;
    assert(h.begin());
    // Success resets the retry budget before the next drain boundary.
    for (unsigned stage = 0; stage < 2; ++stage) {
        h.radio.drainResult = Scan::DrainResult::Busy;
        for (unsigned attempt = 1; attempt < 40; ++attempt) assert(h.scan.advance());
        h.radio.drainResult = Scan::DrainResult::Ready;
        assert(h.scan.advance());
    }
    h.state(Phase::Home, 65);
    h.scan.cancel();
    h.terminal(Failure::Cancelled);
}

static void failures() {
    Harness enter;
    enter.radio.enterOK = false;
    assert(!enter.begin());
    enter.terminal(Failure::Enter);
    // The adapter owns rollback for a failed enter. The core must not send a
    // second firmware leave notification for hardware that never became active.
    enter.expect({"pause", "enter-connected", "resume"});

    for (bool dwell : {false, true}) {
        Harness h;
        assert(h.begin());
        if (dwell) assert(h.scan.advance());
        h.radio.drainResult = Scan::DrainResult::Failed;
        assert(!h.scan.advance());
        h.terminal(Failure::Drain);
        assert(h.radio.restores == (dwell ? 1U : 0U));
    }
    Harness tune;
    tune.radio.tuneOK = false;
    assert(tune.begin());
    assert(!tune.scan.advance());
    tune.terminal(Failure::Tune);
    tune.expect({"pause", "enter-connected", "drain", "tune-1", "restore",
                 "leave-cancel", "resume"}); // partial radio write requires restoration

    for (unsigned failures : {1U, 2U}) {
        Harness h;
        h.radio.restoreFailures = failures;
        assert(h.begin());
        assert(h.scan.advance());
        assert(!h.scan.advance());
        h.terminal(Failure::RestoreHome);
        assert(h.radio.restores == 2); // one bounded cleanup attempt
        assert(h.scan.homeRestored() == (failures == 1));
        assert(h.transport.paused == (failures == 2));
        assert(!h.radio.completed);
    }
    Harness leave;
    leave.radio.leaveOK = false;
    assert(leave.begin());
    while (leave.scan.entered()) assert(leave.scan.advance());
    leave.terminal(Failure::Leave);
    assert(leave.transport.paused);
    leave.expect({"pause", "enter-connected", "drain", "tune-1", "probe",
                  "drain", "restore", "resume", "pause", "drain",
                  "tune-52", "drain", "restore", "resume", "pause",
                  "drain", "leave-complete"});
    Harness probe;
    probe.radio.probeOK = false;
    assert(probe.begin(Mode::Disconnected));
    assert(probe.scan.advance());
    probe.state(Phase::Dwell, 55); // listen even when probe submission failed
    assert(probe.scan.probeRequests() == 1 && probe.scan.probeFailures() == 1);
    while (probe.scan.entered()) assert(probe.scan.advance());
    probe.terminal(Failure::None);
}

static void cancellation() {
    for (Mode mode : {Mode::Connected, Mode::Disconnected}) {
        for (unsigned advances = 0; advances < 3; ++advances) {
            for (bool restoreHome : {false, true}) {
                Harness h;
                assert(h.begin(mode));
                for (unsigned i = 0; i < advances; ++i) assert(h.scan.advance());
                const bool away = mode == Mode::Connected && h.scan.phase() == Phase::Dwell;
                const unsigned restoresBefore = h.radio.restores;
                h.scan.cancel(restoreHome);
                h.terminal(Failure::Cancelled);
                assert(h.radio.restores == restoresBefore + (away && restoreHome ? 1U : 0U));
                assert(h.scan.homeRestored() == (!away || restoreHome));
                assert(h.transport.paused == (away && !restoreHome));
                assert(!h.radio.completed);
            }
        }
    }
}

static void asynchronousLeave() {
    for (Mode mode : {Mode::Connected, Mode::Disconnected}) {
        Harness cancelled;
        cancelled.radio.leavePending = 1;
        cancelled.radio.leavePollPending = 1;
        assert(cancelled.begin(mode) && cancelled.scan.advance());
        cancelled.scan.cancel();
        cancelled.scan.cancel(false,false);
        cancelled.state(Phase::Leave,1);
        assert(cancelled.scan.advance());
        cancelled.scan.cancel();
        assert(!cancelled.scan.advance());
        assert(cancelled.radio.leaves == 1 && cancelled.radio.leavePolls == 2);
        assert(!cancelled.scan.entered() && cancelled.begin(mode));
    }
    Harness h;
    h.radio.leavePending = 1;
    h.radio.leavePollPending = 2;
    assert(h.begin(Mode::Disconnected));
    while (h.scan.phase() != Phase::Leave) {
        assert(h.scan.advance());
    }
    assert(h.scan.entered());
    assert(h.radio.leaves == 1 && h.radio.leavePolls == 0);
    assert(h.scan.nextDelayMs() == 1);
    assert(h.scan.advance());
    assert(h.scan.phase() == Phase::Leave && h.scan.entered());
    assert(h.scan.advance());
    assert(h.scan.phase() == Phase::Leave && h.scan.entered());
    assert(h.scan.advance());
    assert(h.scan.phase() == Phase::Complete);
    assert(!h.scan.entered());
    assert(h.radio.leaves == 1 && h.radio.leavePolls == 3);
    const auto events = h.radio.events;
    h.scan.cancel();
    assert(h.radio.events == events);
}

static void earlyCompletion() {
    for (Mode mode : {Mode::Connected, Mode::Disconnected}) {
        Harness h;
        h.radio.leavePending = 1;
        h.radio.leavePollPending = 1;
        assert(h.begin(mode) && h.scan.advance());
        assert(h.scan.requestEarlyCompletion());
        assert(!h.scan.requestEarlyCompletion() && !h.scan.completedEarly());
        h.radio.drainResult = Scan::DrainResult::Busy;
        assert(h.scan.advance());
        h.state(Phase::Dwell, 5);
        assert(h.radio.leaves == 0 && h.radio.restores == 0);
        h.radio.drainResult = Scan::DrainResult::Ready;
        assert(h.scan.advance());
        h.state(Phase::Leave, 1);
        assert(!h.scan.completedEarly() && h.radio.leaves == 1);
        assert(h.radio.restores == (mode == Mode::Connected ? 1U : 0U));
        assert(h.scan.advance() && h.scan.phase() == Phase::Leave);
        assert(h.scan.advance() && h.scan.completedEarly());
        h.terminal(Failure::None);
        assert(h.scan.index() == 0 && h.scan.passiveDwells() == 0);
        assert(!h.transport.paused);
    }

    Harness failure;
    failure.radio.leavePending = 1;
    failure.radio.leaveOK = false;
    assert(failure.begin() && failure.scan.advance() && failure.scan.requestEarlyCompletion());
    assert(failure.scan.advance() && failure.scan.phase() == Phase::Leave);
    assert(!failure.scan.advance() && !failure.scan.completedEarly());
    failure.terminal(Failure::Leave);
    assert(failure.transport.paused);

    Harness noHome;
    noHome.radio.restoreFailures = 1;
    assert(noHome.begin() && noHome.scan.advance() && noHome.scan.requestEarlyCompletion());
    assert(!noHome.scan.advance() && !noHome.scan.completedEarly());
    noHome.terminal(Failure::RestoreHome);
    assert(noHome.transport.paused && !noHome.radio.completed);

    Harness cancelled;
    assert(cancelled.begin() && cancelled.scan.requestEarlyCompletion());
    cancelled.scan.cancel();
    cancelled.terminal(Failure::Cancelled);
    assert(!cancelled.scan.completedEarly());
}

static void invalidRequests() {
    Harness h;
    auto hw = h.hardware();
    auto transport = h.frontend();
    assert(!h.scan.begin(Mode::Connected, nullptr, 1, hw, transport));
    assert(!h.scan.begin(Mode::Connected, channels, 0, hw, transport));
    const Scan::Channel invalid[] = {{0, true, 55}, {1, true, 0}};
    for (const auto& ch : invalid)
        assert(!h.scan.begin(Mode::Connected, &ch, 1, hw, transport));
    for (unsigned i = 0; i < 6; ++i) {
        auto missing = hw;
        switch (i) {
            case 0: missing.enter = nullptr; break;
            case 1: missing.drain = nullptr; break;
            case 2: missing.tune = nullptr; break;
            case 3: missing.probe = nullptr; break;
            case 4: missing.restoreHome = nullptr; break;
            case 5: missing.leave = nullptr; break;
        }
        assert(!h.scan.begin(Mode::Connected, channels, 1, missing, transport));
    }
    assert(!h.scan.begin(Mode::Connected, channels, 1, hw, {}));
    h.state(Phase::Idle, 0);
    h.scan.cancel();
    assert(!h.scan.advance() && h.radio.events.empty());
    hw.restoreHome = nullptr;
    // A disconnected scan needs neither a home channel nor a network queue.
    assert(h.scan.begin(Mode::Disconnected, channels, 1, hw, {}));
    while (h.scan.entered()) assert(h.scan.advance());
    h.terminal(Failure::None);
}

int main() {
    connectedAndDisconnected();
    boundedDrain();
    failures();
    cancellation();
    asynchronousLeave();
    earlyCompletion();
    invalidRequests();
}
