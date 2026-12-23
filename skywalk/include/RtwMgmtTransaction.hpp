#ifndef RTW_MGMT_TRANSACTION_HPP
#define RTW_MGMT_TRANSACTION_HPP

#include "RtwMgmtReport.hpp"

// Operational report lifetime, independent of a reusable DMA slot. Six-bit
// firmware tokens have no generation field: do not recycle them without a
// firmware reset. Exhaustion is explicit, never a probabilistic stale match.
class RtwMgmtTransaction {
public:
    static constexpr size_t Count = 63, None = Count;
    static constexpr uint64_t ReportMS = 250;
    enum class State : uint8_t { Unused, Waiting, Success, Error, TimedOut, SubmitFailed };
    struct Record {
        State state = State::Unused;
        bool reclaimed = false;
        uint64_t generation = 0, submittedMS = 0, reportMS = 0;
        RtwMgmtTx::Receipt receipt;
        RtwMgmtReport report;
        RtwMgmtTx::Result submission = RtwMgmtTx::Result::InvalidBuffer;
    };
    struct Stats {
        uint64_t matched = 0, duplicate = 0, late = 0, unmatched = 0, malformed = 0;
        uint64_t other = 0, c2h = 0;
    };

    size_t available() const { return Count - _used; }
    size_t used() const { return _used; }
    const Record &record(size_t index) const { return _records[index]; }
    const Stats &stats() const { return _stats; }
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    const RtwMgmtReport &lastC2H() const { return _lastC2H; }
    const RtwMgmtReport &lastRejected() const { return _lastRejected; }
#endif
    template <typename IO>
    size_t submit(IO &io, uint64_t generation, const uint8_t *frame, size_t bytes,
                  bool band5, const RtwMgmtTx::FramePolicy &policy, uint64_t now) {
        if (_used == Count) return None;
        const size_t index = _used++;
        auto &r = _records[index];
        r.generation = generation;
        r.submittedMS = now;
        const RtwMgmtTx::ReportRequest request{static_cast<uint8_t>((index + 1) << 2)};
        r.submission = io.submit(frame, bytes, band5, request, r.receipt, policy);
        if (r.submission == RtwMgmtTx::Result::Submitted)
            r.state = r.receipt.serial && r.receipt.sequence == request.sequence ? State::Waiting : State::TimedOut;
        else r.state = r.receipt.serial ? State::TimedOut : State::SubmitFailed;
        return index;
    }
    void poll(uint64_t now, uint64_t reclaimed) {
        for (size_t i = 0; i < _used; ++i) {
            auto &r = _records[i];
            if (r.receipt.serial && r.receipt.serial <= reclaimed) r.reclaimed = true;
            if (r.state == State::Waiting && now >= r.submittedMS &&
                now - r.submittedMS >= ReportMS) r.state = State::TimedOut;
        }
    }
    void receive(const RtwMgmtReport &report, uint64_t now) {
        if (report.kind == RtwMgmtReport::Kind::Data) return;
        ++_stats.c2h;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        _lastC2H = report;
#endif
        if (report.kind == RtwMgmtReport::Kind::Malformed) { ++_stats.malformed; rejected(report); return; }
        if (report.kind != RtwMgmtReport::Kind::Report) { ++_stats.other; rejected(report); return; }
        const size_t index = report.sequence ? (report.sequence >> 2) - 1 : Count;
        if (index >= _used || (report.sequence & 3)) { ++_stats.unmatched; rejected(report); return; }
        auto &r = _records[index];
        if (r.state == State::Success || r.state == State::Error) { ++_stats.duplicate; return; }
        if (r.state != State::Waiting || now < r.submittedMS || now - r.submittedMS >= ReportMS) {
            if (r.state == State::Waiting) r.state = State::TimedOut;
            ++_stats.late;
            rejected(report);
            return;
        }
        r.report = report;
        r.reportMS = now;
        r.state = report.status == 0 ? State::Success : State::Error;
        ++_stats.matched;
    }
    bool settled(size_t index) const {
        if (index == None) return true;
        const auto &r = _records[index];
        return r.state == State::SubmitFailed ||
            ((r.state == State::Success || r.state == State::Error) && r.reclaimed);
    }
    bool uncertain(size_t index, uint64_t now) const {
        if (index == None) return false;
        const auto &r = _records[index];
        return r.state == State::TimedOut ||
            (r.receipt.serial && !r.reclaimed && now >= r.submittedMS &&
             now - r.submittedMS >= ReportMS);
    }
private:
    void rejected(const RtwMgmtReport &report) {
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        _lastRejected = report;
#else
        (void)report;
#endif
    }
    Record _records[Count];
    Stats _stats;
    size_t _used = 0;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    RtwMgmtReport _lastC2H, _lastRejected;
#endif
};

#endif
