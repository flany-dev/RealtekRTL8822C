// SPDX-License-Identifier: BSD-3-Clause

import Foundation

@main
struct MenuScanModelTest {
    static func main() throws {
        precondition(validWpa2Credential(String(repeating: "aF", count: 32)))
        precondition(!validWpa2Credential(String(repeating: "GG", count: 32)))
        precondition(validWpa2Credential("abcd1234"))
        precondition(!validWpa2Credential("short"))
        let requests = ConnectionRequests()
        let first = requests.advance()
        precondition(requests.submit(first) { 42 } == 42)
        let cancel = requests.advance()
        precondition(requests.submit(first) { fatalError("late connect") } == nil)
        let replacement = requests.advance()
        precondition(requests.submit(cancel) { fatalError("late cancel") } == nil)
        precondition(requests.submit(replacement) { 12 } == 12)
        // Hold a real submission in the serial queue. Invalidation must be
        // independent of that queue and prevent an old worker resubmitting.
        let entered = DispatchSemaphore(value: 0)
        let release = DispatchSemaphore(value: 0)
        let done = DispatchGroup()
        DispatchQueue.global().async(group: done) {
            let sent = requests.submit(replacement) {
                entered.signal()
                precondition(release.wait(timeout: .now() + 5) == .success)
                return 23
            }
            precondition(sent == 23)
            precondition(requests.submit(replacement) { fatalError("stale retry") } == nil)
        }
        precondition(entered.wait(timeout: .now() + 5) == .success)
        let newToken = requests.advance()
        DispatchQueue.global().async(group: done) {
            precondition(requests.submit(newToken) { 24 } == 24)
        }
        release.signal()
        precondition(done.wait(timeout: .now() + 5) == .success)
        precondition(pendingConnection(result: "success", status: "Idle", wake: "waiting-for-channel"))
        precondition(!pendingConnection(result: "failure", status: "Connecting", wake: "idle"))
        precondition(!pendingConnection(result: "cancelled", status: "WPAHandshake", wake: "idle"))
        for wake in ["waiting-for-full-wake", "waiting-for-interface"] {
            precondition(pendingConnection(result: "success", status: "Idle", wake: wake))
            precondition(wakeConnectionMessage(wake) != nil)
        }
        precondition(!pendingConnection(result: "success", status: "Idle", wake: "saved"))
        precondition(pendingConnection(result: "success", status: "Scanning", wake: "checking"))
        precondition(pendingConnection(result: "pending", status: "Idle", wake: "idle"))
        precondition(pendingConnection(result: "none", status: "WPAHandshake", wake: "idle"))
        let address = ["02","00","00","00","00","01"].joined(separator: ":")
        precondition(stationAddress(address) == [2,0,0,0,0,1])
        precondition(stationAddress("ff" + address.dropFirst(2)) == nil)
        precondition(stationAddress(String(address.dropFirst())) == nil)
        precondition(CommandLine.arguments.count == 2)
        let fixture = Process()
        fixture.executableURL = URL(fileURLWithPath: CommandLine.arguments[1])
        let pipe = Pipe()
        fixture.standardOutput = pipe
        try fixture.run()
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        fixture.waitUntilExit()
        precondition(fixture.terminationStatus == 0)
        let snapshots = try data.split(separator: 10).map {
            try JSONDecoder().decode(ScanSnapshot.self, from: Data($0))
        }
        precondition(snapshots.count == 3)
        precondition(snapshots[0].version == 2 && snapshots[1].version == 3)
        for snapshot in snapshots.prefix(2) {
            precondition(snapshot.generation == 42)
            let networks = buildWirelessNetworks(from: snapshot)
            precondition(networks.count == 15)
            func network(_ ssid: String) -> WirelessNetwork {
                return networks.first { $0.ssid == ssid }!
            }
            precondition(!network("Open").isSecure && network("Open").isConnectable)
            precondition(network("WPA2").isSecure && network("WPA2").isConnectable)
            precondition(network("WPA2").securityName == "WPA2")
            for name in ["Unsupported RSN", "Privacy only", "Unknown", "Inconsistent"] {
                precondition(network(name).isSecure)
                if snapshot.version == 3 {
                    precondition(network(name).hasUnsupportedSecurity)
                    precondition(!network(name).isConnectable)
                }
            }
            precondition(network("Blocked").isConnectable == (snapshot.version == 2))
            precondition(network("DFS allowed").isConnectable == (snapshot.version == 3))
            let passive = network("Passive VHT80")
            precondition(passive.channel == 52 && passive.centerChannel == 58 && passive.bandwidth == 80)
            precondition(passive.flags == 0xfa && passive.requiresDfs && !passive.hidden)
            precondition(passive.isConnectable == (snapshot.version == 3))
            precondition(!network("DFS").isConnectable && network("DFS").requiresDfs)
            precondition(!network("WPA").isConnectable && network("WPA").isSecure)
            precondition(!network("Receive only").isConnectable)
            precondition(!network("Receive only").isChannelAvailable)
            precondition(network("Quote\" and \\ slash").isConnectable)
            precondition(networks.allSatisfy { $0.visibleInMenu(showUnavailable: true) })
            let selectable = networks.filter { $0.visibleInMenu(showUnavailable: false) }.map(\.ssid)
            precondition(selectable.contains("Open") && selectable.contains("WPA2"))
            precondition(selectable.contains("Passive VHT80") == (snapshot.version == 3))
            precondition(!selectable.contains("DFS") && !selectable.contains("Receive only"))
            precondition(!selectable.contains("WPA") && !selectable.contains(""))
            if snapshot.version == 3 { precondition(!selectable.contains("Unsupported RSN")) }
            let hidden = networks.filter { $0.hidden }
            precondition(hidden.count == 2)
            precondition(hidden[0].bssid != hidden[1].bssid)
            precondition(hidden[0].displayName != hidden[1].displayName)
            precondition(hidden.allSatisfy { $0.isSecure && $0.isConnectable })
            precondition(networks.allSatisfy { $0.ageMs == 1234 && $0.rssi == -50 })
            precondition(orderedMenuNetworks([passive] + networks) == networks)
            func observed(_ name: String, rssi: Int) -> WirelessNetwork {
                let entry = network(name)
                return WirelessNetwork(ssid: entry.ssid, securityName: entry.securityName,
                    channel: entry.channel, centerChannel: entry.centerChannel,
                    bandwidth: entry.bandwidth, rssi: rssi, bssid: entry.bssid,
                    hidden: entry.hidden, ageMs: 0, flags: entry.flags,
                    snapshotVersion: entry.snapshotVersion)
            }
            let first = observed("Open", rssi: -40)
            let last = observed("WPA2", rssi: -75)
            let newcomer = observed("Passive VHT80", rssi: -57)
            precondition(orderedMenuNetworks([first, last, newcomer]) == [first, newcomer, last])
            let stronger = observed("Passive VHT80", rssi: -35)
            precondition(orderedMenuNetworks([first, newcomer, last, stronger]) == [stronger, first, last])
            precondition(orderedMenuNetworks([last, first]) == [first, last])
        }
        // The old app treats only values 1 and 2 as secured.
        precondition(snapshots[0].entries.allSatisfy { $0.security <= 2 })
        precondition(snapshots[0].entries.first { $0.ssid == "Unsupported RSN" }?.security == 2)
        precondition(snapshots[0].entries.first { $0.ssid == "Privacy only" }?.security == 1)
        precondition(buildWirelessNetworks(from: snapshots[2]).allSatisfy {
            $0.isSecure && $0.hasUnsupportedSecurity && !$0.isConnectable
        })
        print("Scan security: production snapshot/bridge/Swift compatibility checks passed")
    }
}
