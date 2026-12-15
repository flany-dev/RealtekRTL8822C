// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#include <cassert>
#include <cstddef>
#include <vector>

namespace {

enum InterruptKind {
    kLegacyIntx = 0,
    kPciMessaged = 1,
};

struct InterruptDescriptor {
    int typeFlags;
    bool registerSucceeds;
};

struct SelectionResult {
    bool ok;
    int selectedIndex;
    bool isMsi;
    bool msiFallback;
};

static SelectionResult selectInterruptSource(
    const std::vector<InterruptDescriptor>& descriptors) {
    int firstMsiIndex = -1;
    int firstLegacyIndex = -1;
    for (int idx = 0; idx < static_cast<int>(descriptors.size()) && idx < 16;
         idx++) {
        if ((descriptors[static_cast<std::size_t>(idx)].typeFlags &
             kPciMessaged) != 0) {
            if (firstMsiIndex < 0) firstMsiIndex = idx;
        } else {
            if (firstLegacyIndex < 0) firstLegacyIndex = idx;
        }
    }

    int candidates[2] = {-1, -1};
    bool candidateIsMsi[2] = {false, false};
    int candidateCount = 0;
    if (firstMsiIndex >= 0) {
        candidates[candidateCount] = firstMsiIndex;
        candidateIsMsi[candidateCount] = true;
        candidateCount++;
    }
    if (firstLegacyIndex >= 0) {
        candidates[candidateCount] = firstLegacyIndex;
        candidateIsMsi[candidateCount] = false;
        candidateCount++;
    }
    if (candidateCount == 0) {
        candidates[0] = 0;
        candidateIsMsi[0] = false;
        candidateCount = 1;
    }

    for (int c = 0; c < candidateCount; c++) {
        const int idx = candidates[c];
        const bool canRegister =
            idx >= 0 &&
            idx < static_cast<int>(descriptors.size()) &&
            descriptors[static_cast<std::size_t>(idx)].registerSucceeds;
        if (canRegister) {
            return {true, idx, candidateIsMsi[c],
                    !candidateIsMsi[c] && firstMsiIndex >= 0};
        }
    }
    return {false, -1, false, false};
}

} // namespace

int main() {
    // Typical AMD topology: legacy INTx at index 0, MSI at index 1.
    const SelectionResult amdStandard = selectInterruptSource({
        {kLegacyIntx, true},
        {kPciMessaged, true},
    });
    assert(amdStandard.ok);
    assert(amdStandard.selectedIndex == 1);
    assert(amdStandard.isMsi);
    assert(!amdStandard.msiFallback);

    // AMD GSI >= 24 (issue #5): legacy index 0 registration fails, MSI index 1 succeeds.
    const SelectionResult amdHighGsi = selectInterruptSource({
        {kLegacyIntx, false},
        {kPciMessaged, true},
    });
    assert(amdHighGsi.ok);
    assert(amdHighGsi.selectedIndex == 1);
    assert(amdHighGsi.isMsi);
    assert(!amdHighGsi.msiFallback);

    // MSI registration fails -> falls back to legacy index 0.
    const SelectionResult msiFallback = selectInterruptSource({
        {kLegacyIntx, true},
        {kPciMessaged, false},
    });
    assert(msiFallback.ok);
    assert(msiFallback.selectedIndex == 0);
    assert(!msiFallback.isMsi);
    assert(msiFallback.msiFallback);

    // MSI already at index 0.
    const SelectionResult msiAtZero = selectInterruptSource({
        {kPciMessaged, true},
        {kLegacyIntx, true},
    });
    assert(msiAtZero.ok);
    assert(msiAtZero.selectedIndex == 0);
    assert(msiAtZero.isMsi);
    assert(!msiAtZero.msiFallback);

    // Legacy-only platform.
    const SelectionResult legacyOnly = selectInterruptSource({
        {kLegacyIntx, true},
    });
    assert(legacyOnly.ok);
    assert(legacyOnly.selectedIndex == 0);
    assert(!legacyOnly.isMsi);
    assert(!legacyOnly.msiFallback);

    // Empty interrupt specifier table fails cleanly after trying index 0.
    const SelectionResult emptyTable = selectInterruptSource({});
    assert(!emptyTable.ok);
    assert(emptyTable.selectedIndex == -1);

    return 0;
}
