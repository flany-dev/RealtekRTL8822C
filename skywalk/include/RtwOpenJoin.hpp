#ifndef RTW_OPEN_JOIN_HPP
#define RTW_OPEN_JOIN_HPP

#include "RtwJoin.hpp"
#include "RtwMgmtTransaction.hpp"

// Serialized adapter core. IO methods only tune or submit under the resource
// mutex; native callbacks are deliberately absent. Native association handoff
// is returned before calling WCL, after dropping that mutex, and tolerates
// reentrant joins.
class RtwOpenJoin {
public:
    enum class Stage : uint8_t { Idle, Drain, Exchange, NativeHandoff, Rollback, Departure, Ready, Connected, LinkLost, Securing };
    enum class Outcome : uint8_t { Pending, DataUnavailable, AuthRejected, AssocRejected,
                                   PeerLeft, Timeout, Transport, Cancelled, RadioFailure };
    struct Completion {
        uint64_t generation = 0;
        Outcome outcome = Outcome::Pending;
        uint8_t bssid[6] = {};
        uint8_t channel = 0;
        uint16_t airStatus = 0;
        uint16_t peerReason = 0;
        bool keyExchangeFailed = false;
        bool associated = false, waitingForProof = false;
        bool abort = false;
    };
    struct Handoff {
        uint64_t generation = 0;
        uint8_t bssid[6] = {};
        uint16_t aid = 0;
        uint16_t authStatus = 0;
        uint16_t assocStatus = 0;
        RtwStationPolicy::Width width;
        uint32_t vhtMask = 0;
        bool htNegotiated = false;
        bool shortGI = false;
        uint8_t htMcs0 = 0;
        uint8_t htMcs1 = 0;
        uint8_t htAmpduParams = 0;
        RtwWmmParameters wmm;
    };
    static constexpr uint64_t DrainMS = 250;
    // Leave room for departure and native completion within the 10 s
    // Apple80211 wait. Apply this limit only after M2 submission.
    static constexpr uint64_t KeyProofMS = 5500;
    static constexpr uint64_t BeaconLossMS = 6000;
    static constexpr size_t MaxSubmissions = RtwJoin::MaxAttempts * 2 + 1;
    static constexpr size_t ExtendedBssBytes = 0x1e0;
    static constexpr size_t TrafficCountersBytes = 0x38;

    static bool managementRate(const RtwJoinPlan &plan, uint8_t &descriptorRate) {
        if (!plan.rateCount || plan.rateCount > sizeof(plan.rates)) return false;
        const uint8_t rates[] = {2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108};
        // A basic rate is part of the received BSS's mandatory rate set.
        // Do not silently fall back to 6 Mbps on a CCK-only 2.4 GHz AP.
        for (size_t i = plan.channel > 13 ? 4 : 0; i < sizeof(rates); ++i)
            for (uint8_t j = 0; j < plan.rateCount; ++j)
                if ((plan.rates[j] & 0x80) && (plan.rates[j] & 0x7f) == rates[i]) {
                    descriptorRate = static_cast<uint8_t>(i);
                    return true;
                }
        return false;
    }
    bool begin(const RtwJoinPlan &plan, const uint8_t *mac, uint8_t previousChannel, uint64_t now,
               bool replaceDeparture = false, bool needsBeacon = false) {
        uint8_t rate = 0;
        if (_stopped || _radioFault || _reports.available() < MaxSubmissions ||
            (plan.security != RtwJoinPlan::Security::Open &&
             (plan.security != RtwJoinPlan::Security::WPA2PSK || !RtwJoinPolicy::rsnCCMPPSK(plan.rsn, plan.rsnLength, true))) || !mac ||
            !RtwJoinRequest::unicast(mac) || !managementRate(plan, rate) ||
            !RtwJoinRequest::channel(uint16_t((previousChannel > 13 ? 0xd000 : 0x1000) | previousChannel)))
            return false;
        if (active()) {
            if (!replaceDeparture || !cancelDeparture()) return false;
            // Drain any submitted departure before changing channel. Preserve the
            // original scan channel for rollback across replacement generations.
            previousChannel = _previousChannel;
        }
        ++_generation;
        _plan = plan;
        memcpy(_mac, mac, 6);
        _previousChannel = previousChannel;
        _policy.rate = rate;
        _policy.softwareSequence = true;
        _outcome = Outcome::Pending;
        _stage = Stage::Drain;
        _needsBeacon = needsBeacon;
        _startedMS = _stageMS = _lastApActivityMS = now;
        _last = RtwMgmtTransaction::None;
        _first = _reports.used();
        _txCount = 0;
        _tuned = _published = _abort = _authObserved = _assocObserved = false;
        _keysInstalled = false;
        _awaitingProof = _keyExchangeFailed = false;
        _handoffTaken = _wasConnected = _linkLostPending = false;
        _authStatus = _assocStatus = _aid = _peerReason = _linkLostReason = 0;
        _departureBytes = 0;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        _authRXBytes = _assocRXBytes = _lastTXBytes = 0;
        memset(_txFrameBytes, 0, sizeof(_txFrameBytes));
        memset(_rxCounts, 0, sizeof(_rxCounts));
#endif
        return true;
    }
    void abort(uint64_t now) {
        if (_stopped) return;
        _abort = true;
        if (_stage == Stage::Idle) {
            ++_generation;
            _startedMS = now;
            _txCount = 0;
            _first = _reports.used();
            _last = RtwMgmtTransaction::None;
            _plan = {};
            _authObserved = _assocObserved = _wasConnected = _linkLostPending = false;
            _authStatus = _assocStatus = _aid = _linkLostReason = _peerReason = 0;
            _awaitingProof = _keyExchangeFailed = false;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
            _authRXBytes = _assocRXBytes = _lastTXBytes = 0;
            memset(_rxCounts, 0, sizeof(_rxCounts));
#endif
            _outcome = Outcome::Cancelled;
            _stage = Stage::Ready; // Async native abort acknowledgement, no radio work.
        } else if (_stage == Stage::Ready) _outcome = Outcome::Cancelled;
        else rollback(Outcome::Cancelled, now);
    }
    void stop() {
        _stopped = true;
        _engine.cancel();
        _stage = Stage::Idle;
        // DMA/firmware records are retained until the hardware owner is torn down.
    }
    bool active() const { return _stage != Stage::Idle; }
    bool ownsRadio() const { return active() || _radioFault; }
    bool radioFault() const { return _radioFault; }
    bool stopped() const { return _stopped; }
    Stage stage() const { return _stage; }
    Outcome outcome() const { return _outcome; }
    uint64_t generation() const { return _generation; }
    void startGenerationAfter(uint64_t previous) { _generation = previous; }
    uint64_t startedMS() const { return _startedMS; }
    const RtwMgmtTransaction &reports() const { return _reports; }
    uint8_t rate() const { return _policy.rate; }
    uint16_t aid() const { return _aid; }
    uint16_t authStatus() const { return _authStatus; }
    uint16_t assocStatus() const { return _assocStatus; }
    bool authObserved() const { return _authObserved; }
    bool assocObserved() const { return _assocObserved; }
    bool handoffActive() const { return _stage == Stage::NativeHandoff; }
    bool handoffTaken() const { return _handoffTaken; }
    bool connected() const { return _stage == Stage::Connected; }
    bool waitingForBeacon() const { return _stage == Stage::Drain && _tuned && _needsBeacon; }
    bool confirmBeacon(const RtwJoinPlan &fresh) {
        uint8_t rate = 0;
        if (!waitingForBeacon() || fresh.channel != _plan.channel || fresh.security != _plan.security ||
            memcmp(fresh.bssid, _plan.bssid, 6) || fresh.ssidLength != _plan.ssidLength ||
            memcmp(fresh.ssid, _plan.ssid, _plan.ssidLength) || !managementRate(fresh, rate)) return false;
        _plan = fresh;
        _policy.rate = rate;
        _needsBeacon = false;
        return true;
    }
    // Keep the WCL link and associated BSS closed until the protected
    // handshake completes. A failed supplicant sends just the D5 result.
    bool bssQueryActive() const {
        return (_stage == Stage::NativeHandoff && _handoffTaken) || connected();
    }
    uint8_t txCount() const { return _txCount; }
    size_t lastRecord() const { return _last; }
    size_t firstRecord() const { return _first; }
    const RtwJoinPlan &plan() const { return _plan; }
    RtwJoin::Phase airPhase() const { return _engine.phase(); }
    void report(const RtwMgmtReport &report, uint64_t now) { _reports.receive(report, now); }
    void noteApActivity(uint64_t now) {
        if (_stage == Stage::Connected) _lastApActivityMS = now;
    }
    void noteKeyProgress(uint64_t generation, bool waitingForProof, uint64_t now) {
        if (_stage != Stage::Securing || _generation != generation) return;
        if (waitingForProof && !_awaitingProof) _proofStartedMS = now;
        _awaitingProof = waitingForProof;
    }

    // Called while this RX slot is owned and after any old-channel batch was
    // drained. No borrowed frame or descriptor survives this call.
    void receiveSlot(const uint8_t *slot, size_t capacity, uint8_t channel, uint64_t now) {
        if ((_stage != Stage::Exchange && _stage != Stage::Connected && _stage != Stage::Securing) ||
            !slot || capacity < 24 || capacity > 12288) return;
        const uint32_t w0 = RtwJoinRequest::u32(slot), w2 = RtwJoinRequest::u32(slot + 8);
        const size_t n = w0 & 0x3fff, offset = 24 + ((w0 >> 16) & 15) * 8 + ((w0 >> 24) & 3);
        if (offset > capacity || n > capacity - offset || n < 28 || n > 4096) { countRX(0); return; }
        const uint8_t *f = slot + offset;
        if (_stage == Stage::Connected) {
            // n includes the FCS. Only a complete beacon on the home channel
            // may extend the inactivity deadline. Hardware has checked its CRC.
            if (f[0] == 0x80 && n >= 40 && channel == _plan.channel &&
                !(f[1] & 0xc7) && !(f[22] & 15) && !(w0 & 0xc000) && !(w2 & (1U << 28)) &&
                !memcmp(f + 10, _plan.bssid, 6) && !memcmp(f + 16, _plan.bssid, 6)) {
                _lastApActivityMS = now;
                return;
            }
            // Require both reason bytes before the four-byte FCS. This
            // station has no PMF or management-fragment reassembly.
            if ((f[0] != 0xc0 && f[0] != 0xa0) || n < 30 || (f[1] & 0xc7) || (f[22] & 15)) return;
        }
        if (memcmp(f + 4, _mac, 6) || memcmp(f + 10, _plan.bssid, 6) ||
            memcmp(f + 16, _plan.bssid, 6)) return;
        if ((w0 & 0xc000) || (w2 & (1U << 28))) { countRX(1); return; }
        const size_t phyOffset = 24 + ((w0 >> 24) & 3);
        const auto signal = rtwDecodeRxSignal(slot + phyOffset, offset - phyOffset, (w0 & (1U << 26)) != 0);
        if (channel != _plan.channel || (signal.channel && signal.channel != _plan.channel)) {
            countRX(2); return;
        }
        if (rtwScanFrameCRC32(f, n - 4) != RtwJoinRequest::u32(f + n - 4)) { countRX(3); return; }
        if (_stage == Stage::Connected) {
            _peerReason = RtwJoinRequest::u16(f + 24);
            _linkLostReason = _peerReason;
            _linkLostPending = true;
            _engine.cancel();
            _stage = Stage::LinkLost;
            _stageMS = now;
            countRX(5);
            return;
        }
        if (!_engine.receive(_engine.generation(), f, n - 4, now)) { countRX(4); return; }
        if (_stage == Stage::Securing && _engine.phase() == RtwJoin::Phase::Failed) {
            _peerReason = _engine.status();
            rollback(Outcome::PeerLeft, now);
            return;
        }
        countRX(5);
        if (f[0] == 0xb0 && n >= 34) {
            _authObserved = true;
            _authStatus = RtwJoinRequest::u16(f + 28);
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
            _authRXBytes = static_cast<uint16_t>(n < sizeof(_authRX) ? n : sizeof(_authRX));
            memcpy(_authRX, f, _authRXBytes);
#endif
        } else if (f[0] == 0x10 && n >= 34) {
            _assocObserved = true;
            _assocStatus = RtwJoinRequest::u16(f + 26);
            _aid = _engine.aid();
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
            _assocRXBytes = static_cast<uint16_t>(n < sizeof(_assocRX) ? n : sizeof(_assocRX));
            memcpy(_assocRX, f, _assocRXBytes);
#endif
        } else if (f[0] == 0xc0 || f[0] == 0xa0) _peerReason = _engine.status();
    }

    // The caller polls RX first, then steps on the native queue. io.pending()
    // observes the current hardware consumer index; no busy loop or sleep.
    template <typename IO> void step(IO &io, uint64_t now, bool rxOK) {
        _reports.poll(now, io.reclaimed());
        if (_stopped || _stage == Stage::Idle || _stage == Stage::Ready) return;
        if (!rxOK) { block(Outcome::Transport); return; }
        if (_stage == Stage::Drain) {
            if (io.pending()) {
                if (elapsed(now, _stageMS) >= DrainMS) block(Outcome::Transport);
                return;
            }
            // A failed tune can leave hardware partially changed: restoration
            // must still be attempted before releasing the radio.
            if (!_tuned) {
                _tuned = true;
                _stageMS = now;
                if (!io.tune(_plan.channel)) rollback(Outcome::RadioFailure, now);
            }
            if (waitingForBeacon()) {
                if (elapsed(now, _stageMS) < DrainMS) return;
                rollback(Outcome::Timeout, now);
            }
            if (_stage == Stage::Drain) {
                if (!_engine.begin(_plan, _mac, now)) rollback(Outcome::Transport, now);
                else _stage = Stage::Exchange;
            }
        }
        if (_stage == Stage::Connected) {
            if (elapsed(now, _lastApActivityMS) >= BeaconLossMS) {
                _peerReason = 4;
                _linkLostReason = _peerReason;
                _linkLostPending = true;
                _engine.cancel();
                _stage = Stage::LinkLost;
                _stageMS = now;
                countRX(5);
            }
            return;
        }
        if (_stage == Stage::LinkLost) {
            if (io.pending()) {
                if (elapsed(now, _stageMS) >= DrainMS * 2) block(Outcome::Transport);
                return;
            }
            if (_tuned && !io.tune(_previousChannel)) { block(Outcome::RadioFailure); return; }
            _stage = Stage::Idle;
            return;
        }
        if (_stage == Stage::NativeHandoff || _stage == Stage::Securing) {
            // The native event is dispatched by the adapter outside this
            // mutex.  If that dispatch never happens, fail closed rather than
            // retaining radio ownership indefinitely.
            // Once the adapter takes the handoff, it must either finish it
            // synchronously or let this bounded timer release the radio.  A
            // failed mutex reacquire or a stalled native route must not leave
            // the transaction permanently active.
            if (now >= _engine.expires() || elapsed(now, _stageMS) >= RtwJoin::PortMS ||
                (securing() && _awaitingProof && elapsed(now, _proofStartedMS) >= KeyProofMS))
                rollback(Outcome::Timeout, now);
            return;
        }
        if (_reports.uncertain(_last, now)) { block(Outcome::Transport); return; }
        if (!_reports.settled(_last)) return;
        if (_stage == Stage::Exchange) {
            if (_last != RtwMgmtTransaction::None &&
                _reports.record(_last).state != RtwMgmtTransaction::State::Success)
                rollback(Outcome::Transport, now);
            else {
                _engine.tick(_engine.generation(), now);
                if (_engine.phase() == RtwJoin::Phase::Associated) {
                    // AP association alone cannot authorize a native packet
                    // port.  Hand the exact native association event to the
                    // adapter first; it will either observe an independently
                    // ready peer/data path or invoke the explicit fallback.
                    _stage = _plan.security == RtwJoinPlan::Security::WPA2PSK ? Stage::Securing : Stage::NativeHandoff;
                    _stageMS = now;
                    _handoffTaken = false;
                    return;
                } else if (_engine.phase() == RtwJoin::Phase::Failed) {
                    Outcome why = Outcome::Transport;
                    switch (_engine.failure()) {
                        case RtwJoin::Failure::Timeout: why = Outcome::Timeout; break;
                        case RtwJoin::Failure::AuthRejected: why = Outcome::AuthRejected; break;
                        case RtwJoin::Failure::AssocRejected: why = Outcome::AssocRejected; break;
                        case RtwJoin::Failure::PeerLeft: why = Outcome::PeerLeft; break;
                        default: break;
                    }
                    rollback(why, now);
                } else if (_engine.phase() == RtwJoin::Phase::AuthTx || _engine.phase() == RtwJoin::Phase::AssocTx) {
                    uint8_t frame[RtwJoin::FrameBytes];
                    const size_t bytes = _engine.frame(_engine.generation(), frame, sizeof(frame));
                    const bool sent = bytes && send(io, frame, bytes, now);
                    _engine.submitted(_engine.generation(), sent, now);
                    if (!sent) rollback(Outcome::Transport, now);
                    return;
                }
            }
        }
        if (_stage == Stage::Rollback) {
            if (_published && _departureBytes) {
                _stage = Stage::Departure;
                if (send(io, _departure, _departureBytes, now)) return;
                // An unsent departure does not establish AP cleanup.
                _outcome = _abort ? Outcome::Cancelled : Outcome::Transport;
            }
        }
        if (_stage == Stage::Rollback || _stage == Stage::Departure) {
            if (io.pending()) {
                if (elapsed(now, _stageMS) >= DrainMS * 2) block(Outcome::Transport);
                return;
            }
            if (_stage == Stage::Departure && _last != RtwMgmtTransaction::None &&
                _reports.record(_last).state != RtwMgmtTransaction::State::Success && !_abort)
                _outcome = Outcome::Transport;
            if (_tuned && !io.tune(_previousChannel)) { block(Outcome::RadioFailure); return; }
            _engine.cancel();
            _stage = _wasConnected ? Stage::Idle : Stage::Ready;
        }
    }
    bool takeCompletion(Completion &out) {
        if (_stopped || _stage != Stage::Ready) return false;
        out = {};
        out.generation = _generation;
        out.channel = _plan.channel;
        out.outcome = _outcome;
        out.abort = _abort;
        out.peerReason = _peerReason;
        out.associated = _assocObserved && !_assocStatus && _aid;
        out.waitingForProof = _awaitingProof;
        out.keyExchangeFailed = !_abort && !_radioFault && _keyExchangeFailed;
        memcpy(out.bssid, _plan.bssid, 6);
        if (_outcome == Outcome::AuthRejected) out.airStatus = _authStatus;
        if (_outcome == Outcome::AssocRejected) out.airStatus = _assocStatus;
        _stage = Stage::Idle;
        return true;
    }
    // A failed BB/RF or TXAGC write may have partially changed the PHY.
    // Roll back without attempting any more TX on that configuration.
    void invalidateTransmitProfile() {
        _published = false;
        _departureBytes = 0;
    }
    bool securing() const { return _stage == Stage::Securing; }
    void finishSecurity(uint64_t generation, bool installed, uint64_t now) {
        if (!securing() || generation != _generation || _stopped) return;
        if (!installed || !_handoffTaken || now >= _engine.expires() || elapsed(now, _stageMS) >= RtwJoin::PortMS) {
            rollback(Outcome::DataUnavailable, now);
            return;
        }
        _keysInstalled = installed;
        _stage = Stage::NativeHandoff;
        _handoffTaken = false;
    }
    bool takeSecuritySetup(Handoff &out) {
        if (!securing() || _handoffTaken || _stopped) return false;
        return fillHandoff(out);
    }
    bool takeHandoff(Handoff &out) {
        if (_stopped || _stage != Stage::NativeHandoff || _handoffTaken) return false;
        return fillHandoff(out);
    }
private:
    bool fillHandoff(Handoff &out) {
        out = {};
        out.generation = _generation;
        memcpy(out.bssid, _plan.bssid, sizeof(out.bssid));
        out.aid = _aid;
        out.authStatus = _authStatus;
        out.assocStatus = _assocStatus;
        out.width = _engine.width();
        out.vhtMask = _engine.vhtMask();
        out.htNegotiated = _engine.htNegotiated();
        out.shortGI = _engine.shortGI();
        out.htMcs0 = _engine.htMcs0();
        out.htMcs1 = _engine.htMcs1();
        out.htAmpduParams = _engine.htAmpduParams();
        out.wmm = _engine.wmm();
        _handoffTaken = true;
        return true;
    }
public:
    // The adapter owns the admitted RX snapshot for this transaction.
    bool copyAssociatedBss(const RtwRxScanResult24G720 &candidate,
                           void *output, size_t bytes) const {
        if (!output || bytes != sizeof(candidate) || !bssQueryActive() || !_aid) return false;

        const auto &metadata = candidate.metadata;
        if (metadata.channel != _plan.channel ||
            metadata.chan_sw_spec != ((metadata.channel > 13 ? 0xd000 : 0x1000) | metadata.channel) ||
            metadata.ssid_len != _plan.ssidLength ||
            memcmp(metadata.ssid, _plan.ssid, _plan.ssidLength) ||
            memcmp(metadata.bssid, _plan.bssid, sizeof(_plan.bssid)) ||
            (metadata.cap_info & 0x13) != (_plan.capabilities & 0x13) || !metadata.beacon_int ||
            !metadata.ie_len || metadata.ie_len > sizeof(candidate.ies)) return false;

        const size_t used = sizeof(metadata) + metadata.ie_len;
        memcpy(output, &candidate, used);
        memset(static_cast<uint8_t *>(output) + used, 0, bytes - used);
        return true;
    }

    // Exact 24H32 AppleBCMWLANCore::getWCL_EXTENDED_BSS_INFO layout (0x1e0 bytes):
    // rate set mapped identically to mapBcomRatesetToAppleRateset; MCS/VHT/HE/MLO zeroed.
    bool copyExtendedBssInfo(void *output, size_t bytes) const {
        if (!output || bytes != ExtendedBssBytes || !bssQueryActive() || !_aid ||
            !_plan.rateCount || _plan.rateCount > 12)
            return false;
        memset(output, 0, bytes);
        auto *p = static_cast<uint8_t *>(output);
        if (_plan.rsnLength > sizeof(_plan.rsn)) return false;
        memcpy(p + 0xdd, _plan.rsn, _plan.rsnLength);
        p[4] = _plan.rateCount;
        for (size_t i = 0; i < _plan.rateCount; ++i) {
            const uint32_t rateMbps = static_cast<uint32_t>((_plan.rates[i] >> 1) & 0x3f);
            const uint32_t flags = static_cast<uint32_t>((_plan.rates[i] >> 7) & 1);
            putU32(p + 0x0c + i * 12, rateMbps);
            putU32(p + 0x10 + i * 12, flags);
        }
        return true;
    }

    // Exact 24H32 AppleBCMWLANCore::getWCL_TRAFFIC_COUNTERS layout (0x38 bytes):
    // Infra VI+VO TX/RX, infra total TX/RX, realtime AWDL/NAN TX, timestamp.
    static bool fillTrafficCounters(uint64_t timestampNS, void *output, size_t bytes,
                                    uint64_t txRealtime, uint64_t rxRealtime, uint64_t tx, uint64_t rx) {
        if (!output || bytes != TrafficCountersBytes) return false;
        memset(output, 0, bytes);
        auto *wire = static_cast<uint8_t *>(output);
        putU64(wire, txRealtime);
        putU64(wire + 8, rxRealtime);
        putU64(wire + 16, tx);
        putU64(wire + 24, rx);
        putU64(wire + 0x30, timestampNS);
        return true;
    }

    // Commit only the generation for which both the peer and data port opened.
    bool finishHandoff(uint64_t generation, bool nativeReady, bool dataReady,
                      uint64_t now) {
        if (_stopped || _stage != Stage::NativeHandoff || !_handoffTaken ||
            generation != _generation) return false;
        // A protected plan can reach this stage only via finishSecurity.
        if (nativeReady && dataReady && _engine.authorize(_engine.generation(), now,
                nativeReady, dataReady, _keysInstalled, _keysInstalled, _keysInstalled)) {
            _wasConnected = true;
            _stage = Stage::Connected;
            _stageMS = now;
            _lastApActivityMS = now;
            return true;
        }
        rollback(Outcome::DataUnavailable, now);
        return true;
    }
    bool disconnect(uint64_t now) {
        if (_stopped || _stage != Stage::Connected) return false;
        _abort = true;
        rollback(Outcome::Cancelled, now);
        return true;
    }
    // A changed domain can prohibit even a departure frame. Use the normal
    // link-loss path, which drains DMA and submits no management traffic.
    void revokeChannel(uint64_t now) {
        if (!connected()) return;
        _linkLostReason = 1;
        _linkLostPending = true;
        _engine.cancel();
        _stage = Stage::LinkLost;
        _stageMS = now;
    }
    bool cancelDeparture() {
        if (_stopped || _radioFault ||
            (_stage != Stage::Rollback && _stage != Stage::Departure &&
             _stage != Stage::LinkLost && _stage != Stage::Connected)) {
            return false;
        }
        _engine.cancel();
        _linkLostPending = false;
        _wasConnected = false;
        _departureBytes = 0;
        _stage = Stage::Idle;
        _outcome = Outcome::Pending;
        return true;
    }
    bool takeLinkLost(uint8_t bssidOut[6], uint16_t &reasonOut) {
        if (_stopped || !_linkLostPending) return false;
        if (bssidOut) memcpy(bssidOut, _plan.bssid, 6);
        reasonOut = _linkLostReason;
        _linkLostPending = false;
        return true;
    }
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    const uint64_t *rxCounts() const { return _rxCounts; }
    const uint8_t *authRX() const { return _authRX; }
    const uint8_t *assocRX() const { return _assocRX; }
    const uint8_t *lastTX() const { return _lastTX; }
    uint16_t authRXBytes() const { return _authRXBytes; }
    uint16_t assocRXBytes() const { return _assocRXBytes; }
    uint16_t lastTXBytes() const { return _lastTXBytes; }
    const uint8_t *txFrame(size_t i) const { return _txFrames[i]; }
    uint16_t txFrameBytes(size_t i) const { return _txFrameBytes[i]; }
#endif
private:
    static void putU32(uint8_t *p, uint32_t v) {
        for (size_t i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (i * 8));
    }
    static void putU64(uint8_t *p, uint64_t v) {
        for (size_t i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (i * 8));
    }
    static uint64_t elapsed(uint64_t now, uint64_t since) { return now >= since ? now - since : UINT64_MAX; }
    void countRX(size_t index) {
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        ++_rxCounts[index];
#else
        (void)index;
#endif
    }
    void rollback(Outcome why, uint64_t now) {
        // Keep the original failure across departure TX, which can itself
        // time out after the AP has already removed the station.
        if (_stage == Stage::Securing && _awaitingProof &&
            (why == Outcome::Timeout || (why == Outcome::PeerLeft &&
             (_peerReason == 2 || _peerReason == 14 || _peerReason == 15))))
            _keyExchangeFailed = true;
        _outcome = why;
        if (_stage == Stage::Rollback || _stage == Stage::Departure) return;
        _departureBytes = static_cast<uint8_t>(_engine.departureFrame(_departure, sizeof(_departure)));
        _engine.cancel();
        _stage = Stage::Rollback;
        _stageMS = now;
    }
    void block(Outcome why) {
        _radioFault = true;
        _outcome = _abort ? Outcome::Cancelled : why;
        _engine.cancel();
        if (_stage == Stage::Connected) {
            _linkLostPending = true;
            _linkLostReason = 1; // Unspecified transport failure. No AP reason was received.
            _stage = Stage::Idle;
        } else {
            _stage = Stage::Ready;
        }
    }
    template <typename IO> bool send(IO &io, const uint8_t *f, size_t n, uint64_t now) {
        if (_txCount >= MaxSubmissions) return false;
        ++_txCount;
        _last = _reports.submit(io, _generation, f, n, _plan.channel > 13, _policy, now);
        if (_last == RtwMgmtTransaction::None) return false;
        const bool sent = _reports.record(_last).state == RtwMgmtTransaction::State::Waiting;
        _published |= sent;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
        _lastTXBytes = static_cast<uint16_t>(n < sizeof(_lastTX) ? n : sizeof(_lastTX));
        memcpy(_lastTX, f, _lastTXBytes);
        _txFrameBytes[_txCount - 1] = _lastTXBytes;
        memcpy(_txFrames[_txCount - 1], f, _lastTXBytes);
#endif
        return sent;
    }
    RtwJoin _engine;
    RtwMgmtTransaction _reports;
    RtwJoinPlan _plan;
    RtwMgmtTx::FramePolicy _policy;
    Stage _stage = Stage::Idle;
    Outcome _outcome = Outcome::Pending;
    uint64_t _generation = 0, _startedMS = 0, _stageMS = 0, _lastApActivityMS = 0;
    uint64_t _proofStartedMS = 0;
    size_t _last = RtwMgmtTransaction::None;
    size_t _first = 0;
    uint8_t _mac[6] = {}, _previousChannel = 0, _txCount = 0;
    uint8_t _departure[26] = {}, _departureBytes = 0;
    uint16_t _authStatus = 0, _assocStatus = 0, _aid = 0, _peerReason = 0, _linkLostReason = 0;
    bool _tuned = false, _published = false, _radioFault = false, _stopped = false;
    bool _abort = false, _authObserved = false, _assocObserved = false, _handoffTaken = false;
    bool _wasConnected = false, _linkLostPending = false, _keysInstalled = false;
    bool _awaitingProof = false, _keyExchangeFailed = false;
    bool _needsBeacon = false;
#if !defined(KERNEL) || RTW_SKYWALK_DEBUG
    uint64_t _rxCounts[6] = {};
    uint8_t _authRX[64] = {}, _assocRX[512] = {}, _lastTX[RtwJoin::FrameBytes] = {};
    uint16_t _authRXBytes = 0, _assocRXBytes = 0, _lastTXBytes = 0;
    uint8_t _txFrames[MaxSubmissions][RtwJoin::FrameBytes] = {};
    uint16_t _txFrameBytes[MaxSubmissions] = {};
#endif
};

// Heap-owned: never put the full BSS/report history on the kernel stack.
struct RtwJoinStorage {
    RtwJoinRequest request;
    RtwJoinRequest refreshRequest; // Owned metadata only. Native input expires after SET.
    RtwJoinPlan plan;
    RtwRxScanResult24G720 candidate = {};
    RtwRxScanResult24G720 pendingCandidate = {}; // Preserve the associated BSS across rejected requests.
    RtwOpenJoin transaction;
    bool stopped = false, deliveryFault = false;

    void stop() {
        stopped = true;
        transaction.stop();
    }

    // Only after successful firmware reload and ring reset. Use a constant
    // initial image so even a Debug build needs no large stack temporary.
    bool restartAfterFirmwareLoad() {
        if (!stopped || !transaction.stopped()) return false;
        const uint64_t generation = transaction.generation();
        static constexpr RtwJoinStorage initial{};
        *this = initial;
        transaction.startGenerationAfter(generation);
        return true;
    }
};

#endif
