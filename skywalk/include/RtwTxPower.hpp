// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2018-2019 Realtek Corporation
// RTL8822C type0 PG, regulatory ceilings and DPD offsets from rtw88
// a56bcd26 (phy.c, sar.c, rtw8822c.c, rtw8822c_table.c).
#pragma once
#include "RtwStationPolicy.hpp"

struct RtwTxPower {
    struct Efuse {
        struct Path { uint8_t base[14], delta, delta2, reserved[4], wide, wide2; } path[2];
        struct Low { uint8_t cck[6], base[5], delta, delta2; } low[2];
    };
    uint8_t ref[2], diff[44], cck[2], cckDiff[4];
    static int signed4(unsigned n) { return int((n & 15U) ^ 8U) - 8; }
    static int lesser(int a, int b) { return a < b ? a : b; }
    static bool make(const Efuse &board, unsigned ch, uint16_t country, RtwTxPower &out,
                     RtwStationPolicy::Width width = {}, uint8_t apLimit = 127) {
        using namespace RtwStationPolicy;
        if (!width.center && !width.bw && !width.index && ch <= 255) width.center = uint8_t(ch);
        if (!width.allowed(ch,country) || !apLimit) return false;
        const bool five = ch > 14;
        const auto *reg = profile(country);
        const auto domain = five ? reg->high : reg->low;
        const unsigned center = width.center, bw = width.bw;
        const unsigned group = five ? (center <= 42 ? 0 : center <= 48 ? 1 : center <= 155 ? 10 : center <= 161 ? 11 : 12) :
                                      (center <= 2 ? 0 : center <= 5 ? 1 : center <= 8 ? 2 : center <= 11 ? 3 : 4);
        const auto *baseLimit = RtwStationRules::Limit20[domain][slot(ch)];
        int limits[] = {baseLimit[1],baseLimit[2],baseLimit[3],baseLimit[2],baseLimit[3]};
        int cap = lesser(ceiling(ch,0,country),ceiling(center,bw,country));
        if (bw) {
            const auto half = width.secondaryCenter();
            cap = lesser(cap,ceiling(half,1,country));
            const auto *ht = RtwStationRules::Limit40[domain][slot(half,1)];
            for (unsigned i=0; i<2; ++i) {
                limits[1+i] = lesser(limits[1+i],ht[i]);
                limits[3+i] = bw == 2 ? lesser(limits[1+i],RtwStationRules::Limit80[domain][slot(center,2)][i]) : limits[1+i];
            }
        }
        // rtw_sar_to_phy converts an absolute cap using txgi_factor as
        // a shift. Compare absolute limits first and subtract the PG base
        // once. EFUSE nibble deltas below use the separate phy.c multiplier.
        for (unsigned i=0; i<(1U<<bw); ++i)
            cap = lesser(cap,ceiling(center-2*((1U<<bw)-1)+4*i,0,country));
        const int absolute = lesser(127,lesser(cap,apLimit) << 2);
        for (unsigned i=0; i<5; ++i) {
            if (limits[i] == 127) return false;
            limits[i] = lesser(limits[i],absolute) - (i ? 64 : 68);
        }
        const int rates[][10] = {{20,20,20,16,12,8,4,0}, {24,24,20,16,12,8,4,0,-4,-8}};
        RtwTxPower next = {};
        int minimum[44] = {};
        for (unsigned path = 0; path < 2; ++path) {
            const auto &p = board.path[path];
            const auto &low = board.low[path];
            const int base = five ? p.base[group] : low.base[group];
            const unsigned d = five ? p.delta : low.delta, d2 = five ? p.delta2 : low.delta2;
            if (base > 127 || !base || d == 255 || d2 == 255) return false;
            if (!five) {
                const int cck = low.cck[group];
                if (!cck || cck > 127 || baseLimit[0] == 127) return false;
                const int limit = lesser(baseLimit[0],absolute) - 72;
                const int ref = cck + lesser(0,limit);
                if (ref < 0 || ref > 127) return false;
                next.cck[path] = uint8_t(ref);
                for (int i=0; i<4; ++i) {
                    int power = cck + lesser(12-4*i,limit);
                    if (power < 0 || power > 127) return false;
                    next.cckDiff[i] = uint8_t(power-ref);
                }
            }
            int one = base + (bw ? 0 : 2*signed4(d >> 4));
            int two = one + 2*signed4(bw ? d2 >> 4 : d2);
            if (bw == 2) {
                const int upper = p.base[group+1];
                if (!upper || upper > 127 || p.wide == 255 || p.wide2 == 255) return false;
                one = (base + upper)/2 + 2*signed4(p.wide >> 4);
                two = one + 2*signed4(p.wide2 >> 4);
            }
            const int ref = one + lesser(0,lesser(limits[1],limits[3]));
            if (ref < 0 || ref > 127) return false;
            next.ref[path] = uint8_t(ref);
            const int sections[] = {base + 2*signed4(d),one,two,one,two};
            for (unsigned i = 0; i < (five ? 44U : 24U); ++i) {
                unsigned section = i < 24 ? i/8 : 3+(i-24)/10;
                unsigned mcs = i < 24 ? i%8 : (i-24)%10;
                const int power = sections[section] + lesser(rates[section != 0][mcs],limits[section]) - (mcs < 2 ? 12 : 0);
                const int diff = power - ref;
                if (power < 0 || power > 127 || diff < -64 || diff > 63) return false;
                if (!path || diff < minimum[i]) minimum[i] = diff;
            }
        }
        for (unsigned i = 0; i < 44; ++i) {
            if (next.ref[0] + minimum[i] < 0 || next.ref[1] + minimum[i] < 0) return false;
            next.diff[i] = minimum[i] & 0x7f;
        }
        out = next;
        return true;
    }
};

// TXAGC is write-only. Verify each section through the vendor report mux.
class RtwTxPowerState {
    template<class IO> static bool verify(IO &io,unsigned first,const uint8_t *diff,unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            io.masked(0x1c7c, 1U << 23, 0);
            io.masked(0x1c7c, 0x7f000000, first+i);
            io.masked(0x1c7c, 1U << 23, 1);
            const auto raw = io.read(0x2de8);
            io.masked(0x1c7c, 1U << 23, 0);
            if (raw == UINT32_MAX || (raw & 127U) != diff[i]) return false;
        }
        return true;
    }
    template<class IO> static void write(IO &io,unsigned first,const uint8_t *diff,unsigned count) {
        for (unsigned i=0; i<count; i+=4) {
            uint32_t packed = 0;
            for (unsigned j=0; j<4; ++j) packed |= uint32_t(diff[i+j]) << (8*j);
            io.write(0x3a00+first+i,packed);
        }
    }
public:
    template<class IO> bool apply(IO &io, const RtwTxPower::Efuse &board, uint8_t channel,
                                  uint16_t country, RtwTxPower &observed,
                                  RtwStationPolicy::Width width = {}, uint8_t apLimit = 127) {
        const bool five = channel > 14;
        RtwTxPower p;
        if (!RtwTxPower::make(board,channel,country,p,width,apLimit)) return false;
        io.masked(0x1c90, 1U << 15, 0);
        for (unsigned i=0; i<2; ++i) {
            if (!five) io.masked(i ? 0x41a0 : 0x18a0,0x7f0000,p.cck[i]);
            io.masked(i ? 0x41e8 : 0x18e8,0x1fc00,p.ref[i]);
        }
        if (!five) write(io,0,p.cckDiff,4);
        write(io,4,p.diff,24);
        if (five) write(io,44,p.diff+24,20);
        io.sync();
        for (unsigned i=0; i<2; ++i) {
            auto raw = io.read(i ? 0x41e8 : 0x18e8);
            if (raw == UINT32_MAX || ((raw>>10)&127U) != p.ref[i]) return false;
            if (!five) {
                raw = io.read(i ? 0x41a0 : 0x18a0);
                if (raw == UINT32_MAX || ((raw>>16)&127U) != p.cck[i]) return false;
            }
        }
        if (!verify(io,4,p.diff,24) || !(five ? verify(io,44,p.diff+24,20) : verify(io,0,p.cckDiff,4))) return false;
        observed = p;
        return true;
    }
};
