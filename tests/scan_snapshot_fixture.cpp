// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2026 RealtekRTL8822C contributors. */

#include <cassert>
#include <cstdio>
#include <cstring>
#include <IOKit/IOReturn.h>
#include "RTL8822CUserClientShared.h"
#include "RTL8822CClient.h"

static RTL8822CUserClientScanSnapshot emptySnapshot(uint32_t version) {
    RTL8822CUserClientScanSnapshot snapshot = {};
    snapshot.version = version;
    snapshot.generation = 42;
    snapshot.entrySize = sizeof(RTL8822CUserClientScanEntry);
    return snapshot;
}

static void append(RTL8822CUserClientScanSnapshot& snapshot, const char* ssid,
                   uint8_t mode, uint8_t flags, uint16_t channel = 36) {
    assert(snapshot.count < RTL8822C_SCAN_SNAPSHOT_MAX_ENTRIES);
    auto& entry = snapshot.entries[snapshot.count++];
    entry.bssid[0] = 0x02;
    entry.bssid[5] = static_cast<uint8_t>(snapshot.count);
    entry.ssidLength = static_cast<uint8_t>(strlen(ssid));
    assert(entry.ssidLength <= 32);
    memcpy(entry.ssid, ssid, entry.ssidLength);
    entry.securityMode = mode;
    entry.flags = flags;
    entry.primaryChannel = entry.centerChannel = channel;
    entry.bandwidth = 20;
    entry.rssi = -50;
    entry.lastSeenAgeMs = 1234;
}

static void emit(const RTL8822CUserClientScanSnapshot& snapshot) {
    char output[16384];
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnSuccess);
    puts(output);
}

static void validateFormatter() {
    auto snapshot = emptySnapshot(RTL8822C_SCAN_SNAPSHOT_VERSION);
    char output[16384];
    assert(RTWClientFormatScanSnapshotJSON(nullptr, output, sizeof(output)) ==
           kIOReturnBadArgument);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, nullptr, sizeof(output)) ==
           kIOReturnBadArgument);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, 0) == kIOReturnBadArgument);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, 1) == kIOReturnNoSpace);
    assert(output[0] == '\0');
    snapshot.version = 4;
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnBadMessageID);
    snapshot.version = RTL8822C_SCAN_SNAPSHOT_VERSION;
    snapshot.entrySize--;
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnBadMessageID);
    snapshot.entrySize++;
    snapshot.count = RTL8822C_SCAN_SNAPSHOT_MAX_ENTRIES + 1;
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnBadMessageID);
    snapshot.count = 0;
    for (uint32_t i = 0; i < RTL8822C_SCAN_SNAPSHOT_MAX_ENTRIES; i++)
        append(snapshot, "01234567890123456789012345678901", 2, 0x42);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnSuccess);
    const size_t length = strlen(output);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, length + 1) ==
           kIOReturnSuccess);
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, length) == kIOReturnNoSpace);
    snapshot.entries[0].ssidLength = 33;
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnBadMessageID);
    snapshot.entries[0].ssidLength = 32;
    snapshot.entries[0].reserved = 1;
    assert(RTWClientFormatScanSnapshotJSON(&snapshot, output, sizeof(output)) ==
           kIOReturnBadMessageID);
}

static void validateLegacySecurity() {
    for (unsigned mode = 0; mode <= 255; mode++) {
        for (uint8_t secure = 0; secure <= 1; secure++) {
            for (uint8_t rsn = 0; rsn <= 1; rsn++) {
                const uint8_t legacy = RTL8822CScanSecurityForSnapshot(
                    static_cast<uint8_t>(mode), secure, rsn, 2);
                const uint8_t current = RTL8822CScanSecurityForSnapshot(
                    static_cast<uint8_t>(mode), secure, rsn, 3);
                assert(legacy <= kRTL8822CScanSecurityWpa2);
                assert(current <= kRTL8822CScanSecurityUnsupported);
                assert((legacy == 0) == (mode == 0 && !secure));
                assert((current == 0) == (mode == 0 && !secure));
                if (mode == 1 || mode == 2) assert(legacy == mode && current == mode);
                if (current == kRTL8822CScanSecurityUnsupported)
                    assert(legacy == (rsn ? 2 : 1));
            }
        }
    }
}

int main() {
    validateFormatter();
    validateLegacySecurity();
    const uint8_t secure = kRTL8822CScanEntrySecure;
    const uint8_t connectable = kRTL8822CScanEntryConnectable;
    auto snapshot = emptySnapshot(RTL8822C_SCAN_SNAPSHOT_VERSION);
    append(snapshot, "Open", 0, connectable);
    append(snapshot, "WPA2", 2, secure | connectable);
    append(snapshot, "Unsupported RSN", 3, secure);
    append(snapshot, "Privacy only", 3, secure);
    append(snapshot, "Unknown", 255, 0);
    append(snapshot, "Inconsistent", 0, secure);
    append(snapshot, "Blocked", 2, secure);
    append(snapshot, "DFS allowed", 2, secure | connectable | kRTL8822CScanEntryDfsRequired, 100);
    append(snapshot, "Passive VHT80", 2, secure | connectable | kRTL8822CScanEntryDfsRequired |
           kRTL8822CScanEntryHt | kRTL8822CScanEntryVht | kRTL8822CScanEntryWmm, 52);
    snapshot.entries[snapshot.count - 1].centerChannel = 58;
    snapshot.entries[snapshot.count - 1].bandwidth = 80;
    append(snapshot, "DFS", 2, secure | kRTL8822CScanEntryDfsRequired, 52);
    append(snapshot, "", 2, secure | connectable | kRTL8822CScanEntryHidden);
    append(snapshot, "", 2, secure | connectable | kRTL8822CScanEntryHidden);
    append(snapshot, "WPA", 1, secure);
    append(snapshot, "Receive only", 0, 0, 13);
    append(snapshot, "Quote\" and \\ slash", 0, connectable);
    const auto source = snapshot;
    for (uint32_t version = 2; version <= 3; version++) {
        snapshot = source;
        snapshot.version = version;
        for (uint32_t index = 0; index < snapshot.count; index++) {
            auto& entry = snapshot.entries[index];
            entry.securityMode = RTL8822CScanSecurityForSnapshot(
                entry.securityMode, entry.flags & secure,
                index == 1 || index == 2, version);
            if (entry.securityMode != 0) entry.flags |= secure;
        }
        emit(snapshot);
    }
    // The Swift boundary must fail closed even for inconsistent future input.
    snapshot = emptySnapshot(RTL8822C_SCAN_SNAPSHOT_VERSION);
    append(snapshot, "Unknown clear", 255, connectable);
    append(snapshot, "Unknown secure", 255, secure | connectable);
    append(snapshot, "Unsupported clear", 3, connectable);
    append(snapshot, "Inconsistent open", 0, secure | connectable);
    emit(snapshot);
    return 0;
}
