#ifndef RTW_SCAN_COMPLETION_HPP
#define RTW_SCAN_COMPLETION_HPP

#include <stdint.h>

// Local timer ownership only. All access is serialized by the native queue.
class RtwScanCompletion {
public:
    enum class Phase { Idle, Armed, Failed, Stopped };
    struct Delivery {
        uint64_t generation;
        int status;
    };

    bool schedule(uint64_t deadline, int status, bool abort) {
        if (abort ? (_phase != Phase::Armed && _phase != Phase::Failed)
                  : (_phase != Phase::Idle)) {
            return false;
        }
        ++_generation;
        _deadline = deadline;
        _status = status;
        _phase = Phase::Armed;
        return true;
    }

    void schedulingFailed(bool abort) {
        _phase = abort ? Phase::Failed : Phase::Idle;
    }

    bool takeDue(uint64_t now, Delivery &delivery) {
        if (_phase != Phase::Armed || now < _deadline) return false;
        delivery = {_generation, _status};
        // Native completion can synchronously dispatch the next request.
        _phase = Phase::Idle;
        return true;
    }

    // One accepted request can have several asynchronous radio dwells.
    bool defer(uint64_t deadline) {
        if (_phase != Phase::Armed) return false;
        _deadline = deadline;
        return true;
    }

    void finishWithStatus(int status) {
        if (_phase == Phase::Armed) _status = status;
    }

    bool isCurrent(const Delivery &delivery) const {
        return _generation == delivery.generation && _phase == Phase::Idle;
    }

    void deliveryFailed(const Delivery &delivery) {
        if (isCurrent(delivery)) _phase = Phase::Failed;
    }

    void stop() {
        ++_generation;
        _phase = Phase::Stopped;
    }

    void restart() {
        if (_phase != Phase::Stopped) return;
        _deadline = 0;
        _status = 0;
        _phase = Phase::Idle; // Keep the generation monotonic across power cycles.
    }

    Phase phase() const { return _phase; }
    uint64_t deadline() const { return _deadline; }
    uint64_t generation() const { return _generation; }

private:
    Phase _phase = Phase::Idle;
    uint64_t _generation = 0;
    uint64_t _deadline = 0;
    int _status = 0;
};

#endif
