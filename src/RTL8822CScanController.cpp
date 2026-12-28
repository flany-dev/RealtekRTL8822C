// SPDX-License-Identifier: BSD-3-Clause

#include "RTL8822CScanController.hpp"

RTL8822CScanController::RTL8822CScanController()
    : _phase(Phase::Idle), _mode(Mode::Disconnected), _channels(nullptr),
      _count(0), _index(0), _hardware{}, _transport{}, _entered(false),
      _hardwareEntered(false), _homeRestored(true), _away(false),
      _outputPaused(false), _finishEarly(false), _leaveCompleted(false), _leaveResumeOutput(false),
      _leaveRestoreHome(false), _leaveRequested(false), _drainRetries(0),
      _nextDelayMs(0),
      _failure(Failure::None), _probeRequests(0), _probeFailures(0),
      _passiveDwells(0) {}

bool RTL8822CScanController::begin(Mode mode, const Channel* channels,
                                  uint8_t count,
                                  const HardwareOperations& hardware,
                                  const TransportOperations& transport) {
    if (_entered) return false;
    if (!channels || count == 0 || !hardware.enter || !hardware.drain ||
        !hardware.tune || !hardware.probe || !hardware.leave ||
        !hardware.pollLeave ||
        (mode == Mode::Connected &&
         (!hardware.restoreHome || !transport.setOutputPaused))) return false;
    for (uint8_t i = 0; i < count; ++i)
        if (channels[i].primary == 0 || channels[i].dwellMs == 0) return false;

    _mode = mode;
    _channels = channels;
    _count = count;
    _index = 0;
    _hardware = hardware;
    _transport = transport;
    _probeRequests = _probeFailures = _passiveDwells = 0;
    _drainRetries = 0;
    _failure = Failure::None;
    _homeRestored = true;
    _hardwareEntered = false;
    _away = false;
    _outputPaused = false;
    _finishEarly = false;
    _leaveCompleted = false;
    _leaveResumeOutput = false;
    _leaveRestoreHome = false;
    _leaveRequested = false;
    _nextDelayMs = 1;
    _entered = true;
    _phase = Phase::Drain;
    pauseOutput(true);
    if (!_hardware.enter(_hardware.context, _mode)) {
        finish(false, Failure::Enter, false);
        return false;
    }
    _hardwareEntered = true;
    return true;
}

void RTL8822CScanController::pauseOutput(bool paused) {
    if (_mode == Mode::Connected && _outputPaused != paused) {
        _outputPaused = paused;
        _transport.setOutputPaused(_transport.context, paused);
    }
}

bool RTL8822CScanController::drainReady() {
    DrainResult result = _hardware.drain(_hardware.context);
    if (result == DrainResult::Failed) {
        finish(false, Failure::Drain, true);
        return false;
    }
    if (result == DrainResult::Busy) {
        if (++_drainRetries >= 40) {
            finish(false, _phase == Phase::Dwell ? Failure::DwellDrainTimeout :
                                                   Failure::DrainTimeout, true);
        } else {
            _nextDelayMs = 5;
        }
        return false;
    }
    _drainRetries = 0;
    return true;
}

bool RTL8822CScanController::advance() {
    if (!_entered) return _phase == Phase::Complete;
    if (_phase == Phase::Leave) {
        finalizeLeave(_hardware.pollLeave(_hardware.context));
        return _entered || _phase == Phase::Complete;
    }
    if (_finishEarly) {
        pauseOutput(true);
        if (!drainReady()) return _entered;
        finish(true, Failure::None, true);
        return _entered || _phase == Phase::Complete;
    }
    if (_phase == Phase::Drain) {
        if (!drainReady()) return _entered;
        if (_index == _count) {
            finish(true, Failure::None, false);
            return true;
        }
        // Tune can fail after partially programming the radio. Cancellation
        // must restore the home channel even when tune did not return success.
        _away = _mode == Mode::Connected;
        _homeRestored = !_away;
        if (!_hardware.tune(_hardware.context, _channels[_index])) {
            finish(false, Failure::Tune, true);
            return false;
        }
        if (_channels[_index].activeProbe) {
            ++_probeRequests;
            if (!_hardware.probe(_hardware.context)) ++_probeFailures;
        } else {
            ++_passiveDwells;
        }
        _phase = Phase::Dwell;
        _nextDelayMs = _channels[_index].dwellMs;
        return true;
    }
    if (_phase == Phase::Dwell) {
        if (!drainReady()) return _entered;
        if (_mode == Mode::Connected) {
            if (!_hardware.restoreHome(_hardware.context)) {
                finish(false, Failure::RestoreHome, true);
                return false;
            }
            _away = false;
            _homeRestored = true;
            _phase = Phase::Home;
            pauseOutput(false);
            _nextDelayMs = 65;
        } else {
            ++_index;
            _phase = Phase::Drain;
            _nextDelayMs = 1;
        }
        return true;
    }
    if (_phase == Phase::Home) {
        pauseOutput(true);
        ++_index;
        _phase = Phase::Drain;
        _nextDelayMs = 1;
        return true;
    }
    finish(false, Failure::Cancelled, true);
    return false;
}

bool RTL8822CScanController::requestEarlyCompletion() {
    if (!_entered || _phase == Phase::Leave || _finishEarly) return false;
    _finishEarly = true;
    return true;
}

void RTL8822CScanController::finish(bool completed, Failure failure, bool restoreHome,
                                   bool resumeOutput) {
    if (!_entered) return;
    if (_phase == Phase::Leave) return;
    pauseOutput(true);
    if (_mode == Mode::Connected && _away) {
        _homeRestored = restoreHome && _hardware.restoreHome(_hardware.context);
        if (_homeRestored) _away = false;
        else if (completed) {
            completed = false;
            failure = Failure::RestoreHome;
        }
    }
    _leaveCompleted = completed;
    _leaveResumeOutput = resumeOutput;
    _leaveRestoreHome = restoreHome;
    _leaveRequested = true;
    _phase = Phase::Leave;
    _failure = failure;
    _nextDelayMs = 1;
    finalizeLeave(_hardwareEntered ? _hardware.leave(_hardware.context, completed)
                                   : LeaveResult::Closed);
}

void RTL8822CScanController::finalizeLeave(LeaveResult result) {
    if (!_entered || _phase != Phase::Leave) return;
    if (result == LeaveResult::Pending) {
        _nextDelayMs = 1;
        return;
    }
    _entered = false;
    _hardwareEntered = false;
    _leaveRequested = false;
    _nextDelayMs = 0;
    if (result == LeaveResult::Failed) {
        _phase = Phase::Cancelled;
        _failure = Failure::Leave;
        return;
    }
    _phase = _leaveCompleted && _failure == Failure::None ?
        Phase::Complete : Phase::Cancelled;
    if (_leaveResumeOutput && _homeRestored)
        pauseOutput(false);
}

void RTL8822CScanController::cancel(bool restoreHome, bool resumeOutput) {
    if (_phase == Phase::Leave) return;
    finish(false, Failure::Cancelled, restoreHome, resumeOutput);
}

const char* RTL8822CScanController::failureName() const {
    switch (_failure) {
        case Failure::None: return "complete";
        case Failure::Enter: return "scan-enter-failed";
        case Failure::Drain: return "scan-drain-failed";
        case Failure::DrainTimeout: return "beq-drain-timeout";
        case Failure::DwellDrainTimeout: return "mgmt-drain-timeout";
        case Failure::Tune: return "scan-channel-failed";
        case Failure::RestoreHome: return "home-restore-failed";
        case Failure::Leave: return "scan-leave-failed";
        case Failure::Cancelled: return "scan-cancelled";
    }
    return "invalid-phase";
}
