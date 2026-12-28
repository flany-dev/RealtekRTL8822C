// SPDX-License-Identifier: BSD-3-Clause

import Foundation

struct ScanSnapshot: Decodable {
    let version: UInt32
    let generation: UInt32
    let entries: [ScanSnapshotEntry]
}

struct ScanSnapshotEntry: Decodable {
    let bssid: String
    let ssidHex: String
    let hidden: Bool
    let security: UInt8
    let channel: Int
    let centerChannel: Int
    let bandwidth: Int
    let rssi: Int
    let flags: UInt8
    let ageMs: UInt32

    var ssid: String {
        var bytes: [UInt8] = []
        var index = ssidHex.startIndex
        while index < ssidHex.endIndex {
            let next = ssidHex.index(index, offsetBy: 2,
                                     limitedBy: ssidHex.endIndex) ??
                       ssidHex.endIndex
            guard next > index,
                  let byte = UInt8(ssidHex[index..<next], radix: 16) else {
                return ""
            }
            bytes.append(byte)
            index = next
        }
        return String(decoding: bytes, as: UTF8.self)
    }
}

struct WirelessNetwork: Equatable {
    let ssid: String
    let securityName: String
    let channel: Int
    let centerChannel: Int
    let bandwidth: Int
    let rssi: Int
    let bssid: String
    let hidden: Bool
    let ageMs: UInt32
    let flags: UInt8
    let snapshotVersion: UInt32

    var hasUnsupportedSecurity: Bool {
        securityName == "Unsupported security" || securityName == "WPA"
    }
    var isSecure: Bool { securityName != "Open" }
    var requiresDfs: Bool {
        (flags & (1 << 7)) != 0 || (channel >= 52 && channel <= 144)
    }
    var isChannelAvailable: Bool {
        if channel == 0 { return true }
        if snapshotVersion >= 3 { return (flags & (1 << 6)) != 0 }
        return (channel >= 1 && channel <= 11) ||
            [36, 40, 44, 48, 149, 153, 157, 161, 165].contains(channel)
    }
    var isConnectable: Bool {
        if hasUnsupportedSecurity || !isChannelAvailable || (snapshotVersion < 3 && requiresDfs) {
            return false
        }
        // v3's flag includes security policy. Older snapshots only described
        // the channel and may predate the flag entirely.
        return snapshotVersion < 3 || (flags & (1 << 6)) != 0
    }
    func visibleInMenu(showUnavailable: Bool) -> Bool {
        showUnavailable || (!hidden && isConnectable)
    }

    var displayName: String {
        if !hidden { return ssid }
        let suffix = bssid.split(separator: ":").suffix(2).joined(separator: ":")
        return suffix.isEmpty ? "Hidden Network" : "Hidden Network (\(suffix))"
    }
}

func buildWirelessNetworks(from snapshot: ScanSnapshot) -> [WirelessNetwork] {
    let networks = snapshot.entries.map { entry in
        let securityName: String
        switch entry.security {
        case 0:
            securityName = (entry.flags & (1 << 1)) != 0 ?
                "Unsupported security" : "Open"
        case 1: securityName = "WPA"
        case 2: securityName = "WPA2"
        default: securityName = "Unsupported security"
        }
        return WirelessNetwork(
            ssid: entry.ssid,
            securityName: securityName,
            channel: entry.channel,
            centerChannel: entry.centerChannel,
            bandwidth: entry.bandwidth,
            rssi: entry.rssi,
            bssid: entry.bssid,
            hidden: entry.hidden,
            ageMs: entry.ageMs,
            flags: entry.flags,
            snapshotVersion: snapshot.version)
    }
    return orderedMenuNetworks(networks)
}

func orderedMenuNetworks(_ networks: [WirelessNetwork]) -> [WirelessNetwork] {
    var seen = Set<String>()
    return networks.sorted {
        if $0.rssi != $1.rssi { return $0.rssi > $1.rssi }
        let nameOrder = $0.displayName.localizedCaseInsensitiveCompare($1.displayName)
        if nameOrder != .orderedSame { return nameOrder == .orderedAscending }
        return $0.bssid < $1.bssid
    }.filter { seen.insert($0.bssid).inserted }
}

func validWpa2Credential(_ value: String) -> Bool {
    let bytes = value.utf8
    guard !bytes.contains(0) else { return false }
    if (8...63).contains(bytes.count) { return true }
    return bytes.count == 64 && bytes.allSatisfy {
        (48...57).contains($0) || (65...70).contains($0) || (97...102).contains($0)
    }
}

func stationAddress(_ text: String) -> [UInt8]? {
    let parts = text.split(separator: ":", omittingEmptySubsequences: false)
    guard parts.count == 6, parts.allSatisfy({ $0.utf8.count == 2 }) else { return nil }
    let bytes = parts.compactMap { UInt8($0, radix: 16) }
    guard bytes.count == 6, bytes[0] & 1 == 0, bytes.contains(where: { $0 != 0 }) else { return nil }
    return bytes
}

// Only command submission is serialized. A worker polling a scan never owns
// the queue, so Cancel and a replacement selection can run immediately.
final class ConnectionRequests: @unchecked Sendable {
    private let queue = DispatchQueue(label: "org.realtekrtl8822c.menu.connection")
    private let lock = NSLock()
    private var generation: UInt64 = 0

    @discardableResult func advance() -> UInt64 {
        lock.lock()
        defer { lock.unlock() }
        generation &+= 1
        return generation
    }

    func snapshot() -> UInt64 {
        lock.lock()
        defer { lock.unlock() }
        return generation
    }

    func current(_ token: UInt64) -> Bool { snapshot() == token }

    func submit(_ token: UInt64, _ command: () -> Int32) -> Int32? {
        queue.sync { current(token) ? command() : nil }
    }
}

func wakeConnectionMessage(_ wake: String) -> String? {
    switch wake {
    case "checking": return "Looking for the previous network…"
    case "waiting-for-channel": return "Waiting for the access point on its new channel…"
    case "waiting-for-full-wake": return "Waiting for macOS to finish waking…"
    case "waiting-for-interface": return "Waiting for the Wi-Fi interface…"
    default: return nil
    }
}

func pendingConnection(result: String, status: String, wake: String) -> Bool {
    if wakeConnectionMessage(wake) != nil { return true }
    if result == "pending" { return true }
    if result == "success" || result == "cancelled" || result == "failure" { return false }
    return status == "Connecting" || status == "WPAHandshake"
}
