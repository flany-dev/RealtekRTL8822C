// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#include <cassert>
#include <cstdint>

namespace {

enum CoexScoreboardBits : std::uint16_t {
    kCoexScbdActive = 0x0001U,
    kCoexScbdOnoff = 0x0002U,
    kCoexScbdScan = 0x0004U,
    kCoexScbdWlBusy = 0x0040U,
};

struct CoexEfusePolicy {
    std::uint8_t rfBoardOption;
    std::uint8_t btSetting;
    bool btCoexEnabled;
    bool shareAnt;
    bool wlgAtBtg;
};

struct CoexPtaTables {
    std::uint32_t tableBt;
    std::uint32_t tableWl;
};

static CoexEfusePolicy decodeCoexEfuse(std::uint8_t rawBoardOption,
                                       std::uint8_t btSetting) {
    const std::uint8_t rfBoardOption =
        (rawBoardOption == 0xFFU) ? 0x00U : rawBoardOption;
    const bool btCoexEnabled = ((rfBoardOption & 0xE0U) == 0x20U);
    const bool shareAnt = ((btSetting & 0x01U) != 0);
    return {rfBoardOption, btSetting, btCoexEnabled, shareAnt, shareAnt};
}

static bool updateScoreboard(std::uint16_t* cachedScoreboard,
                             std::uint16_t bitMask,
                             bool set,
                             bool force,
                             std::uint16_t* regOut) {
    std::uint16_t val =
        static_cast<std::uint16_t>(kCoexScbdOnoff | *cachedScoreboard);
    if (set) {
        val |= bitMask;
    } else {
        val &= static_cast<std::uint16_t>(~bitMask);
    }
    if (!force && val == *cachedScoreboard) {
        return false;
    }
    *cachedScoreboard = val;
    *regOut = static_cast<std::uint16_t>(val | 0x8000U);
    return true;
}

static CoexPtaTables selectRuntimeTables(bool btCoexEnabled,
                                         bool stopDm,
                                         bool is5GHz,
                                         bool shareAnt,
                                         bool wlConnected,
                                         bool wlConnecting,
                                         bool scanning) {
    if (!btCoexEnabled || stopDm) {
        const std::uint32_t wifiOnly =
            shareAnt ? 0x66555555U : 0xFFFFFFFFU;
        return {wifiOnly, wifiOnly};
    }
    if (is5GHz) {
        return {0xFFFFFFFFU, 0xFFFFFFFFU};
    }
    if (shareAnt) {
        if (wlConnected) {
            return {0x66555555U, 0x6A5A5AAAU};
        }
        if (scanning || wlConnecting) {
            return {0x66555555U, 0x5A5A5A5AU};
        }
        return {0x55555555U, 0x55555555U};
    }
    const bool wlActive = wlConnected || wlConnecting || scanning;
    if (wlActive) {
        return {0x66555555U, 0xAAAAAAAAU};
    }
    return {0xFFFFFFFFU, 0xFFFFFFFFU};
}

} // namespace

int main() {
    // Erased EFUSE 0xC1 defaults to 0x00 and keeps BT coex disabled.
    const CoexEfusePolicy erased = decodeCoexEfuse(0xFFU, 0x01U);
    assert(erased.rfBoardOption == 0x00U);
    assert(!erased.btCoexEnabled);
    assert(erased.shareAnt);
    assert(erased.wlgAtBtg);

    // Combo board option 0x20 enables BT coex; 0xC3 bit 0 selects shared antenna.
    const CoexEfusePolicy comboShared = decodeCoexEfuse(0x21U, 0x01U);
    assert(comboShared.rfBoardOption == 0x21U);
    assert(comboShared.btCoexEnabled);
    assert(comboShared.shareAnt);
    assert(comboShared.wlgAtBtg);

    const CoexEfusePolicy comboDedicated = decodeCoexEfuse(0x20U, 0x00U);
    assert(comboDedicated.btCoexEnabled);
    assert(!comboDedicated.shareAnt);
    assert(!comboDedicated.wlgAtBtg);

    const CoexEfusePolicy nonCombo = decodeCoexEfuse(0x00U, 0x00U);
    assert(!nonCombo.btCoexEnabled);

    // Scoreboard preserves ONOFF bit, suppresses redundant writes unless forced,
    // and toggles scan/busy bits cleanly.
    std::uint16_t scbd = 0U;
    std::uint16_t reg = 0U;
    assert(updateScoreboard(&scbd, kCoexScbdActive | kCoexScbdOnoff, true, true, &reg));
    assert(scbd == (kCoexScbdActive | kCoexScbdOnoff));
    assert(reg == 0x8003U);

    assert(!updateScoreboard(&scbd, kCoexScbdActive | kCoexScbdOnoff, true, false, &reg));
    assert(updateScoreboard(&scbd, kCoexScbdScan, true, false, &reg));
    assert(reg == 0x8007U);
    assert(updateScoreboard(&scbd, kCoexScbdWlBusy, true, false, &reg));
    assert(reg == 0x8047U);
    assert(updateScoreboard(&scbd, kCoexScbdScan, false, false, &reg));
    assert(reg == 0x8043U);

    // Runtime table selection across bands, antenna topology, and connection states.
    const CoexPtaTables fiveG =
        selectRuntimeTables(true, false, true, true, true, false, false);
    assert(fiveG.tableBt == 0xFFFFFFFFU && fiveG.tableWl == 0xFFFFFFFFU);

    const CoexPtaTables sharedIdle =
        selectRuntimeTables(true, false, false, true, false, false, false);
    assert(sharedIdle.tableBt == 0x55555555U && sharedIdle.tableWl == 0x55555555U);

    const CoexPtaTables sharedScan =
        selectRuntimeTables(true, false, false, true, false, false, true);
    assert(sharedScan.tableBt == 0x66555555U && sharedScan.tableWl == 0x5A5A5A5AU);

    const CoexPtaTables sharedConnecting =
        selectRuntimeTables(true, false, false, true, false, true, false);
    assert(sharedConnecting.tableBt == 0x66555555U && sharedConnecting.tableWl == 0x5A5A5A5AU);

    const CoexPtaTables sharedConnected =
        selectRuntimeTables(true, false, false, true, true, false, false);
    assert(sharedConnected.tableBt == 0x66555555U && sharedConnected.tableWl == 0x6A5A5AAAU);

    const CoexPtaTables dedicatedIdle =
        selectRuntimeTables(true, false, false, false, false, false, false);
    assert(dedicatedIdle.tableBt == 0xFFFFFFFFU && dedicatedIdle.tableWl == 0xFFFFFFFFU);

    const CoexPtaTables dedicatedActive =
        selectRuntimeTables(true, false, false, false, true, false, false);
    assert(dedicatedActive.tableBt == 0x66555555U && dedicatedActive.tableWl == 0xAAAAAAAAU);

    const CoexPtaTables wifiOnlyShared =
        selectRuntimeTables(false, true, false, true, true, false, false);
    assert(wifiOnlyShared.tableBt == 0x66555555U && wifiOnlyShared.tableWl == 0x66555555U);

    const CoexPtaTables wifiOnlyDedicated =
        selectRuntimeTables(false, true, false, false, true, false, false);
    assert(wifiOnlyDedicated.tableBt == 0xFFFFFFFFU && wifiOnlyDedicated.tableWl == 0xFFFFFFFFU);

    return 0;
}
