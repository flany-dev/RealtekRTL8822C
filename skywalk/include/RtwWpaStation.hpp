// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "RtwJoin.hpp"
#include "RtwDataPath.hpp"
#include "RtwWpaCrypto.hpp"

// One WCL association generation. Only the WLAN queue reads key material.
// The independent TX producer sees just the protected flag and its own PN.
class RtwWpaStation {
public:
    static constexpr size_t MaxData = 256, Header = 99;
    // IEEE 802.11 EAPOL-Key Information, descriptor version 2. Exact
    // combinations exclude request, error, SMK and unsupported key types.
    enum KeyInfo : uint16_t {
        PairM1 = 0x008a, PairM2 = 0x010a, PairM3 = 0x13ca, PairM4 = 0x030a,
        GroupM1 = 0x1382, GroupM2 = 0x0302
    };
    enum class State : uint8_t { Off, WaitM1, WaitM3, Authorized, Failed };
    State state() const { return phase; }
    bool active() const { return phase != State::Off; }
    bool authorized() const { return phase == State::Authorized; }
    uint64_t generation() const { return epoch; }
    uint32_t micFailures = 0, replays = 0, groupUpdates = 0, m2Sent = 0;
    bool waitingForKeyProof() const {
        return phase == State::WaitM3 && currentM2 && !verifiedM3;
    }
    void clear() { RtwWpaCrypto::secureZero(this, sizeof(*this)); }
    bool begin(const void *wire, size_t bytes, const RtwJoinPlan &plan,
               const RtwRxScanResult24G720 &bss, uint64_t generation) {
        clear();
        const auto *p = static_cast<const uint8_t *>(wire);
        if (!p || bytes != RtwJoinRequest::WireBytes || plan.security != RtwJoinPlan::Security::WPA2PSK ||
            RtwJoinRequest::u32(p + 0x44) != 32 || RtwJoinRequest::u32(p + 0x48) != 6 ||
            !RtwJoinPolicy::rsnCCMPPSK(plan.rsn, plan.rsnLength, true) ||
            bss.metadata.ie_len > sizeof(bss.ies) || size_t(plan.apRsnOffset) + plan.apRsnLength > bss.metadata.ie_len ||
            !RtwJoinPolicy::rsnCCMPPSK(bss.ies + plan.apRsnOffset, plan.apRsnLength, false)) return false;
        memcpy(pmk, p + 0x50, sizeof(pmk));
        memcpy(apRsn, bss.ies + plan.apRsnOffset, plan.apRsnLength);
        apLength = plan.apRsnLength;
        epoch = generation;
        phase = State::WaitM1;
        return true;
    }

    // The association response and first EAPOL can occupy adjacent RX slots.
    // Keep only a bounded M1 until the MGMT report settles and RA is ready.
    void rememberM1(const uint8_t *p, size_t n) {
        if (phase != State::WaitM1 || !valid(p,n) || be16(p+5) != PairM1) return;
        earlyBytes = Header + be16(p+97);
        memcpy(early, p, earlyBytes);
    }
    template<class IO> void start(IO &io, const RtwJoinPlan &plan, const uint8_t *mac) {
        if (earlyBytes) receive(io, plan, mac, early, earlyBytes, false);
        RtwWpaCrypto::secureZero(early, sizeof(early));
        earlyBytes = 0;
    }
    bool accept(const RtwDataFrame::PacketNumber &s) {
        if (!authorized() || s.tid >= 16 || !s.pn || (s.group ? s.key != gtkId : s.key != 0)) return false;
        auto &last = rxPn[s.group ? 1 : 0][s.tid];
        if (s.pn <= last) { ++replays; return false; }
        last = s.pn;
        return true;
    }
    template<class IO> bool receive(IO &io, const RtwJoinPlan &plan, const uint8_t *mac,
                                    const uint8_t *p, size_t n, bool protectedFrame) {
        if (!active() || phase == State::Failed || !valid(p,n)) return false;
        const uint16_t flags = be16(p+5);
        const uint16_t size = be16(p+97);
        uint64_t replay = 0;
        for (unsigned i = 0; i < 8; ++i) replay = (replay << 8) | p[9+i];
        if (flags == PairM1 && !protectedFrame && !authorized()) {
            if (be16(p+7) != 16 || !RtwJoinRequest::nonzero(p+17,32)) return false;
            if (phase == State::WaitM3 && (replay < lastReplay ||
                (replay == lastReplay && memcmp(anonce,p+17,32)))) { ++replays; return false; }
            if (phase == State::WaitM1 || memcmp(anonce,p+17,32)) {
                if (!io.nonce(snonce)) return fail();
                memcpy(anonce,p+17,32);
                RtwWpaCrypto::derivePtk(pmk, plan.bssid, mac, anonce, snonce, ptk);
            }
            // A new challenge supersedes the previous M2. If submission
            // fails, its timeout is a transport issue, even after an older
            // M2 succeeded. A duplicate request retains the original proof.
            if (phase != State::WaitM3 || replay != lastReplay) currentM2 = false;
            phase = State::WaitM3;
            lastReplay = replay;
            if (!reply(io, p, PairM2, plan.rsn, plan.rsnLength)) return false;
            currentM2 = true;
            ++m2Sent;
            return true;
        }
        const bool group = flags == GroupM1;
        const bool pair = flags == PairM3;
        if ((!pair && !group) || (group && (!authorized() || !protectedFrame)) ||
            (pair && (phase == State::WaitM1 || be16(p+7) != 16 || memcmp(anonce,p+17,32))) ||
            (group && be16(p+7) != 0 && be16(p+7) != 16) || size < 24 || (size & 7)) return false;
        if (replay < lastReplay || (replay == lastReplay && (!authorized() || lastGroup != group))) {
            ++replays;
            return false;
        }
        if (!checkMic(p, Header + size)) { ++micFailures; return false; }
        if (pair) verifiedM3 = true;
        if (replay == lastReplay) {
            if (!RtwWpaCrypto::constantTimeEqual(lastMic,p+81,16)) return false;
            return reply(io, p, group ? GroupM2 : PairM4, nullptr, 0);
        }
        if (pair && authorized() && lastGroup) return false;
        struct Plain {
            uint8_t bytes[MaxData];
            ~Plain() { RtwWpaCrypto::secureZero(bytes,sizeof(bytes)); }
        } plain;
        size_t len = sizeof(plain.bytes);
        if (!RtwWpaCrypto::aesKeyUnwrap(ptk+16,p+Header,size,plain.bytes,&len)) return false;
        const uint8_t *key = nullptr;
        uint8_t index = 0;
        if (!parse(plain.bytes,len,group,key,index)) return false;
        const bool same = authorized() && RtwWpaCrypto::constantTimeEqual(gtk,key,16);
        if ((same && index != gtkId) || (pair && authorized() && !same)) return false;
        // Publish M4 unencrypted before making CAM keys valid. A retransmitted
        // M3, including one with a raised replay counter, never resets PNs.
        if (pair && !reply(io,p,PairM4,nullptr,0)) return false;
        if (!authorized() && !io.install(4,ptk+32)) return fail();
        if (!same) {
            if (!io.install(index,key)) return fail();
            if (authorized() && index != gtkId && !io.erase(gtkId)) return fail();
            gtkId = index;
            memcpy(gtk,key,16);
            uint64_t rsc = 0;
            for (unsigned i = 0; i < 6; ++i) rsc |= uint64_t(p[65+i]) << (8*i);
            for (auto &pn : rxPn[1]) pn = rsc;
            if (group) ++groupUpdates;
        }
        phase = State::Authorized;
        RtwWpaCrypto::secureZero(pmk,sizeof(pmk));
        RtwWpaCrypto::secureZero(snonce,sizeof(snonce));
        RtwWpaCrypto::secureZero(ptk+32,32);
        lastReplay = replay;
        lastGroup = group;
        memcpy(lastMic,p+81,16);
        return !group || reply(io,p,GroupM2,nullptr,0);
    }
private:
    State phase = State::Off;
    uint8_t pmk[32] = {}, ptk[64] = {}, anonce[32] = {}, snonce[32] = {};
    uint8_t gtk[16] = {}, gtkId = 0, lastMic[16] = {};
    uint64_t epoch = 0, lastReplay = 0, rxPn[2][16] = {};
    bool lastGroup = false, currentM2 = false, verifiedM3 = false;
    uint16_t apLength = 0;
    uint8_t apRsn[257] = {}, early[Header + MaxData] = {};
    size_t earlyBytes = 0;
    bool fail() { phase = State::Failed; return false; }
    static uint16_t be16(const uint8_t *p) { return uint16_t((p[0] << 8) | p[1]); }
    static void put16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
    static bool valid(const uint8_t *p, size_t n) {
        if (!p || n < Header || (p[0] != 1 && p[0] != 2) || p[1] != 3 || p[4] != 2) return false;
        const size_t bytes = Header + be16(p+97);
        return bytes <= n && bytes <= Header + MaxData && bytes == 4U + be16(p+2);
    }
    bool checkMic(const uint8_t *p, size_t n) const {
        uint8_t copy[Header + MaxData], digest[20];
        memcpy(copy,p,n);
        memset(copy+81,0,16);
        RtwWpaCrypto::hmacSha1(ptk,16,copy,n,digest);
        const bool ok = RtwWpaCrypto::constantTimeEqual(digest,p+81,16);
        RtwWpaCrypto::secureZero(copy,sizeof(copy));
        RtwWpaCrypto::secureZero(digest,sizeof(digest));
        return ok;
    }
    bool parse(const uint8_t *data, size_t n, bool group, const uint8_t *&key, uint8_t &index) const {
        bool rsn = false;
        for (size_t pos = 0; pos < n;) {
            const auto *ie = data + pos;
            if (ie[0] == 221 && !RtwJoinRequest::nonzero(ie+1,n-pos-1)) break;
            if (n-pos < 2 || size_t(ie[1])+2 > n-pos) return false;
            if (ie[0] == 48) {
                if (rsn || ie[1]+2 != apLength || memcmp(ie,apRsn,apLength)) return false;
                rsn = true;
            } else if (ie[0] == 221 && ie[1] >= 4 && RtwJoinPolicy::suite(ie+2,1)) {
                if (key || ie[1] != 22 || (ie[6] & 0xf8) || ie[7]) return false;
                index = ie[6] & 3;
                key = ie+8;
            }
            pos += size_t(ie[1])+2;
        }
        return key && (group || rsn);
    }
    template<class IO> bool reply(IO &io, const uint8_t *in, uint16_t flags,
                                  const uint8_t *ie, uint16_t length) const {
        uint8_t out[Header+257] = {}, digest[20];
        out[0] = in[0]; out[1] = 3; out[4] = 2;
        put16(out+2, uint16_t(Header + length - 4));
        put16(out+5, flags);
        memcpy(out+9,in+9,8);
        if (length) {
            memcpy(out+17,snonce,32);
            put16(out+97,length);
            memcpy(out+Header,ie,length);
        }
        RtwWpaCrypto::hmacSha1(ptk,16,out,Header+length,digest);
        memcpy(out+81,digest,16);
        const bool sent = io.send(out,Header+length,flags == GroupM2);
        RtwWpaCrypto::secureZero(digest,sizeof(digest));
        RtwWpaCrypto::secureZero(out,sizeof(out));
        return sent;
    }
};
