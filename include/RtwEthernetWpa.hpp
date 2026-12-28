// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "RtwWpaCrypto.hpp"
#include <string.h>

// One WPA2-Personal/CCMP association. The controller serializes receive(),
// retry() and finish() on its work loop. A replacement PTK is staged until
// the protected fourth message has left both the DMA and MAC queues.
class RtwEthernetWpa {
public:
    enum class Phase : uint8_t { Off, WaitM1, WaitM3, Ready, Drain, Failed };
    enum class Result : uint8_t { Rejected, Pending, Reply, Authorized, Rekeyed, Group, Fatal };
    enum : uint16_t { M1=0x008a, M2=0x010a, M3=0x13ca, M4=0x030a, G1=0x1382, G2=0x0302 };
    static constexpr unsigned Header = 99, MaxData = 256;
    Phase phase;
    uint64_t lastReplay;
    uint32_t m1Count, m3Count, groupCount, micFailures, replayDrops, unwrapFailures;
    uint8_t gtkId;
    bool installed;
    // hostapd switches the group TX key only after distributing G1. Allow
    // the prior slot to receive until the first new group MPDU or timeout.
    bool retiring, replacementSeen;
    static constexpr uint64_t GroupGraceNs = 5000000000ULL;
    template<class Radio> bool retireGroup(Radio& radio, uint64_t age) {
        if (!retiring || (!replacementSeen && age < GroupGraceNs)) return true;
        if (!radio.eraseKey(previousId)) return false;
        retiring = false;
        memset(rxPn[2],0,sizeof(rxPn[2]));
        return true;
    }
    void clear() { RtwWpaCrypto::secureZero(this, sizeof(*this)); }
    void start() { clear(); phase = Phase::WaitM1; }
    bool waiting() const { return phase == Phase::WaitM1 || phase == Phase::WaitM3; }
    bool acceptPn(bool group, unsigned id, unsigned tid, uint64_t pn) {
        const bool old = group && retiring && !replacementSeen && id == previousId;
        if (!installed || tid > 16 || (group ? (!old && id != gtkId) : id != 0) || !pn || pn > MaxPn)
            return false;
        auto& previous = rxPn[old ? 2 : unsigned(group)][tid];
        if (pn <= previous) { ++replayDrops; return false; }
        previous = pn;
        if (group && !old && retiring) replacementSeen = true;
        return true;
    }
    static constexpr uint64_t MaxPn = 0xffffffffffffULL;

    template<class Radio> bool retry(Radio& radio) {
        return phase == Phase::WaitM3 && m2Length && radio.sendKey(m2, m2Length, installed);
    }

    template<class Radio> Result receive(Radio& radio, const uint8_t* p, size_t n, bool protectedFrame,
                                          const uint8_t* pmk, const uint8_t* bssid, const uint8_t* mac,
                                          const uint8_t* rsn, size_t rsnBytes,
                                          const uint8_t* selected, size_t selectedBytes) {
        if (phase == Phase::Off || phase == Phase::Failed || phase == Phase::Drain ||
            !p || n < Header || (p[0] != 1 && p[0] != 2) || p[1] != 3 || p[4] != 2 ||
            !pmk || !mac || !bssid || !rsn || !rsnBytes || !selected || !selectedBytes || selectedBytes > 64)
            return Result::Rejected;
        const unsigned data = be16(p+97), total = Header + data;
        if (data > MaxData || total > n || total != 4U + be16(p+2)) return Result::Rejected;
        const unsigned flags = be16(p+5), keyBytes = be16(p+7);
        uint64_t counter = 0;
        for (unsigned i = 0; i < 8; ++i) counter = (counter << 8) | p[9+i];
        // hostapd PTKSTART sets Secure on a replacement M1. Some APs
        // omit it. Both must arrive protected by the established PTK.
        if (flags == M1 || (installed && flags == (M1 | 0x200))) {
            if (keyBytes != 16 || !nonzero(p+17,32) || protectedFrame != installed) return Result::Rejected;
            if ((installed && counter <= lastReplay) || (phase == Phase::WaitM3 &&
                (counter < challenge || (counter == challenge && memcmp(anonce,p+17,32))))) return replay();
            if (phase != Phase::WaitM3 || memcmp(anonce,p+17,32)) {
                if (!radio.fillNonce(snonce) || !nonzero(snonce,32)) return fail();
                memcpy(anonce,p+17,32);
                RtwWpaCrypto::derivePtk(pmk,bssid,mac,anonce,snonce,pending);
                if (installed && equal(pending+32,active+32,16)) return fail();
            }
            challenge = counter;
            phase = Phase::WaitM3;
            m2Length = Header + unsigned(selectedBytes);
            makeReply(m2,p,installed ? M2 | 0x200 : M2,pending,selected,unsigned(selectedBytes));
            ++m1Count;
            return retry(radio) ? Result::Reply : Result::Pending;
        }
        const bool group = flags == G1;
        if ((!group && flags != M3) || (data & 7) || data < 24 ||
            (group && (phase != Phase::Ready || !protectedFrame || (keyBytes && keyBytes != 16))) ||
            (!group && (keyBytes != 16 || phase == Phase::WaitM1 || memcmp(anonce,p+17,32))))
            return Result::Rejected;
        const bool repeat = !group && phase == Phase::Ready;
        if (!group && !repeat && protectedFrame != installed) return Result::Rejected;
        if (repeat && (lastGroup || (lastPairProtected && !protectedFrame))) return replay();
        if ((installed && counter < lastReplay) || (phase == Phase::WaitM3 && counter <= challenge))
            return replay();
        const auto* ptk = group || repeat ? active : pending;
        if (!validMic(p,total,ptk)) { ++micFailures; return Result::Rejected; }
        if (installed && counter == lastReplay) {
            if (phase != Phase::Ready || lastGroup != group || !equal(p+81,lastMic,16)) return replay();
            return reply(radio,p,group,ptk,group || lastPairProtected);
        }
        struct Plain {
            uint8_t bytes[MaxData];
            ~Plain() { RtwWpaCrypto::secureZero(bytes,sizeof(bytes)); }
        } plain;
        size_t size = sizeof(plain.bytes);
        if (!RtwWpaCrypto::aesKeyUnwrap(ptk+16,p+Header,data,plain.bytes,&size)) {
            ++unwrapFailures;
            return Result::Rejected;
        }
        const uint8_t* key = nullptr;
        uint8_t slot = 0;
        if (!extract(plain.bytes,size,group,rsn,rsnBytes,key,slot)) return Result::Rejected;
        const bool same = installed && equal(key,gtk,16);
        if ((same && slot != gtkId) || (repeat && !same) ||
            (hasPrevious && equal(key,previousGtk,16))) return replay();
        if (repeat) {
            remember(p,counter,false);
            return reply(radio,p,false,active,lastPairProtected);
        }
        uint64_t rsc = 0;
        for (unsigned i = 0; i < 6; ++i) rsc |= uint64_t(p[65+i]) << (8*i);
        if (group) {
            if (!same && !replaceGroup(radio,key,slot,rsc)) return fail();
            if (!same) ++groupCount;
            remember(p,counter,true);
            return reply(radio,p,true,active,true) == Result::Reply ? Result::Group : Result::Pending;
        }
        if (installed) radio.holdOutput(true);
        if (reply(radio,p,false,pending,installed) != Result::Reply) {
            if (installed) radio.holdOutput(false);
            return Result::Pending;
        }
        lastPairProtected = installed;
        remember(p,counter,false);
        memcpy(stagedGtk,key,16);
        stagedId = slot;
        stagedRsc = rsc;
        phase = Phase::Drain;
        return finish(radio);
    }

    template<class Radio> Result finish(Radio& radio) {
        if (phase != Phase::Drain) return Result::Rejected;
        if (installed && !radio.keyQueueEmpty()) return Result::Pending;
        if (!radio.programKey(4,pending+32)) return fail();
        if ((!installed || !equal(gtk,stagedGtk,16)) &&
            !replaceGroup(radio,stagedGtk,stagedId,stagedRsc)) return fail();
        memcpy(active,pending,sizeof(active));
        RtwWpaCrypto::secureZero(pending,sizeof(pending));
        RtwWpaCrypto::secureZero(stagedGtk,sizeof(stagedGtk));
        RtwWpaCrypto::secureZero(snonce,sizeof(snonce));
        RtwWpaCrypto::secureZero(m2,sizeof(m2));
        m2Length = 0;
        memset(rxPn[0],0,sizeof(rxPn[0]));
        const bool rekey = installed;
        installed = true;
        phase = Phase::Ready;
        ++m3Count;
        radio.resetPairwiseCounters();
        if (rekey) radio.holdOutput(false);
        return rekey ? Result::Rekeyed : Result::Authorized;
    }

private:
    uint8_t active[48], pending[64], snonce[32], anonce[32], gtk[16], previousGtk[16];
    uint8_t lastMic[16], stagedGtk[16], stagedId, m2[Header+64];
    uint8_t previousId;
    bool hasPrevious, lastGroup, lastPairProtected;
    unsigned m2Length;
    uint64_t challenge, stagedRsc, rxPn[3][17];
    static uint16_t be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
    static void put(uint8_t* p, unsigned v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
    static bool nonzero(const uint8_t* p, size_t n) {
        uint8_t v = 0;
        while (n--) v |= *p++;
        return v != 0;
    }
    static bool equal(const uint8_t* a, const uint8_t* b, size_t n) {
        return RtwWpaCrypto::constantTimeEqual(a,b,n);
    }
    Result replay() { ++replayDrops; return Result::Rejected; }
    Result fail() { phase = Phase::Failed; return Result::Fatal; }
    void remember(const uint8_t* p, uint64_t counter, bool group) {
        lastReplay = counter;
        lastGroup = group;
        memcpy(lastMic,p+81,16);
    }
    template<class Radio> bool replaceGroup(Radio& radio, const uint8_t* key, uint8_t id, uint64_t rsc) {
        if (!retireGroup(radio,GroupGraceNs) || !radio.programKey(id,key)) return false;
        if (installed) {
            if (gtkId != id) {
                previousId = gtkId;
                retiring = true;
                replacementSeen = false;
                memcpy(rxPn[2],rxPn[1],sizeof(rxPn[2]));
                radio.startGroupGrace();
            }
            hasPrevious = true;
            memcpy(previousGtk,gtk,16);
        }
        memcpy(gtk,key,16);
        gtkId = id;
        for (auto& last : rxPn[1]) last = rsc;
        return true;
    }
    static bool validMic(const uint8_t* p, unsigned bytes, const uint8_t* kck) {
        uint8_t copy[Header+MaxData], digest[20];
        memcpy(copy,p,bytes);
        memset(copy+81,0,16);
        RtwWpaCrypto::hmacSha1(kck,16,copy,bytes,digest);
        const bool ok = equal(digest,p+81,16);
        RtwWpaCrypto::secureZero(copy,sizeof(copy));
        RtwWpaCrypto::secureZero(digest,sizeof(digest));
        return ok;
    }
    static bool extract(const uint8_t* buf, size_t n, bool group, const uint8_t* rsn,
                        size_t rsnBytes, const uint8_t*& key, uint8_t& id) {
        bool seen = false;
        for (size_t at = 0; at < n;) {
            const auto* ie = buf+at;
            if (ie[0] == 221 && !nonzero(ie+1,n-at-1)) break;
            if (n-at < 2 || ie[1] > n-at-2) return false;
            const unsigned size = 2U+ie[1];
            if (ie[0] == 48) {
                if (seen || size != rsnBytes || memcmp(ie,rsn,size)) return false;
                seen = true;
            } else if (ie[0] == 221 && size >= 6 && !memcmp(ie+2,"\x00\x0f\xac\x01",4)) {
                if (key || size != 24 || (ie[6] & 0xf8) || ie[7]) return false;
                id = ie[6] & 3;
                key = ie+8;
            }
            at += size;
        }
        return key && (group || seen);
    }
    void makeReply(uint8_t* out, const uint8_t* p, unsigned flags, const uint8_t* kck,
                   const uint8_t* ie, unsigned n) const {
        memset(out,0,Header+n);
        out[0] = p[0]; out[1] = 3; out[4] = 2;
        put(out+2,Header+n-4); put(out+5,flags);
        memcpy(out+9,p+9,8);
        if (n) {
            memcpy(out+17,snonce,32);
            put(out+97,n);
            memcpy(out+Header,ie,n);
        }
        uint8_t digest[20];
        RtwWpaCrypto::hmacSha1(kck,16,out,Header+n,digest);
        memcpy(out+81,digest,16);
        RtwWpaCrypto::secureZero(digest,sizeof(digest));
    }
    template<class Radio> Result reply(Radio& radio, const uint8_t* p, bool group,
                                        const uint8_t* kck, bool protect) const {
        uint8_t out[Header];
        makeReply(out,p,group ? G2 : M4,kck,nullptr,0);
        const bool sent = radio.sendKey(out,Header,protect);
        RtwWpaCrypto::secureZero(out,sizeof(out));
        return sent ? Result::Reply : Result::Pending;
    }
};
