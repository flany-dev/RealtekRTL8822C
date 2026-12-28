// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#ifndef RTW_REGULATORY_POLICY_HPP
#define RTW_REGULATORY_POLICY_HPP

#include <stdint.h>

namespace RtwRegulatoryPolicy {

enum class PowerDomain : uint8_t {
    Fcc, JapanMkk, Etsi, IndustryCanada, Korea, Australia, Chile, Ukraine,
    Mexico, China, Qatar, UnitedKingdom, Unknown
};

enum class DfsRegion : uint8_t {
    Unset,
    Fcc,
    Etsi,
    Japan
};

struct CountryProfile {
    char alpha2[3];
    PowerDomain powerDomain2GHz;
    PowerDomain powerDomain5GHz;
    DfsRegion dfsRegion;
    uint16_t firstRule;
    uint8_t ruleCount;
};

enum class LookupResult : uint8_t {
    Supported,
    InvalidCode,
    UnsupportedRegion
};

enum class ChannelClass : uint8_t {
    Unsupported,
    TwoGHz,
    FiveGHzNonDfs,
    FiveGHzDfs
};

enum class TxDisposition : uint8_t {
    DeniedUnknownRegion,
    DeniedUnsupportedChannel,
    ReceiveOnlyCurrentScope,
    RequiresRegionalAndPowerValidation
};

struct Evaluation {
    LookupResult regionResult;
    ChannelClass channelClass;
    PowerDomain powerDomain;
    DfsRegion dfsRegion;
    TxDisposition disposition;
};

struct ChannelPlan {
    uint8_t primary, center, bandwidth, index, group, dbm;
    bool passive, indoor, etsiWmm;
    int8_t limits[5]; // OFDM, HT1, HT2, VHT1, VHT2 relative to PG
};

const char* domainName(PowerDomain domain);
bool plan5GHz(const CountryProfile& profile, unsigned primary, unsigned center,
              unsigned bandwidth, unsigned rfe, unsigned constraint, ChannelPlan& out);
bool passiveChannel(const CountryProfile& profile, unsigned primary);
bool hasDfsChannels(const CountryProfile& profile, unsigned rfe);
LookupResult lookupCountry(const char* alpha2, CountryProfile* profile);
ChannelClass classifyChannel(uint16_t channel);
bool requiresDfs(uint16_t channel);
Evaluation evaluate(const char* alpha2, uint16_t channel);

} // namespace RtwRegulatoryPolicy

#endif
