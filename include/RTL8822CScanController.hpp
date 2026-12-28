// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#ifndef RTL8822C_SCAN_CONTROLLER_HPP
#define RTL8822C_SCAN_CONTROLLER_HPP

#include <stdint.h>

/*
 * Serialized scan transaction. Hardware supplies radio/queue operations;
 * the network frontend supplies output pause/resume. The caller arms a timer
 * for nextDelayMs() after begin/advance and cancels it only after a terminal
 * phase. Leave is deliberately asynchronous: leave() submits firmware close,
 * pollLeave() observes C2H completion or a bounded timeout, and output stays
 * stopped until the transaction is closed.
 * Operations must not re-enter this object; channel storage must outlive the
 * transaction. No IOKit, network packet type, register address or allocation
 * is needed by this controller.
 */
class RTL8822CScanController final {
public:
    enum class Phase : uint8_t { Idle, Drain, Dwell, Home, Leave, Complete, Cancelled };
    enum class Mode : uint8_t { Disconnected, Connected };
    enum class DrainResult : uint8_t { Ready, Busy, Failed };
    enum class LeaveResult : uint8_t { Closed, Pending, Failed };
    enum class Failure : uint8_t {
        None, Enter, Drain, DrainTimeout, DwellDrainTimeout, Tune,
        RestoreHome, Leave, Cancelled
    };

    struct Channel {
        uint8_t primary;
        bool activeProbe;
        uint16_t dwellMs;
    };

    struct HardwareOperations {
        bool (*enter)(void* context, Mode mode);
        DrainResult (*drain)(void* context);
        bool (*tune)(void* context, const Channel& channel);
        bool (*probe)(void* context);
        bool (*restoreHome)(void* context);
        LeaveResult (*leave)(void* context, bool completed);
        LeaveResult (*pollLeave)(void* context);
        void* context;
    };

    struct TransportOperations {
        // Resume is requested only after successful home restoration and
        // (on termination) leave(). The adapter checks current link readiness.
        void (*setOutputPaused)(void* context, bool paused);
        void* context;
    };

    RTL8822CScanController();
    bool begin(Mode mode, const Channel* channels, uint8_t count,
               const HardwareOperations& hardware,
               const TransportOperations& transport);
    bool advance();
    // Stop after draining pending transmissions, restoring home and closing firmware scan.
    bool requestEarlyCompletion();
    bool completedEarly() const { return _finishEarly && _phase == Phase::Complete; }
    // Lifecycle teardown restores radio state without restarting packet output.
    void cancel(bool restoreHome = true, bool resumeOutput = true);
    Phase phase() const { return _phase; }
    Mode mode() const { return _mode; }
    uint8_t index() const { return _index; }
    uint8_t count() const { return _count; }
    uint32_t probeRequests() const { return _probeRequests; }
    uint32_t probeFailures() const { return _probeFailures; }
    uint32_t passiveDwells() const { return _passiveDwells; }
    bool entered() const { return _entered; }
    bool homeRestored() const { return _homeRestored; }
    uint16_t nextDelayMs() const { return _nextDelayMs; }
    Failure failure() const { return _failure; }
    const Channel* channel() const { return _index < _count ? &_channels[_index] : nullptr; }
    const char* failureName() const;

private:
    Phase _phase;
    Mode _mode;
    const Channel* _channels;
    uint8_t _count;
    uint8_t _index;
    HardwareOperations _hardware;
    TransportOperations _transport;
    bool _entered;
    // The adapter may have to undo a partially completed enter transition.
    // Keep that fact separate from the transaction being accepted so a failed
    // enter does not call leave() on hardware that never became active.
    bool _hardwareEntered;
    bool _homeRestored;
    bool _away;
    bool _outputPaused;
    bool _finishEarly;
    bool _leaveCompleted;
    bool _leaveResumeOutput;
    bool _leaveRestoreHome;
    bool _leaveRequested;
    uint8_t _drainRetries;
    uint16_t _nextDelayMs;
    Failure _failure;
    uint32_t _probeRequests;
    uint32_t _probeFailures;
    uint32_t _passiveDwells;

    bool drainReady();
    void finish(bool completed, Failure failure, bool restoreHome,
                bool resumeOutput = true);
    void finalizeLeave(LeaveResult result);
    void pauseOutput(bool paused);
};

#endif
