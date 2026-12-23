#ifndef RTW_MGMT_REPORT_HPP
#define RTW_MGMT_REPORT_HPP

#include "RtwMgmtTx.hpp"

// RTL8822C RX descriptor and rtw88 C2H layouts. No native Apple ABI involved.
// C2H payload lengths include the two-byte command header, with no 802.11 FCS.
struct RtwMgmtReport {
    enum class Kind : uint8_t { Data, Malformed, Other, Report };
    Kind kind = Kind::Malformed;
    uint8_t format = 0, sequence = 0, status = 0xff;
    uint16_t length = 0, offset = 0;
    uint32_t descriptor0 = 0, descriptor2 = 0;
    uint8_t bytes = 0, raw[16] = {};

    static RtwMgmtReport decode(const uint8_t *slot, size_t capacity) {
        RtwMgmtReport out;
        if (!slot || capacity < 24 || capacity > 12288) return out;
        out.descriptor0 = u32(slot);
        out.descriptor2 = u32(slot + 8);
        if (!(out.descriptor2 & (1U << 28))) { out.kind = Kind::Data; return out; }
        out.length = static_cast<uint16_t>(out.descriptor0 & 0x3fff);
        out.offset = static_cast<uint16_t>(24 + ((out.descriptor0 >> 16) & 15) * 8 +
                                               ((out.descriptor0 >> 24) & 3));
        if (out.offset > capacity || out.length > capacity - out.offset) return out;
        out.bytes = static_cast<uint8_t>(out.length < sizeof(out.raw) ? out.length : sizeof(out.raw));
        memcpy(out.raw, slot + out.offset, out.bytes);
        if ((out.descriptor0 & 0xc000) || out.length < 2) return out;
        const uint8_t *p = slot + out.offset;
        if (p[0] == 0x03) {
            if (out.length < 9) return out;
            out.format = 0;
            out.sequence = p[8] & 0xfc;
            out.status = p[2] & 0xc0;
        } else if (p[0] == 0xff) {
            if (out.length < 3) return out;
            if (p[2] != 0x0f) { out.kind = Kind::Other; return out; }
            if (out.length < 12) return out;
            out.format = 1;
            out.sequence = p[10] & 0xfc;
            out.status = p[11] & 0xc0;
        } else { out.kind = Kind::Other; return out; }
        out.kind = Kind::Report;
        return out;
    }

private:
    static uint32_t u32(const uint8_t *p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
               (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }
};

struct RtwProbeRequest {
    static constexpr size_t Capacity = 96;
    struct Target {
        uint8_t bssid[6] = {}, ssid[32] = {}, ssidLength = 0, channel = 0;
        int16_t rssi = -127;
        uint64_t seenMS = 0;
    };
    static bool unicast(const uint8_t *mac) {
        if (!mac || (mac[0] & 1)) return false;
        uint8_t any = 0;
        for (unsigned i = 0; i < 6; ++i) any |= mac[i];
        return any != 0;
    }
    static bool sweepChannel(uint8_t ch) {
        return ch == 1 || ch == 6 || ch == 11 || ch == 36 || ch == 40 ||
               ch == 44 || ch == 48 || ch == 149;
    }
    static bool supports6Mbps(const uint8_t *ies, size_t bytes) {
        if (!ies || bytes > 2048) return false;
        bool found = false;
        for (size_t pos = 0; pos < bytes;) {
            if (bytes - pos < 2) return false;
            const uint8_t tag = ies[pos++], len = ies[pos++];
            if (len > bytes - pos) return false;
            if (tag == 1 || tag == 50)
                for (size_t i = 0; i < len; ++i) found |= (ies[pos + i] & 0x7f) == 12;
            pos += len;
        }
        return found;
    }
    // Destination/SSID are owned target bytes from a validated received BSS.
    static size_t build(uint8_t *out, size_t capacity, const uint8_t *station,
                        uint8_t channel, const Target *target = nullptr) {
        if (!out || !unicast(station) || !sweepChannel(channel) ||
            (target && (!unicast(target->bssid) || !target->ssidLength ||
                        target->ssidLength > 32 || target->channel != channel))) return 0;
        const size_t ssidBytes = target ? target->ssidLength : 0;
        const size_t bytes = 36 + ssidBytes + (channel <= 14 ? 3 : 0);
        if (capacity < bytes) return 0;
        memset(out, 0, bytes);
        out[0] = 0x40;
        memset(out + 4, 0xff, 6);
        memcpy(out + 10, station, 6);
        memset(out + 16, 0xff, 6);
        if (target) {
            memcpy(out + 4, target->bssid, 6);
            memcpy(out + 16, target->bssid, 6);
        }
        out[24] = 0; out[25] = static_cast<uint8_t>(ssidBytes);
        if (target) memcpy(out + 26, target->ssid, ssidBytes);
        size_t pos = 26 + ssidBytes;
        const uint8_t rates2[] = {0x82,0x84,0x8b,0x96,0x0c,0x12,0x18,0x24};
        const uint8_t rates5[] = {0x8c,0x12,0x98,0x24,0xb0,0x48,0x60,0x6c};
        out[pos++] = 1; out[pos++] = 8;
        memcpy(out + pos, channel <= 14 ? rates2 : rates5, 8); pos += 8;
        if (channel <= 14) { out[pos++] = 3; out[pos++] = 1; out[pos++] = channel; }
        return pos;
    }
};

// Fixed-lifetime owner of firmware management TX reports.
// Caller serializes all methods with the RX resource mutex. No sequence reuse,
// borrowed RX/TX pointers, callbacks, allocations, or radio ownership here.
class RtwManagementProbe {
public:
    static constexpr size_t Rounds = 3, Count = Rounds * 2;
    static constexpr uint64_t TimeoutMS = 500, FreshMS = 30000;
    enum class State : uint8_t { Unused, Reserved, Waiting, FirmwareSuccess,
                                FirmwareError, SubmitFailed, TimedOut, Cancelled };
    struct Record {
        State state = State::Unused;
        bool unicast = false, reclaimed = false, channelChanged = false, macChanged = false;
        bool reportAfterReclaim = false;
        uint8_t sequence = 0, channel = 0, station[6] = {};
        uint64_t submittedMS = 0, reportMS = 0, responses = 0;
        uint32_t submission = 0;
        RtwMgmtTx::Receipt receipt;
        RtwMgmtReport report;
        uint8_t frameBytes = 0, frame[RtwProbeRequest::Capacity] = {};
    };
    struct Stats {
        uint64_t c2h = 0, malformed = 0, other = 0, matched = 0;
        uint64_t unmatched = 0, duplicate = 0, late = 0;
    };

    const RtwProbeRequest::Target &target() const { return _target; }
    size_t rounds() const { return _rounds; }
    const Record &record(size_t index) const { return _records[index]; } // index < Count
    const Stats &stats() const { return _stats; }
    const RtwMgmtReport &lastC2H() const { return _lastC2H; }
    const RtwMgmtReport &lastMalformed() const { return _lastMalformed; }
    bool stopped() const { return _stopped; }

    // Only the caller's fully validated, measured, 6-Mbps-capable BSS enters here.
    void consider(const RtwProbeRequest::Target &target) {
        if (_stopped || !RtwProbeRequest::unicast(target.bssid) ||
            !target.ssidLength || target.ssidLength > 32 ||
            !RtwProbeRequest::sweepChannel(target.channel) || target.rssi > 0) return;
        const bool same = !memcmp(_target.bssid, target.bssid, 6) &&
            _target.channel == target.channel && _target.ssidLength == target.ssidLength &&
            !memcmp(_target.ssid, target.ssid, target.ssidLength);
        if (same && target.seenMS >= _target.seenMS) { _target = target; return; }
        if (_rounds || target.rssi < -70) return;
        if (!_target.ssidLength || target.rssi > _target.rssi ||
            (target.seenMS >= _target.seenMS && target.seenMS - _target.seenMS > FreshMS))
            _target = target;
    }

    // Returns the first record index or Count when no record is due.
    size_t beginPair(uint8_t channel, const uint8_t *station, uint64_t now) {
        if (_stopped || _rounds == Rounds || !_target.ssidLength || _target.rssi < -70 ||
            channel != _target.channel || _target.seenMS > now ||
            now - _target.seenMS > FreshMS || !RtwProbeRequest::unicast(station)) return Count;
        for (const auto &r : _records)
            if (r.state == State::Waiting || r.state == State::Reserved) return Count;
        const size_t first = _rounds++ * 2;
        for (size_t i = first; i < first + 2; ++i) {
            auto &r = _records[i];
            r.state = State::Reserved; r.unicast = (i & 1) != 0;
            r.sequence = static_cast<uint8_t>((i + 1) << 2);
            r.channel = channel;
            memcpy(r.station, station, 6);
        }
        return first;
    }

    void submitted(size_t index, RtwMgmtTx::Result result, const RtwMgmtTx::Receipt &receipt,
                   const uint8_t *frame, size_t bytes, uint64_t now) {
        if (index >= Count || _records[index].state != State::Reserved) return;
        auto &r = _records[index];
        r.submission = static_cast<uint32_t>(result);
        r.submittedMS = now;
        if (result != RtwMgmtTx::Result::Submitted || !receipt.serial ||
            receipt.sequence != r.sequence || !frame || bytes > sizeof(r.frame) || bytes < 24) {
            r.state = State::SubmitFailed; return;
        }
        r.receipt = receipt;
        r.frameBytes = static_cast<uint8_t>(bytes);
        memcpy(r.frame, frame, bytes);
        r.state = State::Waiting;
    }

    void poll(uint64_t now, uint64_t reclaimed, uint8_t channel, const uint8_t *station) {
        for (auto &r : _records) {
            if (r.receipt.serial && r.receipt.serial <= reclaimed) r.reclaimed = true;
            if (r.state != State::Waiting) continue;
            r.channelChanged |= channel != r.channel;
            r.macChanged |= !station || memcmp(station, r.station, 6) != 0;
            if (now >= r.submittedMS && now - r.submittedMS >= TimeoutMS) r.state = State::TimedOut;
        }
    }

    void receive(const RtwMgmtReport &report, uint64_t now) {
        if (report.kind == RtwMgmtReport::Kind::Data) return;
        ++_stats.c2h; _lastC2H = report;
        if (report.kind == RtwMgmtReport::Kind::Malformed) {
            ++_stats.malformed; _lastMalformed = report; return;
        }
        if (report.kind == RtwMgmtReport::Kind::Other) { ++_stats.other; return; }
        for (auto &r : _records) {
            if (r.sequence != report.sequence || !r.receipt.serial) continue;
            if (r.state == State::FirmwareSuccess || r.state == State::FirmwareError) {
                ++_stats.duplicate; return;
            }
            if (r.state == State::Waiting && now >= r.submittedMS &&
                now - r.submittedMS >= TimeoutMS) r.state = State::TimedOut;
            if (r.state != State::Waiting || now < r.submittedMS) {
                if ((r.state == State::TimedOut || r.state == State::Cancelled) &&
                    r.report.kind != RtwMgmtReport::Kind::Report) {
                    r.report = report; r.reportMS = now; r.reportAfterReclaim = r.reclaimed;
                }
                ++_stats.late;
                return; // Keep the terminal failure; late evidence cannot reopen it.
            }
            r.report = report; r.reportMS = now; r.reportAfterReclaim = r.reclaimed;
            r.state = report.status ? State::FirmwareError : State::FirmwareSuccess;
            ++_stats.matched;
            return;
        }
        ++_stats.unmatched;
    }

    // A response is extra receive evidence for the pair, not an echoed TX sequence.
    void response(const uint8_t *bssid, const uint8_t *destination, uint8_t channel, uint64_t now) {
        if (!bssid || !destination || memcmp(bssid, _target.bssid, 6)) return;
        for (auto &r : _records) {
            if (!r.receipt.serial || r.state == State::Cancelled || r.channelChanged ||
                r.macChanged || channel != r.channel || memcmp(destination, r.station, 6) ||
                now < r.submittedMS || now - r.submittedMS >= TimeoutMS) continue;
            ++r.responses;
        }
    }

    void cancel() {
        _stopped = true;
        for (auto &r : _records)
            if (r.state == State::Waiting || r.state == State::Reserved) r.state = State::Cancelled;
    }
    static const char *stateName(State state) {
        switch (state) {
            case State::Unused: return "unused";
            case State::Reserved: return "reserved";
            case State::Waiting: return "waiting-report";
            case State::FirmwareSuccess: return "firmware-success";
            case State::FirmwareError: return "firmware-error";
            case State::SubmitFailed: return "submit-failed";
            case State::TimedOut: return "report-timeout";
            case State::Cancelled: return "cancelled";
        }
        return "invalid";
    }

private:
    RtwProbeRequest::Target _target;
    Record _records[Count];
    Stats _stats;
    RtwMgmtReport _lastC2H, _lastMalformed;
    size_t _rounds = 0;
    bool _stopped = false;
};

#endif
