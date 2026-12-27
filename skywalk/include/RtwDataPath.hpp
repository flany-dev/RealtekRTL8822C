#ifndef RTW_DATA_PATH_HPP
#define RTW_DATA_PATH_HPP

#include <stdint.h>
#include <stddef.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

// Project-owned RTL8822CE 802.11 <-> 802.3 Ethernet II framing helpers,
// PCI BEQ data TX ring state machine, and firmware H2C association payloads.
// Non-QoS EAPOL and legacy data share a sequence space. Once TID 0
// uses Block Ack, a group-key reply must not punch a hole in its window.
struct RtwDataSequence {
    uint16_t legacy = 0, tid0 = 0;
    uint16_t next(bool qos, unsigned staged = 0) const {
        return uint16_t(((qos ? tid0 : legacy) + staged) & 0xfffU);
    }
    void commit(bool qos, unsigned count) {
        (qos ? tid0 : legacy) = next(qos,count);
    }
};

class RtwDataFrame {
public:
    static constexpr size_t EthernetHeaderBytes = 14;
    static constexpr size_t WifiNonQosHeaderBytes = 24;
    static constexpr size_t WifiQosHeaderBytes = 26;
    static constexpr size_t LlcSnapBytes = 8;
    static constexpr size_t MaxEthernetBytes = 1518;
    static constexpr size_t MaxWifiBytes = WifiQosHeaderBytes + 8 + LlcSnapBytes + (MaxEthernetBytes - EthernetHeaderBytes);

    struct PacketNumber {
        uint64_t pn = 0;
        uint8_t tid = 0, key = 0;
        bool group = false;
    };
    // MAC inserts the CCMP MIC. Only the eight-byte ExtIV is part of the TX buffer.
    static bool protect(uint8_t *frame, size_t &length, size_t capacity, uint64_t &counter) {
        if (!frame || length < 24 || length > capacity || capacity - length < 8 ||
            (frame[0] != 8 && frame[0] != 0x88) || frame[1] != 1 || counter >= 0xffffffffffffULL)
            return false;
        const size_t hdr = frame[0] == 8 ? 24 : 26;
        if (length < hdr + LlcSnapBytes) return false;
        uint8_t *iv = frame + hdr;
        memmove(iv + 8, iv, length - hdr);
        const uint64_t pn = ++counter;
        iv[0] = uint8_t(pn); iv[1] = uint8_t(pn >> 8); iv[2] = 0; iv[3] = 0x20;
        for (unsigned i = 0; i < 4; ++i) iv[4+i] = uint8_t(pn >> (16 + 8*i));
        length += 8;
        frame[1] |= 0x40;
        return true;
    }

    enum class RxReject : uint8_t {
        Accepted = 0,
        TooShort,
        NotData,
        NullData,
        WrongDs,
        Protected,
        WrongBssid,
        WrongDest,
        OwnEcho,
        BadHeaderLen,
        NotSnap,
        OutputTooSmall,
    };

    /**
     * Encapsulate an 802.3 Ethernet II frame into an Open non-QoS 802.11
     * ToDS=1 Data frame with RFC 1042 LLC/SNAP header (no FCS appended).
     */
    static bool encapsulate8023ToOpen80211(const uint8_t *eth, size_t ethLen,
                                           const uint8_t bssid[6], const uint8_t stationMac[6],
                                           uint16_t seqNum,
                                           uint8_t *wifiOut, size_t wifiCap, size_t &wifiLenOut,
                                           bool qos = false) {
        wifiLenOut = 0;
        if (!eth || !bssid || !stationMac || !wifiOut) return false;
        if (ethLen < EthernetHeaderBytes || ethLen > MaxEthernetBytes) return false;

        const size_t hdrLen = qos ? WifiQosHeaderBytes : WifiNonQosHeaderBytes;
        const size_t payloadLen = ethLen - EthernetHeaderBytes;
        const size_t totalLen = hdrLen + LlcSnapBytes + payloadLen;
        if (wifiCap < totalLen) return false;

        // Frame Control: Type=2 (Data), Subtype=8 (QoS) or 0 (Data), ToDS=1, FromDS=0, Protected=0.
        wifiOut[0] = qos ? 0x88U : 0x08U;
        wifiOut[1] = 0x01;
        wifiOut[2] = 0x00;
        wifiOut[3] = 0x00;
        memcpy(wifiOut + 4, bssid, 6);       // Addr1: BSSID (RA)
        memcpy(wifiOut + 10, stationMac, 6); // Addr2: SA (TA)
        memcpy(wifiOut + 16, eth, 6);        // Addr3: Ethernet DA
        const uint16_t seqField = static_cast<uint16_t>((seqNum & 0x0FFFU) << 4);
        wifiOut[22] = static_cast<uint8_t>(seqField & 0xFFU);
        wifiOut[23] = static_cast<uint8_t>((seqField >> 8) & 0xFFU);
        if (qos) {
            wifiOut[24] = 0x00; // TID 0, normal ACK policy
            wifiOut[25] = 0x00;
        }

        // RFC 1042 LLC/SNAP + original EtherType.
        wifiOut[hdrLen + 0] = 0xAA;
        wifiOut[hdrLen + 1] = 0xAA;
        wifiOut[hdrLen + 2] = 0x03;
        wifiOut[hdrLen + 3] = 0x00;
        wifiOut[hdrLen + 4] = 0x00;
        wifiOut[hdrLen + 5] = 0x00;
        wifiOut[hdrLen + 6] = eth[12];
        wifiOut[hdrLen + 7] = eth[13];

        if (payloadLen > 0) {
            memcpy(wifiOut + hdrLen + LlcSnapBytes,
                   eth + EthernetHeaderBytes, payloadLen);
        }
        wifiLenOut = totalLen;
        return true;
    }

    /**
     * Decapsulate an infrastructure MPDU with FCS already removed. A caller
     * accepting CCMP must check the returned PN in delivery order.
     */
    static RxReject decapsulate80211To8023(const uint8_t *wifi, size_t wifiLen,
                                               const uint8_t bssid[6], const uint8_t stationMac[6],
                                               uint8_t *ethOut, size_t ethCap, size_t &ethLenOut,
                                               PacketNumber *ccmp = nullptr, uint32_t descriptor = 0) {
        ethLenOut = 0;
        if (ccmp) *ccmp = {};
        if (!wifi || !bssid || !stationMac || !ethOut) return RxReject::TooShort;
        if (wifiLen < WifiNonQosHeaderBytes + LlcSnapBytes) return RxReject::TooShort;

        const uint8_t fc0 = wifi[0];
        const uint8_t fc1 = wifi[1];
        if ((fc0 & 0x0CU) != 0x08U) return RxReject::NotData;
        if (fc0 & 0x40U) return RxReject::NullData;          // Null / CF-Null subtypes
        if ((fc1 & 0x03U) != 0x02U) return RxReject::WrongDs;  // Require FromDS=1, ToDS=0
        const bool encrypted = (fc1 & 0x40U) != 0;
        if (encrypted && (!ccmp || (descriptor & 0xc000U) || (descriptor & (1U << 27)) ||
                          ((descriptor >> 20) & 7U) != 4)) return RxReject::Protected;

        if (memcmp(wifi + 10, bssid, 6) != 0) return RxReject::WrongBssid; // Addr2 = BSSID

        const bool toSelf = (memcmp(wifi + 4, stationMac, 6) == 0);
        const bool isMulticast = (wifi[4] & 0x01U) != 0;
        if (!toSelf && !isMulticast) return RxReject::WrongDest;          // Addr1 = DA

        if (memcmp(wifi + 16, stationMac, 6) == 0) return RxReject::OwnEcho; // Drop AP-echoed SA

        const size_t hdrLen = WifiNonQosHeaderBytes +
                              ((fc0 & 0x80U) ? 2U : 0U) + // QoS Control
                              ((fc1 & 0x80U) ? 4U : 0U);  // HT Control (+HTC)
        if (wifiLen < hdrLen + LlcSnapBytes) return RxReject::BadHeaderLen;

        // This station does not provision fragmentation or A-MSDU delivery.
        if ((fc1 & 0x04U) || (wifi[22] & 0x0fU) || ((fc0 & 0x80U) && (wifi[24] & 0x80U)))
            return RxReject::NotSnap;

        const uint8_t *llc = wifi + hdrLen;
        if (encrypted) {
            if (wifiLen < hdrLen + 16 + LlcSnapBytes || llc[2] || (llc[3] & 0x3f) != 0x20)
                return RxReject::Protected;
            ccmp->key = llc[3] >> 6;
            ccmp->group = isMulticast;
            ccmp->tid = (fc0 & 0x80) ? wifi[24] & 15U : 0;
            ccmp->pn = llc[0] | (uint64_t(llc[1]) << 8);
            for (unsigned i = 0; i < 4; ++i) ccmp->pn |= uint64_t(llc[i+4]) << (16 + i*8);
            if (!ccmp->pn || (!isMulticast && ccmp->key)) return RxReject::Protected;
            llc += 8;
            wifiLen -= 16; // Exclude both ExtIV and MIC from payload length.
        }
        const bool rfc1042 = (llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03 &&
                              llc[3] == 0x00 && llc[4] == 0x00 && llc[5] == 0x00);
        const bool bridge8021h = (llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03 &&
                                  llc[3] == 0x00 && llc[4] == 0x00 && llc[5] == 0xF8);
        if (!rfc1042 && !bridge8021h) return RxReject::NotSnap;

        const size_t payloadLen = wifiLen - (hdrLen + LlcSnapBytes);
        const size_t ethLen = EthernetHeaderBytes + payloadLen;
        if (ethLen > MaxEthernetBytes || ethLen > ethCap) return RxReject::OutputTooSmall;

        memcpy(ethOut, wifi + 4, 6);        // Ethernet DA = Addr1
        memcpy(ethOut + 6, wifi + 16, 6);   // Ethernet SA = Addr3
        ethOut[12] = llc[6];                // EtherType high
        ethOut[13] = llc[7];                // EtherType low
        if (payloadLen > 0) {
            memcpy(ethOut + EthernetHeaderBytes, llc + LlcSnapBytes, payloadLen);
        }
        ethLenOut = ethLen;
        return RxReject::Accepted;
    }
};

// Immediate Block Ack for the single on-air QoS TID used by this station.
class RtwBlockAck {
public:
    static constexpr size_t ActionBytes = 33;
    static constexpr uint16_t TxWindow = 64;
    static constexpr uint16_t Immediate = 1U << 1;
    static constexpr uint8_t MaxAttempts = 3;
    static constexpr uint64_t RetryMS = 1000;

    struct Action {
        enum Kind { Request, Response, Delete } kind;
        uint8_t token = 0, tid = 0;
        uint16_t window = 0, timeout = 0, start = 0, status = 0;
        bool immediate = false, originator = false;
    };

    static uint16_t read16(const uint8_t *p) {
        return static_cast<uint16_t>(p[0] | (p[1] << 8));
    }
    static void write16(uint8_t *p, uint16_t v) {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
    }
    static uint64_t timeoutMS(uint16_t tu) {
        return static_cast<uint64_t>(tu) * 1024U / 1000U;
    }

    static bool decode(const uint8_t *frame, size_t length, const uint8_t *ap,
                       const uint8_t *sta, Action &out) {
        if (length < 30 || frame[0] != 0xd0 || (frame[1] & 0xc7U) ||
            (frame[22] & 0x0fU) || frame[24] != 3 ||
            memcmp(frame + 4, sta, 6) || memcmp(frame + 10, ap, 6) ||
            memcmp(frame + 16, ap, 6)) return false;
        out = {};
        if (frame[25] == 2) {
            const uint16_t parameter = read16(frame + 26);
            out.kind = Action::Delete;
            out.tid = static_cast<uint8_t>(parameter >> 12);
            out.originator = (parameter & (1U << 11)) != 0;
            return true;
        }
        if (length < ActionBytes || frame[25] > 1) return false;
        const bool request = frame[25] == 0;
        const uint16_t parameter = read16(frame + (request ? 27 : 29));
        out.kind = request ? Action::Request : Action::Response;
        out.token = frame[26];
        out.tid = static_cast<uint8_t>((parameter >> 2) & 0x0fU);
        out.window = parameter >> 6;
        out.immediate = (parameter & Immediate) != 0;
        out.timeout = read16(frame + (request ? 29 : 31));
        if (request) {
            const uint16_t sequence = read16(frame + 31);
            if (sequence & 0x0fU) return false;
            out.start = sequence >> 4;
        } else {
            out.status = read16(frame + 27);
        }
        return true;
    }

    static bool decodeBar(const uint8_t *frame, size_t length, const uint8_t *ap,
                          const uint8_t *sta, uint16_t &sequence) {
        if (length != 20 || frame[0] != 0x84 || (frame[1] & 0x43U) ||
            memcmp(frame + 4, sta, 6) || memcmp(frame + 10, ap, 6)) return false;
        const uint16_t control = read16(frame + 16), start = read16(frame + 18);
        if ((control & ~0x0005U) || (start & 0x0fU)) return false;
        sequence = start >> 4;
        return true;
    }

    static void buildRequest(uint8_t (&frame)[ActionBytes], const uint8_t *ap, const uint8_t *sta,
                             uint8_t token, uint16_t nextSequence) {
        buildHeader(frame, ap, sta, 0, token);
        write16(frame + 27, Immediate | (TxWindow << 6));
        write16(frame + 31, static_cast<uint16_t>((nextSequence & 0x0fffU) << 4));
    }

    static void buildResponse(uint8_t (&frame)[ActionBytes], const uint8_t *ap, const uint8_t *sta,
                              const Action &request, bool accept, uint16_t window) {
        buildHeader(frame, ap, sta, 1, request.token);
        write16(frame + 27, accept ? 0 : 37);
        // Leave the A-MSDU permission bit clear.
        write16(frame + 29, static_cast<uint16_t>(Immediate | (request.tid << 2) | (window << 6)));
        write16(frame + 31, accept ? request.timeout : 0);
    }

    struct Transmit {
        uint8_t token = 0, attempts = 0, maximum = 0, density = 0;
        uint16_t window = 0, timeout = 0;
        uint64_t retryAt = 0, expiresAt = 0;
        bool pending = false, finished = false;

        void reset(uint8_t peerAmpdu = 0) {
            const auto previousToken = token;
            *this = {};
            token = previousToken;
            density = (peerAmpdu >> 2) & 7U;
            const unsigned limit = (4U << (peerAmpdu & 3U)) - 1U;
            maximum = static_cast<uint8_t>(limit < 31U ? limit : 31U);
        }

        bool due(uint64_t now) const { return !finished && attempts < MaxAttempts && now >= retryAt; }
        void beginAttempt(uint64_t now) {
            ++attempts;
            if (++token == 0) ++token;
            pending = false;
            retryAt = now + RetryMS;
        }

        bool response(const Action &action, uint64_t now) {
            if (!pending || now >= retryAt || action.kind != Action::Response ||
                action.tid != 0 || action.token != token) return false;
            pending = false;
            finished = true;
            if (!action.status && action.immediate && action.window && action.window <= TxWindow) {
                window = action.window;
                timeout = action.timeout;
                expiresAt = action.timeout ? now + timeoutMS(action.timeout) : 0;
            }
            return true;
        }

        void close() { pending = false; finished = true; window = 0; }
        uint8_t subframes(uint64_t now) const {
            return window > 1 && (!expiresAt || now < expiresAt)
                ? static_cast<uint8_t>(window < maximum ? window : maximum) : 0;
        }
    };

private:
    static void buildHeader(uint8_t (&frame)[ActionBytes], const uint8_t *ap, const uint8_t *sta,
                            uint8_t action, uint8_t token) {
        memset(frame, 0, sizeof(frame));
        frame[0] = 0xd0;
        memcpy(frame + 4, ap, 6);
        memcpy(frame + 10, sta, 6);
        memcpy(frame + 16, ap, 6);
        frame[24] = 3;
        frame[25] = action;
        frame[26] = token;
    }
};

class RtwRxBlockAck {
public:
    static constexpr uint16_t MaxWindow = 32;
    static constexpr uint64_t GapMS = 100;
    struct Frame {
        uint16_t length;
        uint8_t bytes[RtwDataFrame::MaxEthernetBytes];
        RtwDataFrame::PacketNumber security;
    };

    bool active() const { return _window != 0; }
    uint16_t buffered() const { return _buffered; }
    void close() {
        _window = _buffered = 0;
        for (auto &slot : _slots) slot.used = false;
    }

    void start(const RtwBlockAck::Action &request, uint16_t window, uint64_t now) {
        if (!window || window > MaxWindow) return;
        if (active() && request.token == _token && request.start == _start &&
            window == _window && request.timeout == _timeout) {
            _lastActivity = now;
            return;
        }
        close();
        _window = window;
        _token = request.token;
        _start = _head = request.start;
        _timeout = request.timeout;
        _lastActivity = now;
    }

    template<class Deliver>
    void flush(Deliver &deliver) {
        if (active()) advance(static_cast<uint16_t>((_head + _window) & 0x0fffU), deliver);
        close();
    }

    template<class Deliver>
    void advance(uint16_t sequence, Deliver &deliver) {
        const uint16_t steps = distance(_head, sequence);
        if (!active() || steps >= 2048) return;
        // Only the active window can contain buffered frames.
        for (uint16_t i = 0; i < steps && i < _window; ++i) pop(deliver);
        _head = sequence;
        drain(deliver);
    }

    template<class Deliver>
    void tick(uint64_t now, Deliver &deliver) {
        if (!active()) return;
        if (_timeout && now - _lastActivity >= RtwBlockAck::timeoutMS(_timeout)) {
            flush(deliver);
            return;
        }
        if (!_buffered) return;
        uint16_t first = _window;
        uint64_t oldest = now;
        for (uint16_t i = 1; i < _window; ++i) {
            const auto &slot = _slots[(_head + i) % MaxWindow];
            if (!slot.used) continue;
            if (first == _window) first = i;
            if (slot.arrived < oldest) oldest = slot.arrived;
        }
        if (first < _window && now - oldest >= GapMS)
            advance(static_cast<uint16_t>((_head + first) & 0x0fffU), deliver);
    }

    template<class Deliver>
    void receive(uint16_t sequence, const Frame &frame, uint64_t now, Deliver &deliver) {
        uint16_t offset = distance(_head, sequence);
        if (!active() || offset >= 2048 || frame.length > sizeof(frame.bytes)) return;
        _lastActivity = now;
        if (offset >= _window) {
            advance(static_cast<uint16_t>((sequence + 4097U - _window) & 0x0fffU), deliver);
            offset = distance(_head, sequence);
        }
        if (!offset) {
            deliver(frame);
            _head = static_cast<uint16_t>((_head + 1) & 0x0fffU);
            drain(deliver);
            return;
        }
        auto &slot = _slots[sequence % MaxWindow];
        if (slot.used) return;
        slot.used = true;
        slot.arrived = now;
        slot.frame.length = frame.length;
        slot.frame.security = frame.security;
        memcpy(slot.frame.bytes, frame.bytes, frame.length);
        ++_buffered;
    }

private:
    struct Slot { bool used = false; uint64_t arrived; Frame frame; };
    Slot _slots[MaxWindow];
    uint16_t _start = 0, _head = 0, _window = 0, _buffered = 0, _timeout = 0;
    uint8_t _token = 0;
    uint64_t _lastActivity = 0;

    static uint16_t distance(uint16_t from, uint16_t to) {
        return static_cast<uint16_t>((to - from) & 0x0fffU);
    }
    template<class Deliver>
    void pop(Deliver &deliver) {
        auto &slot = _slots[_head % MaxWindow];
        if (slot.used) {
            deliver(slot.frame);
            slot.used = false;
            --_buffered;
        }
        _head = static_cast<uint16_t>((_head + 1) & 0x0fffU);
    }
    template<class Deliver>
    void drain(Deliver &deliver) {
        while (_buffered && _slots[_head % MaxWindow].used) pop(deliver);
    }
};

// Project-owned RTL8822CE PCI BEQ TX ring state machine (256 slots, QSEL 0).
class RtwDataTxRing {
public:
    static constexpr uint16_t Count = 256;
    static constexpr size_t DescriptorBytes = 16;
    static constexpr size_t TxBytes = 48;
    static constexpr size_t SlotBytes = 2048;
    static constexpr size_t MaxFrameBytes = SlotBytes - TxBytes;

    enum class Result : uint32_t {
        Submitted = 0,
        InvalidBuffer,
        InvalidIndex,
        Full,
        PayloadSyncFailure,
        RingSyncFailure,
    };

    struct Buffers {
        uint8_t *descriptors;
        size_t descriptorBytes;
        uint8_t *payload;
        size_t payloadBytes;
        uint64_t payloadDMA;
    };

    uint16_t writeIndex() const { return _write; }
    uint16_t readIndex() const { return _read; }
    uint16_t pending() const { return distance(_read, _write); }
    static constexpr uint8_t AccessCategories = 4;
    static constexpr uint16_t BatchLimit = 32;
    static constexpr uint8_t sourceAC(uint32_t index) {
        // Skywalk registers BK, BE, VI, VO. WME uses BE, BK, VI, VO.
        return index >= AccessCategories ? AccessCategories : static_cast<uint8_t>(index < 2 ? 1 - index : index);
    }
    uint16_t staged() const { return _staged; }
    uint16_t batchSpace() const { return available() < BatchLimit ? available() : BatchLimit; }
    uint16_t pending(uint8_t ac) const { return ac < AccessCategories ? _pendingByAC[ac] : 0; }
    uint64_t issued(uint8_t ac) const { return ac < AccessCategories ? _issuedByAC[ac] : 0; }
    uint64_t reclaimed(uint8_t ac) const { return ac < AccessCategories ? _reclaimedByAC[ac] : 0; }
    uint16_t available() const {
        return _faulted ? 0 : static_cast<uint16_t>((Count - 1U) - pending() - _staged);
    }
    bool faulted() const { return _faulted; }
    uint64_t issuedCount() const { return _issued; }
    uint64_t reclaimedCount() const { return _reclaimed; }

    // A live RX stream can mask a stopped BEQ consumer. Count only time with
    // outstanding device-owned descriptors and no progress across observations.
    static constexpr uint64_t StallMS = 6000;
    bool checkProgress(uint64_t nowMS) {
        if (_faulted) return false;
        if (!pending() || !_watching || _lastReclaimed != _reclaimed || nowMS < _sinceMS) {
            _watching = pending() != 0;
            _lastReclaimed = _reclaimed;
            _sinceMS = nowMS;
        } else if (nowMS - _sinceMS >= StallMS) {
            _faulted = true;
        }
        return !_faulted;
    }

    bool observe(uint32_t indices) {
        const uint32_t host = indices & 0xFFFU;
        const uint32_t device = (indices >> 16) & 0xFFFU;
        if (_faulted || indices == UINT32_MAX || host >= Count || device >= Count ||
            host != _write || distance(_read, static_cast<uint16_t>(device)) > pending()) {
            _faulted = true;
            return false;
        }
        _reclaimed += distance(_read, static_cast<uint16_t>(device));
        while (_read != device) {
            const uint8_t ac = _owner[_read];
            --_pendingByAC[ac];
            ++_reclaimedByAC[ac];
            _read = static_cast<uint16_t>((_read + 1U) % Count);
        }
        return true;
    }

    template <typename IO>
    Result submit(const Buffers &b, const uint8_t *wifi, size_t wifiLen,
                  bool band5, uint16_t dataSn, IO &io,
                  uint8_t rateIdOverride = 0xFF, uint8_t initialRate = 0x04, uint8_t ac = 0) {
        if (_staged) return Result::InvalidBuffer;
        if (!observe(io.readIndices())) return Result::InvalidIndex;
        if (!available()) return Result::Full;
        const Result result = stage(b, wifi, wifiLen, band5, dataSn, rateIdOverride, initialRate, ac);
        return result == Result::Submitted ? publish(io) : result;
    }

    // The caller holds the TX lock for a complete batch. Staged descriptors
    // remain invisible to the device until both mappings synchronize.
    Result stage(const Buffers &b, const uint8_t *wifi, size_t wifiLen, bool band5,
                 uint16_t dataSn, uint8_t rateIdOverride, uint8_t initialRate, uint8_t ac,
                 uint8_t aggregateSubframes = 0, uint8_t ampduDensity = 0, uint8_t bw = 0) {
        if (bw > 2 || (bw == 2 && !band5)) return Result::InvalidBuffer;
        if (ac >= AccessCategories || !b.descriptors || !b.payload || !wifi ||
            wifiLen < 24 || wifiLen > MaxFrameBytes ||
            b.descriptorBytes < Count * DescriptorBytes ||
            b.payloadBytes < Count * SlotBytes || !b.payloadDMA ||
            b.payloadDMA > UINT32_MAX - (Count * SlotBytes - 1)) {
            return Result::InvalidBuffer;
        }
        if (_faulted) return Result::InvalidIndex;
        if (!available()) return Result::Full;

        const uint16_t slot = static_cast<uint16_t>((_write + _staged) % Count);
        const size_t offset = static_cast<size_t>(slot) * SlotBytes;
        const uint32_t dma = static_cast<uint32_t>(b.payloadDMA + offset);
        uint8_t *payload = b.payload + offset;

        memset(payload, 0, TxBytes);
        // W0: tx_pkt_size, offset=48, ls=1, optional BMC when Addr1 is multicast.
        put32(payload + 0, static_cast<uint32_t>(wifiLen & 0xFFFFU) |
                               (static_cast<uint32_t>(TxBytes) << 16) |
                               (1U << 26) |
                               ((wifi[4] & 1U) ? (1U << 24) : 0U));
        // W1: QSEL=0 (BEQ), MACID=0, negotiated RA rate_id.
        const uint8_t rateId = (rateIdOverride != 0xFFU) ? rateIdOverride : (band5 ? 7U : 6U);
        // rtw88 tx.c, RTW_TX_DESC_W1_SEC_TYPE = 3 for CAM AES.
        put32(payload + 4, (static_cast<uint32_t>(rateId & 0x1FU) << 16) |
                           ((wifi[1] & 0x40U) ? 3U << 22 : 0U));
        // W4 seeds rate adaptation. W5 selects the negotiated data width.
        put32(payload + 20, uint32_t(bw) << 5);
        put32(payload + 16, static_cast<uint32_t>(initialRate & 0x7FU));
        if (aggregateSubframes > 1 && aggregateSubframes <= 31 && wifiLen >= 26 &&
            wifi[0] == 0x88 && !(wifi[24] & 0x0fU)) {
            put32(payload + 8, (1U << 12) | (static_cast<uint32_t>(ampduDensity & 7U) << 20));
            put32(payload + 12, static_cast<uint32_t>(aggregateSubframes) << 17);
        }
        // W9: software sequence number for BEQ.
        put32(payload + 36, static_cast<uint32_t>(dataSn & 0x0FFFU) << 12);

        // W7[15:0]: XOR checksum across the first 24 halfwords.
        uint16_t checksum = 0;
        for (size_t i = 0; i < TxBytes; i += 2) {
            checksum ^= static_cast<uint16_t>(payload[i]) |
                        (static_cast<uint16_t>(payload[i + 1]) << 8);
        }
        payload[28] = static_cast<uint8_t>(checksum & 0xFFU);
        payload[29] = static_cast<uint8_t>(checksum >> 8);

        memcpy(payload + TxBytes, wifi, wifiLen);

        const uint32_t psbLen = static_cast<uint32_t>((wifiLen + TxBytes + 127U) / 128U);
        uint8_t *bd = b.descriptors + static_cast<size_t>(slot) * DescriptorBytes;
        put32(bd + 0, static_cast<uint32_t>(TxBytes) | (psbLen << 16));
        put32(bd + 4, dma);
        put32(bd + 8, static_cast<uint32_t>(wifiLen));
        put32(bd + 12, dma + static_cast<uint32_t>(TxBytes));

        _owner[slot] = ac;
        ++_staged;
        return Result::Submitted;
    }

    template <typename IO> Result publish(IO &io) {
        // Consume this reservation once even if a sync fails. A later batch
        // overwrites the unpublished prefix before ringing the doorbell.
        const uint16_t count = _staged;
        _staged = 0;
        if (_faulted) return Result::InvalidIndex;
        if (!count) return Result::InvalidBuffer;
        if (!io.syncPayload()) return Result::PayloadSyncFailure;
        if (!io.syncRing()) return Result::RingSyncFailure;

        for (uint16_t i = 0; i < count; ++i) {
            const uint8_t ac = _owner[(_write + i) % Count];
            ++_pendingByAC[ac];
            ++_issuedByAC[ac];
        }
        _write = static_cast<uint16_t>((_write + count) % Count);
        _issued += count;
        io.publishWrite(_write);
        return Result::Submitted;
    }

private:
    static uint16_t distance(uint16_t from, uint16_t to) {
        return static_cast<uint16_t>((to + Count - from) % Count);
    }
    static void put32(uint8_t *p, uint32_t v) {
        for (size_t i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (i * 8U));
    }

    uint16_t _write = 0, _staged = 0;
    uint16_t _read = 0;
    bool _faulted = false, _watching = false;
    uint64_t _sinceMS = 0, _lastReclaimed = 0;
    uint64_t _issued = 0;
    uint64_t _reclaimed = 0;
    uint8_t _owner[Count] = {};
    uint16_t _pendingByAC[AccessCategories] = {};
    uint64_t _issuedByAC[AccessCategories] = {}, _reclaimedByAC[AccessCategories] = {};
};

// rtw88 fw.c rtw_fw_ra_report_iter. Only MACID 0 is the infrastructure peer.
struct RtwTxRate {
    uint32_t mbps = 0, streams = 0, mcs = 0, mhz = 0, gi = 0;
    bool vht = false;
    static uint32_t report(const uint8_t *p, size_t n, uint8_t maxBw) {
        if (!p || n < 9 || p[0] != 0x0c || p[3] || p[8] > maxBw || p[8] > 2) return 0;
        unsigned r = p[2] & 127;
        if ((r >= 28 && r < 44) || r > 63 || (r >= 12 && r < 28 && p[8] == 2) ||
            (r >= 44 && !p[8] && (r-44)%10 == 9)) return 0;
        return 0x10000U | (uint32_t(p[8])<<8) | p[2];
    }
    bool decode(uint32_t word) {
        if (!(word & 0x10000U)) return false;
        const unsigned r = word & 127, bw = (word>>8)&3;
        if (bw > 2 || (r >= 28 && r < 44) || r > 63 || (r >= 12 && r < 28 && bw == 2)) return false;
        *this = {};
        if (r < 12) {
            const uint8_t legacy[] = {1,2,5,11,6,9,12,18,24,36,48,54};
            mbps = legacy[r];
            return true;
        }
        vht = r >= 44;
        streams = vht ? 1+(r-44)/10 : 1+(r-12)/8;
        mcs = vht ? (r-44)%10 : r-12;
        gi = word & 0x80 ? 400 : 800;
        mhz = 20U << bw;
        // Coded bits per symbol. One symbol takes 3200 ns plus GI.
        const uint16_t bits[][10] = {{26,52,78,104,156,208,234,260,312,0},
            {54,108,162,216,324,432,486,540,648,720},
            {117,234,351,468,702,936,1053,1170,1404,1560}};
        mbps = bits[bw][vht ? mcs : mcs%8]*streams*1000U/(3200+gi);
        return mbps != 0;
    }
};

// Pure builders for RTL8822CE H2C firmware association mailbox commands.
struct RtwH2CMailboxPayloads {
    static uint8_t initialDataRate(bool ht, uint8_t mcs0, uint8_t mcs1) {
        if (ht && mcs0) {
            const uint16_t mask = static_cast<uint16_t>((uint16_t(mcs1) << 8) | mcs0);
            for (int mcs = 15; mcs >= 0; --mcs)
                if (mask & (1U << mcs)) return static_cast<uint8_t>(0x0c + mcs);
        }
        return 0x04; // Legacy OFDM 6 Mb/s.
    }

    static void buildRaInfo(uint8_t macId, bool band5, uint32_t &w0Out, uint32_t &w1Out) {
        uint8_t rateId = 0;
        buildRaInfo(macId, band5, false, 0, 0, false, w0Out, w1Out, rateId);
    }

    static void buildRaInfo(uint8_t macId, bool band5, bool ht, uint8_t mcs0, uint8_t mcs1,
                            bool shortGI, uint32_t &w0Out, uint32_t &w1Out, uint8_t &rateIdOut) {
        if (ht && mcs0 != 0) {
            rateIdOut = (mcs1 != 0) ? (band5 ? 4U : 2U) : (band5 ? 5U : 3U);
            w1Out = (band5 ? 0x00000030U : 0x00000015U) |
                    (static_cast<uint32_t>(mcs0) << 12) |
                    (static_cast<uint32_t>(mcs1) << 20);
            w0Out = 0x40U |
                    (static_cast<uint32_t>(macId) << 8) |
                    ((static_cast<uint32_t>(rateIdOut) & 0x1FU) << 16) |
                    (1U << 21) | // init_ra_lvl = 1
                    (shortGI ? (1U << 23) : 0U) |
                    (1U << 30);  // dis_pt = 1
            return;
        }
        rateIdOut = band5 ? 7U : 6U;
        w0Out = 0x40U |
                (static_cast<uint32_t>(macId) << 8) |
                ((static_cast<uint32_t>(rateIdOut) & 0x1FU) << 16) |
                (1U << 21) | // init_ra_lvl = 1
                (1U << 30);  // dis_pt = 1
        w1Out = band5 ? 0x00000FF0U : 0x00000FFFU;
    }

    static uint8_t operationalRate(bool band5, bool ht, uint8_t mcs0, uint8_t mcs1, bool sgi,
                                   uint32_t vht, uint8_t bw, uint32_t &w0, uint32_t &w1, uint8_t &id) {
        buildRaInfo(0,band5,ht,mcs0,mcs1,sgi,w0,w1,id);
        if (!ht || !mcs0) return initialDataRate(false,0,0);
        w0 |= uint32_t(bw) << 24;
        if (!band5 || !(vht & 0x003ff000U)) return initialDataRate(true,mcs0,mcs1);
        id = (vht & 0xffc00000U) ? 9 : 10;
        w0 = (w0 & ~(31U<<16)) | (uint32_t(id)<<16) | (1U<<28);
        w1 = vht | 0x10U;
        for (int i=19; i>=0; --i) if (vht & (1U << (i+12))) return uint8_t(44+i);
        return 4;
    }

    static void buildMediaStatus(uint8_t macId, bool connect, uint32_t &w0Out, uint32_t &w1Out) {
        w0Out = 0x01U |
                (connect ? (1U << 8) : 0U) |
                (static_cast<uint32_t>(macId) << 16);
        w1Out = 0U;
    }
};

#endif
