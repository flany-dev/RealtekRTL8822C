// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 RealtekRTL8822C contributors.

import AppKit
import Foundation
import QuartzCore
import Security
import ServiceManagement
import UserNotifications

@_silgen_name("RTWClientSendCommand")
private func RTWClientSendCommand(_ command: UInt32,
                                  _ ssid: UnsafePointer<CChar>?,
                                  _ password: UnsafePointer<CChar>?,
                                  _ enabled: UInt32) -> Int32

@_silgen_name("RTWClientConnectBss")
private func RTWClientConnectBss(_ ssid: UnsafePointer<CChar>,
                                 _ password: UnsafePointer<CChar>,
                                 _ bssid: UnsafePointer<UInt8>?) -> Int32

@_silgen_name("RTWClientSendSystemRegion")
private func RTWClientSendSystemRegion(_ alpha2: UnsafePointer<CChar>) -> Int32

@_silgen_name("RTWClientCopyProperty")
private func RTWClientCopyProperty(_ key: UnsafePointer<CChar>,
                                   _ output: UnsafeMutablePointer<CChar>,
                                   _ capacity: Int) -> Int32

@_silgen_name("RTWClientCopyReport")
private func RTWClientCopyReport(_ output: UnsafeMutablePointer<CChar>,
                                 _ capacity: Int,
                                 _ includeDebug: UInt32) -> Int32

@_silgen_name("RTWClientCopyScanSnapshotJSON")
private func RTWClientCopyScanSnapshotJSON(
    _ output: UnsafeMutablePointer<CChar>, _ capacity: Int) -> Int32

@_silgen_name("RTWClientGetAvailability")
private func RTWClientGetAvailability() -> UInt32

private enum DriverCommand: UInt32 {
    case updateStatus = 1
    case scan = 2
    case connect = 3
    case disconnect = 4
    case setInterfaceEnabled = 5
    case directedScan = 6
    case passiveScan = 8
    case cancelConnection = 7
}

private let ioSuccess: Int32 = 0
private let ioError = Int32(bitPattern: 0xe00002bc)
private let ioBusy = Int32(bitPattern: 0xe00002d5)
private let ioTimeout = Int32(bitPattern: 0xe00002d6)
private let ioAborted = Int32(bitPattern: 0xe00002eb)
private let ioNotReady = Int32(bitPattern: 0xe00002d8)
private let ioUnsupported = Int32(bitPattern: 0xe00002c7)
private let projectReleasesURL = URL(string: "https://github.com/flany-dev/RealtekRTL8822C/releases")!

private enum DriverAvailability: UInt32 {
    case unsupportedHardware = 0
    case kextNotLoaded = 1
    case ready = 2
    case initializationFailed = 3
}

private func ioReturnDescription(_ value: Int32) -> String {
    let code = String(format: "0x%08x", UInt32(bitPattern: value))
    switch UInt32(bitPattern: value) {
        case 0xe00002bc: return "General driver error (\(code))"
        case 0xe00002c0: return "Driver service not found (\(code))"
        case 0xe00002c1: return "Operation is not permitted (\(code))"
        case 0xe00002c2: return "Invalid command or parameter (\(code))"
        case 0xe00002c7: return "Operation is unsupported (\(code))"
        case 0xe00002ca: return "Wi-Fi hardware I/O error (\(code))"
        case 0xe00002d5: return "Another Wi-Fi operation is active (\(code))"
        case 0xe00002d6: return "Operation timed out (\(code))"
        case 0xe00002d7: return "Wi-Fi hardware is offline (\(code))"
        case 0xe00002d8: return "Wi-Fi is not ready (\(code))"
        case 0xe00002eb: return "Operation was cancelled (\(code))"
        default: return code
    }
}

private final class DriverClient: @unchecked Sendable {
    func systemRegion() -> String {
        let code = Locale.autoupdatingCurrent.regionCode?.uppercased() ?? "00"
        let bytes = Array(code.utf8)
        return bytes.count == 2 && bytes.allSatisfy { $0 >= 65 && $0 <= 90 } ? code : "00"
    }

    func synchronizeRegion() -> Int32 {
        let region = systemRegion()
        if property("SystemRegionCode") == region { return ioSuccess }
        let result = region.withCString { RTWClientSendSystemRegion($0) }
        return result == ioUnsupported ? ioSuccess : result
    }

    func connect(_ network: WirelessNetwork, password: String, pinned: Bool) -> Int32 {
        let result = synchronizeRegion()
        guard result == ioSuccess else { return result }
        if !pinned { return send(.connect, ssid: network.ssid, password: password) }
        guard let address = stationAddress(network.bssid) else { return ioError }
        return network.ssid.withCString { name in
            password.withCString { secret in
                address.withUnsafeBufferPointer { RTWClientConnectBss(name, secret, $0.baseAddress) }
            }
        }
    }

    func send(_ command: DriverCommand, ssid: String = "",
              password: String = "", enabled: Bool = false) -> Int32 {
        if command == .scan || command == .directedScan || command == .passiveScan {
            let result = synchronizeRegion()
            guard result == ioSuccess else { return result }
        }
        return ssid.withCString { ssidPointer in
            password.withCString { passwordPointer in
                RTWClientSendCommand(command.rawValue, ssidPointer,
                                     passwordPointer, enabled ? 1 : 0)
            }
        }
    }

    func property(_ key: String, capacity: Int = 65536) -> String? {
        var buffer = [CChar](repeating: 0, count: capacity)
        let result = key.withCString {
            RTWClientCopyProperty($0, &buffer, buffer.count)
        }
        guard result == ioSuccess else { return nil }
        return String(cString: buffer)
    }

    func report(includeDebug: Bool) -> String {
        let menuVersion = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "unknown"
        var buffer = [CChar](repeating: 0, count: 512 * 1024)
        let result = RTWClientCopyReport(&buffer, buffer.count,
                                         includeDebug ? 1 : 0)
        guard result == ioSuccess else {
            return "Unable to read driver report (\(ioReturnDescription(result)))."
        }
        return "MenuAppVersion: \(menuVersion)\n" + String(cString: buffer)
    }

    func scanSnapshot() -> ScanSnapshot? {
        var buffer = [CChar](repeating: 0, count: 64 * 1024)
        let result = RTWClientCopyScanSnapshotJSON(&buffer, buffer.count)
        guard result == ioSuccess else { return nil }
        let length = buffer.firstIndex(of: 0) ?? buffer.count
        let data = Data(buffer[0..<length].map { UInt8(bitPattern: $0) })
        return try? JSONDecoder().decode(ScanSnapshot.self, from: data)
    }
}

private enum KeychainStore {
    private static let service = "org.realtekrtl8822c.app.Menu.wpa2"

    static func password(for ssid: String) -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: ssid,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne
        ]
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess,
              let data = item as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    static func save(password: String, for ssid: String) {
        let base: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: ssid
        ]
        let attributes: [String: Any] = [
            kSecValueData as String: Data(password.utf8)
        ]
        let status = SecItemUpdate(base as CFDictionary,
                                   attributes as CFDictionary)
        if status == errSecItemNotFound {
            var item = base
            item[kSecValueData as String] = Data(password.utf8)
            SecItemAdd(item as CFDictionary, nil)
        }
    }

    static func removePassword(for ssid: String) {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: ssid
        ]
        SecItemDelete(query as CFDictionary)
    }
}

private final class NetworkButton: NSButton {
    var network: WirelessNetwork

    init(_ network: WirelessNetwork) {
        self.network = network
        super.init(frame: .zero)
    }

    required init?(coder: NSCoder) { nil }
}

private final class FlippedMenuView: NSView {
    override var isFlipped: Bool { true }
}

private struct NetworkListLayout {
    let rows: FlippedMenuView
    let emptyLabel: NSTextField
    let innerScroll: NSScrollView?
    let height: NSLayoutConstraint
    let panel: NSStackView
    let panelDocument: FlippedMenuView
    let fixedHeight: CGFloat
}

private enum WiFiStatusGlyph {
    static func image(level: Int) -> NSImage {
        let clamped = min(max(level, 0), 4)
        let image = NSImage(size: NSSize(width: 19, height: 19), flipped: false) {
            _ in
            func alpha(_ segment: Int) -> CGFloat {
                segment <= clamped ? 1.0 : 0.20
            }

            let center = NSPoint(x: 9.5, y: 5.35)
            for (segment, radius) in [CGFloat(3.6), 6.3, 9.0].enumerated() {
                NSColor.black.withAlphaComponent(alpha(segment + 2)).setStroke()
                let path = NSBezierPath()
                path.lineWidth = 1.85
                path.lineCapStyle = .round
                path.appendArc(withCenter: center, radius: radius,
                               startAngle: 36, endAngle: 144)
                path.stroke()
            }

            NSColor.black.withAlphaComponent(alpha(1)).setFill()
            NSBezierPath(ovalIn: NSRect(x: 7.9, y: 3.75,
                                       width: 3.2, height: 3.2)).fill()
            return true
        }
        image.isTemplate = true
        return image
    }

    static func level(for rssi: Int?) -> Int {
        guard let rssi else { return 4 }
        if rssi >= -50 { return 4 }
        if rssi >= -67 { return 3 }
        if rssi >= -80 { return 2 }
        return 1
    }
}

@MainActor
private final class ReportWindowController: NSWindowController {
    private let textView = NSTextView()
    private let client: DriverClient
    private let includeDebug: Bool
    private let refreshDriver: Bool
    private let refreshButton = NSButton()
    private var reportGeneration: UInt64 = 0

    init(client: DriverClient, title: String, includeDebug: Bool,
         refreshDriver: Bool) {
        self.client = client
        self.includeDebug = includeDebug
        self.refreshDriver = refreshDriver
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 820, height: 600),
            styleMask: [.titled, .closable, .resizable, .miniaturizable, .fullSizeContentView],
            backing: .buffered, defer: false)
        window.title = title
        window.contentMinSize = NSSize(width: 420, height: 240)
        window.center()
        super.init(window: window)
        buildContent()
    }

    required init?(coder: NSCoder) { nil }

    private func buildContent() {
        guard let window else { return }
        let content = MenuWindowStyle.installMaterial(in: window)
        let top = (window.contentLayoutGuide as? NSLayoutGuide)?.topAnchor ?? content.topAnchor
        let scrollView = NSScrollView()
        scrollView.translatesAutoresizingMaskIntoConstraints = false
        scrollView.drawsBackground = false
        scrollView.hasVerticalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.scrollerStyle = .overlay
        textView.isEditable = false
        textView.isSelectable = true
        textView.isRichText = false
        textView.drawsBackground = false
        textView.textColor = .labelColor
        textView.font = NSFont.monospacedSystemFont(ofSize: 11,
                                                    weight: .regular)
        textView.isVerticallyResizable = true
        textView.textContainer?.widthTracksTextView = true
        textView.textContainerInset = NSSize(width: 2, height: 6)
        textView.autoresizingMask = [.width]
        scrollView.documentView = textView

        refreshButton.title = "Refresh"
        refreshButton.target = self
        refreshButton.action = #selector(refresh)
        let copyButton = NSButton(title: "Copy", target: self,
                                  action: #selector(copyReport))
        refreshButton.image = MenuWindowStyle.symbol("arrow.clockwise", label: "Refresh")
        copyButton.image = MenuWindowStyle.symbol("doc.on.doc", label: "Copy")
        for button in [refreshButton, copyButton] {
            button.bezelStyle = .recessed
            button.showsBorderOnlyWhileMouseInside = true
            button.imagePosition = .imageLeft
        }
        let controls = NSStackView(views: [refreshButton, copyButton])
        controls.orientation = .horizontal
        controls.spacing = 8
        controls.translatesAutoresizingMaskIntoConstraints = false

        content.addSubview(scrollView)
        content.addSubview(controls)
        NSLayoutConstraint.activate([
            controls.topAnchor.constraint(equalTo: top,
                                           constant: 12),
            controls.trailingAnchor.constraint(equalTo: content.trailingAnchor,
                                                constant: -12),
            scrollView.topAnchor.constraint(equalTo: controls.bottomAnchor,
                                             constant: 8),
            scrollView.leadingAnchor.constraint(equalTo: content.leadingAnchor,
                                                 constant: 12),
            scrollView.trailingAnchor.constraint(equalTo: content.trailingAnchor,
                                                  constant: -12),
            scrollView.bottomAnchor.constraint(equalTo: content.bottomAnchor,
                                                constant: -12)
        ])
    }

    override func showWindow(_ sender: Any?) {
        super.showWindow(sender)
        // Preserve the pre-refresh evidence even if the work loop is busy.
        loadReport(updateDriver: false)
    }

    @objc private func refresh() {
        guard refreshButton.isEnabled else { return }
        loadReport(updateDriver: refreshDriver)
    }

    private func loadReport(updateDriver: Bool) {
        reportGeneration &+= 1
        let generation = reportGeneration
        refreshButton.isEnabled = false
        DispatchQueue.global(qos: .userInitiated).async { [weak self, client, includeDebug] in
            if updateDriver { _ = client.send(.updateStatus) }
            let report = client.report(includeDebug: includeDebug)
            DispatchQueue.main.async { [weak self] in
                guard let self, generation == self.reportGeneration else { return }
                self.refreshButton.isEnabled = true
                if self.window?.isVisible == true { self.textView.string = report }
            }
        }
    }

    @objc private func copyReport() {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(textView.string, forType: .string)
    }
}

@MainActor
private final class AppDelegate: NSObject, NSApplicationDelegate, NSPopoverDelegate,
                                 UNUserNotificationCenterDelegate {
    private let client = DriverClient()
    private let statusItem = NSStatusBar.system.statusItem(
        withLength: NSStatusItem.squareLength)
    private let popover = NSPopover()
    private let menuController = NSViewController()
    private var networkScrollView: NSScrollView?
    private var networkListLayout: NetworkListLayout?
    private var networkRows: [NetworkButton] = []
    private var networkRowsAnimating = false
    private var networkRowsUpdatePending = false
    private var passwordSettingsButton: NSButton?
    private var scanButton: NSButton?
    private var scanIndicator: NSProgressIndicator?
    private var joinNetworkButton: NSButton?
    private var menuStatusLabel: NSTextField?
    private var scanSnapshotTimer: Timer?
    private var networks: [WirelessNetwork] = []
    private var showUnavailableNetworks =
        UserDefaults.standard.object(forKey: "ShowUnavailableNetworks") as? Bool ?? true
    private var scanGeneration: UInt32 = 0
    private var scanSnapshotInitialized = false
    private var scanSnapshotLoadGeneration: UInt64 = 0
    private var scanSnapshotLoadPending = false
    private var scanOperationGeneration: UInt64 = 0
    private let requests = ConnectionRequests()
    private var interfaceOperationGeneration: UInt64 = 0
    private var interfaceOperationPending = false
    private var connectedSSID = ""
    private var connectedBSSID = ""
    private var wifiEnabled = true
    private var scanRunning = false
    private var statusMessage = "Loading…"
    private var connectionPending = false
    private var localConnectionOperationInFlight = false
    private var signalStrength: Int?
    private var sessionCredentials: [String: String] = [:]
    private var pendingPasswordReplacements: [String: String] = [:]
    private var statusTimer: Timer?
    private var nextPassiveScanAt: TimeInterval = 0
    private var passiveScanSupported = false
    private var driverAvailability: DriverAvailability = .unsupportedHardware
    private var syncingRegion = false
    private var debugDriver = false
    private var failedDebugDriver = false
    private var linkStateInitialized = false
    private var previousWiFiStatus = ""
    private var previousConnectedSSID = ""
    private var localDisconnectRequested = false
    private var lastNotificationKey = ""
    private var lastLinkEventGeneration: UInt32?
    private var notificationAuthorizationResolved = false
    private var notificationAuthorizationGranted = false
    private var pendingNotification: (key: String, title: String, body: String)?
    private var notificationKeysInFlight: Set<String> = []
    private var notificationDeliveryError: String?
    private var debugWindow: ReportWindowController?
    private var failInfoWindow: ReportWindowController?

    func applicationDidFinishLaunching(_ notification: Notification) {
        _ = notification
        NSWorkspace.shared.notificationCenter.addObserver(self, selector: #selector(prepareForSleep),
            name: NSWorkspace.willSleepNotification, object: nil)
        NSWorkspace.shared.notificationCenter.addObserver(self, selector: #selector(refreshAfterWake),
            name: NSWorkspace.didWakeNotification, object: nil)
        menuController.view = NSView(frame: .zero)
        popover.contentViewController = menuController
        popover.behavior = .transient
        popover.delegate = self
        statusItem.button?.target = self
        statusItem.button?.action = #selector(toggleMenu)
        statusItem.button?.image = WiFiStatusGlyph.image(level: 0)
        UNUserNotificationCenter.current().delegate = self
        UNUserNotificationCenter.current().requestAuthorization(
            options: [.alert, .sound]) { [weak self] granted, _ in
            DispatchQueue.main.async {
                guard let self else { return }
                self.notificationAuthorizationResolved = true
                self.notificationAuthorizationGranted = granted
                self.notificationDeliveryError = nil
                if granted, let pending = self.pendingNotification {
                    self.pendingNotification = nil
                    self.postNotification(key: pending.key,
                                          title: pending.title,
                                          body: pending.body)
                } else if !granted {
                    self.pendingNotification = nil
                }
                self.rebuildMenu()
            }
        }
        refreshStatus()
        statusTimer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) {
            [weak self] _ in
            Task { @MainActor [weak self] in self?.refreshStatus() }
        }
    }

    func applicationWillTerminate(_ notification: Notification) {
        _ = notification
        NSWorkspace.shared.notificationCenter.removeObserver(self)
        statusTimer?.invalidate()
        scanSnapshotTimer?.invalidate()
    }

    func applicationDidChangeScreenParameters(_ notification: Notification) {
        rebuildMenu()
    }

    @objc private func prepareForSleep(_ notification: Notification) {
        popover.close()
        requests.advance()
        localConnectionOperationInFlight = false
        connectionPending = false
        interfaceOperationGeneration &+= 1
        interfaceOperationPending = false
        scanOperationGeneration &+= 1
        scanRunning = false
        scanSnapshotLoadGeneration &+= 1
        scanSnapshotLoadPending = false
    }

    @objc private func refreshAfterWake(_ notification: Notification) {
        refreshStatus()
        rebuildMenu()
    }

    @objc private func toggleMenu() {
        if popover.isShown {
            popover.performClose(nil)
            return
        }
        guard let button = statusItem.button else { return }
        refreshStatus()
        rebuildMenu(opening: true)
        popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
    }

    func popoverDidShow(_ notification: Notification) {
        scanSnapshotTimer?.invalidate()
        let timer = Timer(timeInterval: 0.25, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self, self.popover.isShown else { return }
                self.requestScanSnapshot()
                self.refreshNetworksIfDue()
            }
        }
        scanSnapshotTimer = timer
        RunLoop.main.add(timer, forMode: .common)
        requestScanSnapshot()
        refreshNetworksIfDue()
    }

    func popoverDidClose(_ notification: Notification) {
        scanSnapshotTimer?.invalidate()
        scanSnapshotTimer = nil
    }

    private func refreshStatus() {
        let previousAvailability = driverAvailability
        driverAvailability = DriverAvailability(rawValue: RTWClientGetAvailability()) ??
            .unsupportedHardware
        if driverAvailability != previousAvailability {
            passiveScanSupported = driverAvailability == .ready &&
                client.property("PassiveScanSupported") == "true"
        }
        if driverAvailability == .ready && !syncingRegion &&
            client.property("SystemRegionCode") != client.systemRegion() {
            // A gated region update may wait for resume or radio calibration.
            // Keep all user-client writes off the AppKit thread.
            syncingRegion = true
            performAsync { [client] in client.synchronizeRegion() } completion: { [weak self] _ in
                self?.syncingRegion = false
            }
        }
        let buildConfiguration: String?
        if driverAvailability == .ready {
            buildConfiguration = client.property("BuildConfiguration") ??
                client.property("RTL8822CBuildConfiguration")
        } else {
            buildConfiguration = client.property("RTL8822CBuildConfiguration") ??
                client.property("BuildConfiguration")
        }
        debugDriver = buildConfiguration?.caseInsensitiveCompare("Debug") ==
            .orderedSame
        failedDebugDriver = driverAvailability == .initializationFailed && debugDriver
        guard driverAvailability == .ready else {
            requests.advance()
            wifiEnabled = false
            connectedSSID = ""
            connectedBSSID = ""
            networks.removeAll(keepingCapacity: true)
            scanSnapshotInitialized = false
            scanSnapshotLoadGeneration &+= 1
            scanSnapshotLoadPending = false
            connectionPending = false
            localConnectionOperationInFlight = false
            switch driverAvailability {
            case .initializationFailed:
                let stage = client.property("RTL8822CStartStage") ?? "unknown stage"
                let failure = client.property("RTL8822CStartFailure") ??
                    "unspecified hardware initialization error"
                statusMessage = "RTL8822C initialization failed at \(stage): \(failure)"
            case .kextNotLoaded:
                statusMessage = "RTL8822C kext is not loaded"
            default:
                statusMessage = "RTL8822C hardware is not supported or was not detected"
            }
            statusItem.button?.image = NSImage(
                systemSymbolName: "wifi.exclamationmark",
                accessibilityDescription: statusMessage)
            statusItem.button?.image?.isTemplate = true
            statusItem.button?.toolTip = statusMessage
            if driverAvailability != previousAvailability { rebuildMenu() }
            return
        }
        let previousWifiEnabled = wifiEnabled
        let state = client.property("InterfaceState") ?? "Unavailable"
        let explicit = client.property("InterfaceUserEnabled")
        wifiEnabled = explicit.map { $0 == "true" } ?? (state != "Disabled")
        let previousConnectedSSID = connectedSSID
        let previousConnectedBSSID = connectedBSSID
        let previousConnectionPending = connectionPending
        connectedSSID = client.property("ConnectedSSID") ?? ""
        connectedBSSID = client.property("ConnectedBSSID") ?? ""
        let wifiStatus = client.property("WiFiStatus") ?? "Unavailable"
        let connectionResult = client.property("ConnectionResult") ?? "none"
        let connectionPhase = client.property("ConnectionPhase") ?? "idle"
        let wake = client.property("WakeReconnectState") ?? "idle"
        connectionPending = wifiEnabled && (localConnectionOperationInFlight ||
            pendingConnection(result: connectionResult, status: wifiStatus, wake: wake))
        if driverAvailability != previousAvailability ||
            connectedSSID != previousConnectedSSID || connectedBSSID != previousConnectedBSSID ||
            connectionPending != previousConnectionPending || wifiEnabled != previousWifiEnabled {
            DispatchQueue.main.async { [weak self] in self?.rebuildMenu() }
        }
        signalStrength = client.property("SignalStrength").flatMap(Int.init)
        statusMessage = connectionPending ?
            (wakeConnectionMessage(wake) ?? connectionPhaseDescription(connectionPhase)) :
            (client.property("DriverStatus") ?? wifiStatus)
        if let generationText = client.property("LinkEventGeneration"),
           let generation = UInt32(generationText) {
            handleLinkEvent(generation: generation,
                            type: client.property("LinkEventType") ?? "unknown",
                            ssid: client.property("LinkEventSSID") ?? "",
                            reason: client.property("LinkEventReason") ?? "unknown")
        } else {
            if lastLinkEventGeneration == nil { lastLinkEventGeneration = 0 }
            handleLinkTransition(wifiStatus: wifiStatus, ssid: connectedSSID)
        }
        requestScanSnapshot()

        let label: String
        if !wifiEnabled {
            label = "Wi-Fi Off"
            statusItem.button?.image = NSImage(
                systemSymbolName: "wifi.slash", accessibilityDescription: label)
        } else if connectionPending {
            label = statusMessage
            statusItem.button?.image = WiFiStatusGlyph.image(level: 0)
        } else if wifiStatus == "Connected" && !connectedSSID.isEmpty {
            label = "Connected to \(connectedSSID)"
            statusItem.button?.image = WiFiStatusGlyph.image(
                level: WiFiStatusGlyph.level(for: signalStrength))
        } else if wifiStatus == "Scanning" {
            label = wifiStatus
            statusItem.button?.image = WiFiStatusGlyph.image(level: 0)
        } else {
            label = "Wi-Fi Disconnected"
            statusItem.button?.image = NSImage(
                systemSymbolName: "wifi.exclamationmark",
                accessibilityDescription: label)
        }
        statusItem.button?.image?.isTemplate = true
        statusItem.button?.toolTip = label
    }

    private func requestScanSnapshot() {
        guard driverAvailability == .ready, !scanSnapshotLoadPending else { return }
        let loadGeneration = scanSnapshotLoadGeneration
        let knownGeneration = scanSnapshotInitialized ? scanGeneration : nil
        scanSnapshotLoadPending = true
        DispatchQueue.global(qos: .userInitiated).async { [client] in
            let published = client.property("ScanGeneration", capacity: 16).flatMap(UInt32.init)
            let changed = published.map { $0 != knownGeneration } ?? false
            let snapshot = knownGeneration == nil || changed ? client.scanSnapshot() : nil
            let updatedNetworks = snapshot.map(buildWirelessNetworks(from:))
            DispatchQueue.main.async { [weak self] in
                guard let self,
                      loadGeneration == self.scanSnapshotLoadGeneration else {
                    return
                }
                self.scanSnapshotLoadPending = false
                guard let snapshot, let updatedNetworks else { return }
                self.networks = updatedNetworks
                self.scanGeneration = snapshot.generation
                self.scanSnapshotInitialized = true
                self.updateNetworkRows(animate: true)
            }
        }
    }

    private func rebuildMenu(opening: Bool = false) {
        guard opening || popover.isShown else { return }
        let screen = statusItem.button?.window?.screen ?? NSScreen.main
        let visibleFrame = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 800, height: 600)
        let maxHeight = floor(visibleFrame.height / 2) - 32 // Allow for the popover arrow and margins.
        let width = min(381, visibleFrame.width - 24)
        let rowWidth = width - 20
        let rowHeight: CGFloat = 24
        let scrollOffset = opening ? 0 : networkScrollView?.documentVisibleRect.minY ?? 0
        let hadNetworkList = networkListLayout != nil
        if opening { networkRows.removeAll() }
        networkListLayout = nil
        networkRowsAnimating = false
        networkRowsUpdatePending = false
        passwordSettingsButton = nil
        scanButton = nil
        scanIndicator = nil
        joinNetworkButton = nil
        menuStatusLabel = nil

        let panel = NSStackView()
        panel.orientation = .vertical
        panel.alignment = .leading
        panel.spacing = 2
        panel.edgeInsets = NSEdgeInsets(top: 8, left: 10, bottom: 8, right: 10)
        var rowsHeight: CGFloat = 0
        @discardableResult func add(_ view: NSView, height: CGFloat = rowHeight) -> NSLayoutConstraint {
            panel.addArrangedSubview(view)
            let heightConstraint = view.heightAnchor.constraint(equalToConstant: height)
            NSLayoutConstraint.activate([
                view.widthAnchor.constraint(equalToConstant: rowWidth), heightConstraint
            ])
            rowsHeight += height
            return heightConstraint
        }

        var listContainer: NSView?
        var listHeight: NSLayoutConstraint?
        if driverAvailability == .ready {
            add(wifiHeader(width: rowWidth), height: 32)
            let title: String
            if !wifiEnabled {
                title = "Wi-Fi is off"
            } else if connectionPending {
                title = statusMessage
            } else if !connectedSSID.isEmpty {
                title = "Connected: \(connectedSSID)"
            } else {
                title = statusMessage
            }
            let status = menuLabel(title)
            menuStatusLabel = status
            add(status)

            if wifiEnabled {
                let container = FlippedMenuView()
                listContainer = container
                listHeight = add(container, height: 0)

                let separator = NSBox()
                separator.boxType = .separator
                add(separator, height: 1)
                let join = menuButton("Join Other Network…", action: #selector(joinOtherNetwork))
                joinNetworkButton = join
                updateScanControls()
                add(join)
                if connectionPending {
                    add(menuButton("Cancel Connection", action: #selector(cancelConnection)))
                } else if !connectedSSID.isEmpty {
                    add(menuButton("Disconnect", action: #selector(disconnect)))
                }
            }

            let separator = NSBox()
            separator.boxType = .separator
            add(separator, height: 1)
            if notificationAuthorizationResolved &&
               (!notificationAuthorizationGranted || notificationDeliveryError != nil) {
                let notifications = menuButton(
                    notificationDeliveryError == nil ? "Enable Notifications…" : "Notification Delivery Failed…",
                    action: #selector(openNotificationSettings))
                notifications.toolTip = notificationDeliveryError ??
                    "Enable banners for Realtek RTL8822C Wi-Fi in System Settings."
                add(notifications)
            }
            let launchAtLogin = menuButton("Launch at Login", action: #selector(toggleLaunchAtLogin))
            if #available(macOS 13.0, *) {
                if SMAppService.mainApp.status == .enabled {
                    launchAtLogin.image = NSImage(systemSymbolName: "checkmark",
                                                  accessibilityDescription: "Enabled")
                    launchAtLogin.imagePosition = .imageRight
                    launchAtLogin.setAccessibilityLabel("Launch at Login, enabled")
                }
            } else {
                launchAtLogin.isEnabled = false
                launchAtLogin.toolTip = "Launch at Login requires macOS 13 or newer"
            }
            add(launchAtLogin)
            if debugDriver {
                add(menuButton("Debug Info…", action: #selector(showDebugInfo), key: "d"))
            }
        } else {
            add(menuLabel(statusMessage))
            switch driverAvailability {
            case .initializationFailed:
                add(menuLabel("Compatibility details are available in the driver report."))
                if failedDebugDriver {
                    add(menuButton("Fail Info…", action: #selector(showFailInfo)))
                } else {
                    add(menuButton("Copy Compatibility Report", action: #selector(copyCompatibilityReport)))
                }
            case .kextNotLoaded:
                add(menuLabel("Compatible RTL8822CE hardware was detected."))
            default:
                add(menuLabel("A supported Realtek RTL8822CE (10ec:c822) was not found."))
            }
            add(menuButton("Download RealtekRTL8822C…", action: #selector(openProjectReleases)))
        }
        add(menuButton("Quit Realtek RTL8822C Wi-Fi", action: #selector(quitApplication), key: "q"))

        let fixedHeight = rowsHeight + CGFloat(panel.arrangedSubviews.count - 1) * panel.spacing +
            panel.edgeInsets.top + panel.edgeInsets.bottom
        let hasNetworkList = listContainer != nil
        let visibleRows = networks.lazy.filter {
            $0.visibleInMenu(showUnavailable: self.showUnavailableNetworks)
        }.count
        // Reserve four rows on a cold scan and keep the viewport fixed while
        // the menu is open. AppKit otherwise repositions the popover as it grows.
        let preferredHeight = fixedHeight + (hasNetworkList ? CGFloat(max(visibleRows, 4)) * rowHeight : 0)
        let canKeepHeight = !opening && hadNetworkList && hasNetworkList
        let height = min(maxHeight, canKeepHeight ? popover.contentSize.height : preferredHeight)
        // On very short displays the commands and network rows share one viewport.
        let minimumPanelHeight = fixedHeight + (hasNetworkList ? rowHeight : 0)
        let scrollPanel = height < minimumPanelHeight
        let initialHeight = max(height, minimumPanelHeight)
        let document = FlippedMenuView(frame: NSRect(x: 0, y: 0, width: width, height: initialHeight))
        panel.frame = document.bounds
        document.addSubview(panel)
        networkScrollView = nil
        if let listContainer, let listHeight {
            let rows = FlippedMenuView(frame: NSRect(x: 0, y: 0, width: rowWidth, height: rowHeight))
            let innerScroll: NSScrollView?
            if scrollPanel {
                innerScroll = nil
                listHeight.constant = rowHeight
                listContainer.addSubview(rows)
            } else {
                let viewport = height - fixedHeight
                listHeight.constant = viewport
                let scroll = menuScrollView(rows, width: rowWidth, height: viewport)
                scroll.setAccessibilityLabel("Wi-Fi networks")
                listContainer.addSubview(scroll)
                networkScrollView = scroll
                innerScroll = scroll
            }
            networkListLayout = NetworkListLayout(
                rows: rows, emptyLabel: menuLabel(""), innerScroll: innerScroll,
                height: listHeight, panel: panel, panelDocument: document,
                fixedHeight: fixedHeight)
        } else {
            networkRows.removeAll()
        }

        let content: NSView
        if scrollPanel {
            let scroll = menuScrollView(document, width: width, height: height)
            networkScrollView = scroll
            content = scroll
        } else {
            content = document
        }
        menuController.view.subviews = [content]
        let size = NSSize(width: width, height: height)
        if popover.contentSize != size { popover.contentSize = size }
        if networkListLayout != nil {
            updateNetworkRows(animate: false, scrollOffset: scrollOffset)
        }
    }

    private func updateNetworkRows(animate: Bool, scrollOffset: CGFloat? = nil) {
        guard popover.isShown || scrollOffset != nil, let layout = networkListLayout else { return }
        if networkRowsAnimating {
            networkRowsUpdatePending = true
            return
        }
        let animate = animate && !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        let rowHeight: CGFloat = 24
        let width = layout.rows.frame.width
        let visible = networks.filter { $0.visibleInMenu(showUnavailable: showUnavailableNetworks) }
        var rowsByBssid = Dictionary(uniqueKeysWithValues: networkRows.map { ($0.network.bssid, $0) })
        var additions: [NetworkButton] = []
        networkRows = visible.enumerated().map { index, network in
            let row: NetworkButton
            if let existing = rowsByBssid.removeValue(forKey: network.bssid) {
                row = existing
                row.network = network
            } else {
                row = NetworkButton(network)
                styleMenuButton(row)
                row.target = self
                row.action = #selector(selectNetwork(_:))
                additions.append(row)
                row.frame = NSRect(x: 0, y: CGFloat(index) * rowHeight, width: width, height: rowHeight)
            }
            configureNetworkButton(row)
            if row.superview !== layout.rows { layout.rows.addSubview(row) }
            return row
        }
        let removals = Array(rowsByBssid.values)
        let positions = networkRows.enumerated().map { (index, row) in
            (row, NSRect(x: 0, y: CGFloat(index) * rowHeight, width: width, height: rowHeight))
        }
        let moves = positions.filter { $0.0.frame != $0.1 }
        let fullHeight = CGFloat(max(networkRows.count, 1)) * rowHeight
        updatePasswordSettingsAvailability()

        guard animate && (!additions.isEmpty || !removals.isEmpty || !moves.isEmpty) else {
            for row in removals { row.removeFromSuperview() }
            for (row, frame) in positions {
                row.frame = frame
                row.alphaValue = 1
            }
            resizeNetworkList(layout, fullHeight: fullHeight, scrollOffset: scrollOffset)
            updateEmptyNetworkLabel(layout, rowHeight: rowHeight)
            return
        }

        networkRowsAnimating = true
        for row in additions {
            row.alphaValue = 0
            row.isEnabled = false
        }
        for row in removals { row.isEnabled = false }
        if !networkRows.isEmpty { layout.emptyLabel.removeFromSuperview() }

        func finish() {
            guard networkListLayout?.rows === layout.rows else { return }
            networkRowsAnimating = false
            if networkRowsUpdatePending {
                networkRowsUpdatePending = false
                updateNetworkRows(animate: true)
            }
        }

        func revealAdditions() {
            guard networkListLayout?.rows === layout.rows else { return }
            resizeNetworkList(layout, fullHeight: fullHeight, scrollOffset: scrollOffset)
            updateEmptyNetworkLabel(layout, rowHeight: rowHeight)
            guard !additions.isEmpty else { finish(); return }
            NSAnimationContext.runAnimationGroup { context in
                context.duration = 0.11
                context.timingFunction = CAMediaTimingFunction(name: .easeOut)
                for row in additions { row.animator().alphaValue = 1 }
            } completionHandler: {
                guard self.networkListLayout?.rows === layout.rows else { return }
                for row in additions { self.configureNetworkButton(row) }
                finish()
            }
        }

        func moveRows() {
            guard networkListLayout?.rows === layout.rows else { return }
            if fullHeight > layout.rows.frame.height {
                resizeNetworkList(layout, fullHeight: fullHeight, scrollOffset: scrollOffset)
            }
            guard !moves.isEmpty else { revealAdditions(); return }
            NSAnimationContext.runAnimationGroup { context in
                context.duration = 0.13
                context.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
                for (row, frame) in moves { row.animator().frame = frame }
            } completionHandler: {
                revealAdditions()
            }
        }

        guard !removals.isEmpty else { moveRows(); return }
        NSAnimationContext.runAnimationGroup { context in
            context.duration = 0.09
            context.timingFunction = CAMediaTimingFunction(name: .easeIn)
            for row in removals { row.animator().alphaValue = 0 }
        } completionHandler: {
            for row in removals { row.removeFromSuperview() }
            moveRows()
        }
    }

    private func updateEmptyNetworkLabel(_ layout: NetworkListLayout, rowHeight: CGFloat) {
        if networkRows.isEmpty {
            let emptyText = scanRunning ? "Searching for networks…" :
                (networks.isEmpty ? "No networks found" : "No networks match this filter")
            layout.emptyLabel.stringValue = emptyText
            layout.emptyLabel.toolTip = emptyText
            layout.emptyLabel.frame = NSRect(x: 0, y: 0, width: layout.rows.frame.width, height: rowHeight)
            if layout.emptyLabel.superview == nil { layout.rows.addSubview(layout.emptyLabel) }
        } else {
            layout.emptyLabel.removeFromSuperview()
        }
    }

    private func resizeNetworkList(_ layout: NetworkListLayout, fullHeight: CGFloat,
                                   scrollOffset: CGFloat?) {
        let offset = scrollOffset ?? networkScrollView?.documentVisibleRect.minY ?? 0
        layout.rows.setFrameSize(NSSize(width: layout.rows.frame.width, height: fullHeight))
        if layout.innerScroll == nil {
            layout.height.constant = fullHeight
            layout.panelDocument.setFrameSize(NSSize(width: layout.panelDocument.frame.width,
                                                     height: layout.fixedHeight + fullHeight))
            layout.panel.frame = layout.panelDocument.bounds
        }
        if let scroll = networkScrollView {
            let bottom = max(0, (scroll.documentView?.bounds.height ?? 0) - scroll.contentSize.height)
            scroll.contentView.scroll(to: NSPoint(x: 0, y: min(offset, bottom)))
            scroll.reflectScrolledClipView(scroll.contentView)
        }
    }

    private func menuScrollView(_ document: NSView, width: CGFloat, height: CGFloat) -> NSScrollView {
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: width, height: height))
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.scrollerStyle = .overlay
        scroll.autohidesScrollers = true
        scroll.documentView = document
        return scroll
    }

    private func menuLabel(_ title: String) -> NSTextField {
        let label = NSTextField(labelWithString: title)
        label.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        label.textColor = .secondaryLabelColor
        label.lineBreakMode = .byTruncatingTail
        label.toolTip = title
        return label
    }

    private func styleMenuButton(_ button: NSButton) {
        button.bezelStyle = .recessed
        button.showsBorderOnlyWhileMouseInside = true
        button.alignment = .left
        button.font = .menuFont(ofSize: 0)
        button.cell?.lineBreakMode = .byTruncatingTail
    }

    private func menuButton(_ title: String, action: Selector, key: String = "") -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        styleMenuButton(button)
        button.keyEquivalent = key
        button.keyEquivalentModifierMask = .command
        return button
    }

    private func wifiHeader(width: CGFloat) -> NSView {
        let header = NSView()
        let label = NSTextField(labelWithString: "Wi-Fi")
        label.font = .systemFont(ofSize: 14, weight: .semibold)
        label.sizeToFit()
        label.frame.origin = NSPoint(x: 4, y: (32 - label.frame.height) / 2)
        header.addSubview(label)

        let toggle = NSSwitch()
        toggle.target = self
        toggle.action = #selector(toggleWiFi)
        toggle.controlSize = .small
        toggle.state = wifiEnabled ? .on : .off
        toggle.isEnabled = !interfaceOperationPending
        toggle.setAccessibilityLabel("Wi-Fi")
        let toggleSize = toggle.intrinsicContentSize
        toggle.frame = NSRect(x: label.frame.maxX + 8, y: (32 - toggleSize.height) / 2,
                              width: toggleSize.width, height: toggleSize.height)
        header.addSubview(toggle)

        let gear = headerButton("gearshape", label: "Manage WPA2 Password…",
                                action: #selector(managePassword))
        gear.frame.origin = NSPoint(x: width - 28, y: 4)
        passwordSettingsButton = gear
        updatePasswordSettingsAvailability()
        header.addSubview(gear)

        let visibilityLabel = showUnavailableNetworks ?
            "Hide hidden and unsupported networks" : "Show hidden and unsupported networks"
        let visibility = headerButton(showUnavailableNetworks ? "eye" : "eye.slash",
                                      label: visibilityLabel, action: #selector(toggleUnavailableNetworks))
        visibility.frame.origin = NSPoint(x: width - 56, y: 4)
        visibility.isEnabled = wifiEnabled
        header.addSubview(visibility)

        let indicator = NSProgressIndicator(frame: NSRect(x: width - 79, y: 8, width: 16, height: 16))
        indicator.style = .spinning
        indicator.controlSize = .small
        indicator.isIndeterminate = true
        indicator.setAccessibilityLabel("Searching for networks")
        header.addSubview(indicator)
        scanIndicator = indicator

        let search = headerButton("magnifyingglass", label: "Search for Networks",
                                  action: #selector(refreshNetworks))
        search.frame.origin = NSPoint(x: width - 84, y: 4)
        search.keyEquivalent = "r"
        search.keyEquivalentModifierMask = .command
        header.addSubview(search)
        scanButton = search
        updateScanControls()
        return header
    }

    private func updateScanControls() {
        scanButton?.isHidden = scanRunning
        scanButton?.isEnabled = wifiEnabled && !scanRunning &&
            !interfaceOperationPending && !connectionPending
        scanIndicator?.isHidden = !scanRunning
        if scanRunning { scanIndicator?.startAnimation(nil) }
        else { scanIndicator?.stopAnimation(nil) }
        joinNetworkButton?.isEnabled = !interfaceOperationPending && (!scanRunning || connectionPending)
    }

    private func headerButton(_ symbol: String, label: String, action: Selector) -> NSButton {
        let button = NSButton(frame: NSRect(x: 0, y: 0, width: 26, height: 24))
        button.target = self
        button.action = action
        button.bezelStyle = .recessed
        button.showsBorderOnlyWhileMouseInside = true
        button.image = MenuWindowStyle.symbol(symbol, label: label)
        button.imagePosition = .imageOnly
        button.toolTip = label
        button.setAccessibilityLabel(label)
        return button
    }

    private func updatePasswordSettingsAvailability() {
        passwordSettingsButton?.isEnabled = wifiEnabled && !interfaceOperationPending &&
            !connectionPending && !credentialCandidateSSIDs().isEmpty
    }

    private func configureNetworkButton(_ button: NetworkButton) {
        let network = button.network
        let band = network.channel > 14 ? "5 GHz" : "2.4 GHz"
        let security = network.hasUnsupportedSecurity ? "Unsupported security, " :
            (network.isSecure ? "" : "Open, ")
        let availability: String
        if network.hasUnsupportedSecurity {
            availability = ""
        } else if network.requiresDfs {
            availability = network.isChannelAvailable ? ", DFS" : ", DFS unavailable"
        } else {
            availability = network.isChannelAvailable ? "" : ", receive only"
        }
        let connected = !network.hidden && !connectedSSID.isEmpty && network.ssid == connectedSSID &&
            (connectedBSSID.isEmpty || network.bssid == connectedBSSID)
        let title = "\(network.displayName)  —  \(security)\(band), ch \(network.channel)\(availability), \(network.rssi) dBm"
        if button.title != title { button.title = title }
        let iconDescription = connected ? "Connected" : (network.isSecure ? "Secured network" : "Open network")
        if button.image?.accessibilityDescription != iconDescription {
            let symbol = connected ? "checkmark" : (network.isSecure ? "lock.fill" : "wifi")
            button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: iconDescription)
            button.imagePosition = .imageLeft
        }
        button.isEnabled = !interfaceOperationPending && !network.hidden && network.isConnectable

        var hint: String?
        if network.hidden {
            hint = "Use Join Other Network… and enter this network's SSID."
        } else if network.hasUnsupportedSecurity {
            hint = "This network does not offer supported WPA2-Personal/CCMP security."
        } else if !network.isChannelAvailable {
            hint = "This channel is receive-only under the current regulatory policy."
        } else if connectionPending {
            hint = "Choosing this network replaces the pending connection."
        }
        button.toolTip = hint.map { title + "\n" + $0 } ?? title
    }

    @objc private func toggleWiFi() {
        guard !interfaceOperationPending else { return }
        let requested = !wifiEnabled
        let interfaceToken = requests.advance()
        localConnectionOperationInFlight = false
        connectionPending = false
        if !requested { localDisconnectRequested = true }
        interfaceOperationGeneration &+= 1
        let operationGeneration = interfaceOperationGeneration
        interfaceOperationPending = true
        if !requested {
            // Interface disable cancels an in-flight scan in the driver. Make
            // its older userspace completion unable to repaint the menu.
            scanOperationGeneration &+= 1
            scanRunning = false
        }
        rebuildMenu()
        performAsync { [client, requests] in
            requests.submit(interfaceToken) { client.send(.setInterfaceEnabled, enabled: requested) } ?? ioAborted
        } completion: { [weak self] result in
            guard let self else { return }
            guard operationGeneration == self.interfaceOperationGeneration else {
                return
            }
            self.interfaceOperationPending = false
            if result != ioSuccess && result != ioAborted {
                self.showError(title: "Unable to change Wi-Fi state",
                               result: result)
            }
            self.refreshStatus()
            self.rebuildMenu()
        }
    }

    @objc private func refreshNetworks() { startScan() }

    @objc private func toggleUnavailableNetworks() {
        showUnavailableNetworks.toggle()
        UserDefaults.standard.set(showUnavailableNetworks, forKey: "ShowUnavailableNetworks")
        networkScrollView?.contentView.scroll(to: .zero)
        rebuildMenu()
    }

    @objc private func joinOtherNetwork() {
        popover.performClose(nil)
        let ssidField = NSTextField(string: "")
        ssidField.placeholderString = "Network name (SSID)"
        ssidField.setAccessibilityLabel("Network name (SSID)")
        let passwordField = NSSecureTextField(frame: .zero)
        passwordField.placeholderString = "WPA2 password (optional)"
        passwordField.setAccessibilityLabel("WPA2 password (optional)")
        let dialog = MenuDialog(title: "Join Other Network",
                                detail: "Enter the network name exactly as configured. Leave the password empty for an open network.",
                                fields: [ssidField, passwordField], accept: "Join")
        defer { passwordField.stringValue = "" }
        guard dialog.run(firstResponder: ssidField) == .accept else { return }
        let ssid = ssidField.stringValue
        guard !ssid.isEmpty, !ssid.utf8.contains(0), ssid.utf8.count <= 32 else {
            showError(title: "Invalid network name",
                      message: "The SSID must contain 1–32 UTF-8 bytes.")
            return
        }
        let password = passwordField.stringValue
        if !password.isEmpty && !validWpa2Credential(password) {
            showError(title: "Invalid password",
                      message: "Use 8–63 UTF-8 bytes or a 64-digit hexadecimal PMK.")
            return
        }
        let network = WirelessNetwork(ssid: ssid,
                                      securityName: password.isEmpty ? "Open" : "WPA2",
                                      channel: 0, centerChannel: 0, bandwidth: 20,
                                      rssi: -127, bssid: "", hidden: true,
                                      ageMs: 0, flags: 0, snapshotVersion: 0)
        connect(to: network, password: password, needsSave: !password.isEmpty)
    }

    private func refreshNetworksIfDue() {
        guard popover.isShown, passiveScanSupported,
              ProcessInfo.processInfo.systemUptime >= nextPassiveScanAt else { return }
        startScan(passive: true)
    }

    private func startScan(passive: Bool = false) {
        guard wifiEnabled, !interfaceOperationPending, !scanRunning, !connectionPending else { return }
        let command: DriverCommand = passive ? .passiveScan : .scan
        scanOperationGeneration &+= 1
        let operationGeneration = scanOperationGeneration
        scanRunning = true
        nextPassiveScanAt = ProcessInfo.processInfo.systemUptime + 15
        updateScanControls()
        if let layout = networkListLayout, !networkRowsAnimating {
            updateEmptyNetworkLabel(layout, rowHeight: 24)
        }
        let scanToken = requests.snapshot()
        performAsync { [client, requests] in
            let result = requests.submit(scanToken) { client.send(command) } ?? ioAborted
            guard result == ioSuccess || result == ioBusy else { return result }
            var observedActiveScan = result == ioBusy
            for _ in 0..<85 {
                guard requests.current(scanToken) else { return ioAborted }
                let state = client.property("ScanState") ?? ""
                if state.contains("active=1") {
                    observedActiveScan = true
                    Thread.sleep(forTimeInterval: 0.2)
                    continue
                }
                if state.contains("result=cancelled") { return ioAborted }
                if state.contains("result=complete") || !observedActiveScan {
                    return ioSuccess
                }
                return ioError
            }
            return ioTimeout
        } completion: { [weak self] result in
            guard let self else { return }
            guard operationGeneration == self.scanOperationGeneration else {
                return
            }
            self.scanRunning = false
            self.updateScanControls()
            if let layout = self.networkListLayout, !self.networkRowsAnimating {
                self.updateEmptyNetworkLabel(layout, rowHeight: 24)
            }
            guard self.requests.current(scanToken) else {
                return
            }
            self.refreshStatus()
            if !passive && result != ioSuccess && result != ioAborted {
                self.statusMessage = "Scan failed: \(ioReturnDescription(result))"
            }
            if self.wifiEnabled && !self.connectionPending && self.connectedSSID.isEmpty {
                self.menuStatusLabel?.stringValue = self.statusMessage
                self.menuStatusLabel?.toolTip = self.statusMessage
            }
        }
    }

    @objc private func selectNetwork(_ sender: NetworkButton) {
        let network = sender.network
        guard wifiEnabled, !interfaceOperationPending, network.isConnectable, !network.hidden else { return }
        if !connectionPending && network.ssid == connectedSSID &&
            (connectedBSSID.isEmpty || network.bssid == connectedBSSID) { return }

        popover.performClose(nil)
        var password = ""
        var needsSave = false
        if network.isSecure {
            if let replacement = pendingPasswordReplacements[network.ssid] {
                password = replacement
                needsSave = true
            } else if let cached = sessionCredentials[network.ssid] {
                password = cached
            } else if let saved = KeychainStore.password(for: network.ssid) {
                password = saved
                sessionCredentials[network.ssid] = saved
            } else if let entered = requestPassword(for: network.ssid) {
                password = entered
                needsSave = true
            } else {
                return
            }
        }
        connect(to: network, password: password, needsSave: needsSave)
    }

    private func credentialCandidateSSIDs() -> [String] {
        var candidates = Set(networks.compactMap { network in
            network.securityName == "WPA2" && !network.hidden && !network.ssid.isEmpty ?
                network.ssid : nil
        })
        candidates.formUnion(sessionCredentials.keys)
        candidates.formUnion(pendingPasswordReplacements.keys)
        return candidates.sorted {
            $0.localizedCaseInsensitiveCompare($1) == .orderedAscending
        }
    }

    @objc private func managePassword() {
        guard wifiEnabled, !interfaceOperationPending, !connectionPending else { return }
        let candidates = credentialCandidateSSIDs()
        guard !candidates.isEmpty else { return }

        popover.performClose(nil)
        let picker = NSPopUpButton(frame: .zero, pullsDown: false)
        picker.setAccessibilityLabel("Network")
        picker.addItems(withTitles: candidates)
        if let connectedIndex = candidates.firstIndex(of: connectedSSID) {
            picker.selectItem(at: connectedIndex)
        }
        let dialog = MenuDialog(title: "WPA2 Passwords",
                                detail: "Choose a network. A replacement is saved after it successfully connects.",
                                fields: [picker], accept: "Enter New Password…",
                                alternate: "Forget Password")
        let response = dialog.run(firstResponder: picker)
        guard response != .cancel,
              let ssid = picker.selectedItem?.title else { return }
        if response == .alternate {
            KeychainStore.removePassword(for: ssid)
            sessionCredentials.removeValue(forKey: ssid)
            pendingPasswordReplacements.removeValue(forKey: ssid)
            statusMessage = "Forgot the saved password for \(ssid)"
            rebuildMenu()
            return
        }

        let network = networks.first {
            !$0.hidden && $0.securityName == "WPA2" && $0.isConnectable && $0.ssid == ssid
        }
        let connectNow = connectedSSID != ssid && network != nil
        let detail = connectNow ? "The app will try connecting with this password now." :
            "The app will try this password the next time you select the network."
        guard let replacement = requestPassword(for: ssid, replacing: true, detail: detail) else { return }
        if connectNow, let network {
            connect(to: network, password: replacement, needsSave: true)
        } else {
            pendingPasswordReplacements[ssid] = replacement
            rebuildMenu()
        }
    }

    private func connect(to network: WirelessNetwork, password: String,
                         needsSave: Bool) {
        guard wifiEnabled, !interfaceOperationPending else { return }
        if needsSave {
            // A replacement is tried once. Only a verified exchange can cache it again.
            pendingPasswordReplacements.removeValue(forKey: network.ssid)
        }
        let replacing = connectionPending
        let operationGeneration = requests.advance()
        connectionPending = true
        localConnectionOperationInFlight = true
        statusMessage = "Connecting to \(network.ssid)…"
        statusItem.button?.image = WiFiStatusGlyph.image(level: 0)
        statusItem.button?.toolTip = statusMessage
        rebuildMenu()
        let modern = client.property("BssidSelectionSupported") == "true"
        let pinned = !network.bssid.isEmpty && modern
        let previousAttemptID = client.property("ConnectionAttemptID")
        performAsync { [client, requests] in
            func submit(_ command: () -> Int32) -> Int32 {
                requests.submit(operationGeneration, command) ?? ioAborted
            }
            if replacing {
                let cancellation = submit { client.send(.cancelConnection) }
                guard cancellation == ioSuccess else { return cancellation }
                // Firmware may need several polls to close a cancelled scan.
                for _ in 0..<100 {
                    guard requests.current(operationGeneration) else { return ioAborted }
                    if client.property("ScanState")?.contains("active=1") != true { break }
                    Thread.sleep(forTimeInterval: 0.01)
                }
            }
            var result = submit { client.connect(network, password: password, pinned: pinned) }
            if result == ioNotReady {
                // The SSID shortcut can omit a weaker AP with the same name.
                let directedResult = submit {
                    pinned ? client.send(.scan) : client.send(.directedScan, ssid: network.ssid)
                }
                guard directedResult == ioSuccess || directedResult == ioBusy else {
                    return directedResult
                }
                // Queue the selection as soon as discovery starts so the
                // driver can join on its first fresh observation of this BSS.
                result = submit { client.connect(network, password: password, pinned: pinned) }
                if result == ioNotReady || result == ioBusy {
                    // Kexts that reject Connect during a scan can still be
                    // used by retrying after the scan transaction closes.
                    var observedActiveScan = directedResult == ioBusy
                    var scanCompleted = false
                    for _ in 0..<170 {
                        guard requests.current(operationGeneration) else { return ioAborted }
                        let state = client.property("ScanState") ?? ""
                        if state.contains("active=1") {
                            observedActiveScan = true
                            Thread.sleep(forTimeInterval: 0.1)
                            continue
                        }
                        if state.contains("result=cancelled") { return ioAborted }
                        if state.contains("result=complete") &&
                            (pinned || observedActiveScan || state.contains("directed=1")) {
                            scanCompleted = true
                            break
                        }
                        Thread.sleep(forTimeInterval: 0.1)
                    }
                    guard scanCompleted else { return ioTimeout }
                    result = submit { client.connect(network, password: password, pinned: pinned) }
                }
            }
            guard result == ioSuccess else { return result }
            let attemptID = client.property("ConnectionAttemptID")
            for _ in 0..<128 {
                guard requests.current(operationGeneration) else { return ioAborted }
                let state = client.property("WiFiStatus") ?? ""
                let activeSsid = client.property("ConnectedSSID") ?? ""
                let currentAttemptID = client.property("ConnectionAttemptID")
                if let attemptID, currentAttemptID != attemptID { return ioAborted }
                let targetMatches = activeSsid == network.ssid &&
                    (!pinned || client.property("ConnectedBSSID") == network.bssid)
                if state == "Connected" && targetMatches && !needsSave &&
                    (attemptID == nil || attemptID == previousAttemptID) { return ioSuccess }
                if attemptID != nil && currentAttemptID == attemptID {
                    let structuredResult = client.property("ConnectionResult") ?? ""
                    if structuredResult == "success" && state == "Connected" && targetMatches {
                        // An idempotent Connect never proves a replacement password.
                        if needsSave && (attemptID == previousAttemptID ||
                            (modern && client.property("ConnectionCredentialVerified") != "true")) { return ioAborted }
                        return ioSuccess
                    }
                    if structuredResult == "cancelled" { return ioAborted }
                    if structuredResult == "failure" { return ioError }
                    if structuredResult == "pending" {
                        Thread.sleep(forTimeInterval: 0.25)
                        continue
                    }
                }
                if state == "Cancelled" { return ioAborted }
                if state == "Failed" || state.contains("Password") ||
                    state.contains("Unsupported") { return ioError }
                Thread.sleep(forTimeInterval: 0.25)
            }
            return ioTimeout
        } completion: { [weak self] result in
            guard let self else { return }
            guard self.requests.current(operationGeneration) else {
                return
            }
            self.connectionPending = false
            self.localConnectionOperationInFlight = false
            self.refreshStatus()
            if result == ioAborted {
                self.statusMessage = "Connection cancelled"
                self.rebuildMenu()
                return
            }
            if result == ioSuccess && self.connectedSSID == network.ssid &&
                (!pinned || self.connectedBSSID == network.bssid) {
                if network.isSecure && needsSave {
                    KeychainStore.save(password: password, for: network.ssid)
                    self.sessionCredentials[network.ssid] = password
                }
            } else {
                let failedAttemptID = self.client.property("ConnectionAttemptID")
                let failedThisAttempt = failedAttemptID != previousAttemptID &&
                    self.client.property("ConnectionTargetSSID") == network.ssid
                let failureCode = failedThisAttempt ?
                    (self.client.property("ConnectionFailureCode") ?? "unknown") : "unknown"
                let detail = self.connectionFailureDescription(
                    failureCode,
                    fallback: self.client.property("DriverStatus") ??
                              ioReturnDescription(result))
                if network.isSecure && (failureCode == "invalid-credentials" || failureCode == "wpa-timeout") {
                    if failureCode == "invalid-credentials" && !needsSave {
                        KeychainStore.removePassword(for: network.ssid)
                        self.sessionCredentials.removeValue(forKey: network.ssid)
                    }
                    if NSApp.modalWindow == nil,
                       let replacement = self.requestPassword(for: network.ssid, detail: detail),
                       self.requests.current(operationGeneration) {
                        self.connect(to: network, password: replacement,
                                     needsSave: true)
                        return
                    }
                }
                self.statusMessage = "Could not connect to \(network.ssid): \(detail)"
                self.postNotification(
                    key: "connect-failed:\(network.ssid):\(detail)",
                    title: "Wi-Fi connection failed", body: detail)
            }
            self.rebuildMenu()
        }
    }

    private func connectionPhaseDescription(_ phase: String) -> String {
        switch phase {
        case "queued": return "Preparing to leave the network scan…"
        case "preparing": return "Preparing the Wi-Fi connection…"
        case "authenticating": return "Authenticating with the network…"
        case "associating": return "Joining the network…"
        case "confirming-beacon": return "Waiting for the access point on the DFS channel…"
        case "negotiating-wpa": return "Securing the WPA2 connection…"
        default: return "Connecting…"
        }
    }

    private func connectionFailureDescription(_ code: String,
                                              fallback: String) -> String {
        switch code {
        case "invalid-credentials": return "The WPA2 password was rejected."
        case "not-found": return "The network was not found."
        case "start-failed": return "The queued connection could not start after scanning."
        case "attempt-timeout": return "The connection attempt expired. Choose a network to try again."
        case "auth-timeout": return "The access point did not answer authentication."
        case "assoc-timeout": return "The access point did not complete association."
        case "wpa-timeout": return "The WPA2 handshake timed out."
        case "unsupported-security": return "This network uses an unsupported security mode."
        case "channel-blocked", "channel-unavailable": return "Transmission on this channel is not authorized by the current regulatory policy."
        case "dfs-unavailable": return "The access point could not be confirmed on the DFS channel."
        case "channel-program-failed": return "The wireless channel could not be configured."
        case "tx-power-invalid": return "The validated transmit-power profile is unavailable."
        case "ap-disconnected": return "The access point ended the connection attempt."
        case "bandwidth-mismatch": return "The access point changed the negotiated channel width."
        case "firmware-link-failed": return "Firmware link setup failed."
        case "key-install-failed": return "WPA2 key installation failed."
        case "cancelled", "replaced": return "The connection attempt was cancelled."
        default: return fallback
        }
    }

    @objc private func cancelConnection() {
        guard connectionPending else { return }
        let token = requests.advance()
        localConnectionOperationInFlight = false
        statusMessage = "Cancelling connection…"
        rebuildMenu()
        performAsync { [client, requests] in
            requests.submit(token) { client.send(.cancelConnection) } ?? ioAborted
        } completion: { [weak self] result in
            guard let self, self.requests.current(token) else { return }
            if result != ioSuccess {
                self.showError(title: "Unable to cancel connection", result: result)
            }
            self.refreshStatus()
            self.rebuildMenu()
        }
    }

    @objc private func disconnect() {
        guard !interfaceOperationPending else { return }
        let token = requests.advance()
        localDisconnectRequested = true
        performAsync { [client, requests] in
            requests.submit(token) { client.send(.disconnect) } ?? ioAborted
        } completion: { [weak self] result in
            guard let self, self.requests.current(token) else { return }
            if result != ioSuccess {
                self.showError(title: "Unable to disconnect", result: result)
            }
            self.refreshStatus()
        }
    }

    @objc private func copyCompatibilityReport() {
        let report = client.report(includeDebug: false)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(report, forType: .string)
    }

    @objc private func showFailInfo() {
        guard driverAvailability == .initializationFailed,
              failedDebugDriver else { return }
        popover.performClose(nil)
        if failInfoWindow == nil {
            failInfoWindow = ReportWindowController(
                client: client,
                title: "Realtek RTL8822C Fail Info",
                includeDebug: true,
                refreshDriver: false)
        }
        failInfoWindow?.showWindow(nil)
        failInfoWindow?.window?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate(ignoringOtherApps: true)
    }

    private func requestPassword(for ssid: String, replacing: Bool = false, detail: String? = nil) -> String? {
        popover.performClose(nil)
        let field = NSSecureTextField(frame: .zero)
        field.placeholderString = "WPA2 password"
        field.setAccessibilityLabel("WPA2 password")
        let dialog = MenuDialog(
            title: replacing ? "Replace Password for “\(ssid)”" : "Join “\(ssid)”",
            detail: detail ?? "The password is saved in Keychain after a successful connection.",
            fields: [field], accept: replacing ? "Use Password" : "Join")
        defer { field.stringValue = "" }
        guard dialog.run(firstResponder: field) == .accept else { return nil }
        guard validWpa2Credential(field.stringValue) else {
            showError(title: "Invalid password",
                      message: "Use 8–63 UTF-8 bytes or a 64-digit hexadecimal PMK.")
            return nil
        }
        return field.stringValue
    }

    @objc private func showDebugInfo() {
        guard driverAvailability == .ready, debugDriver else { return }
        popover.performClose(nil)
        if debugWindow == nil {
            debugWindow = ReportWindowController(
                client: client,
                title: "Realtek RTL8822C Debug Info",
                includeDebug: true,
                refreshDriver: true)
        }
        debugWindow?.showWindow(nil)
        debugWindow?.window?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate(ignoringOtherApps: true)
    }

    @objc private func quitApplication() { NSApplication.shared.terminate(nil) }

    @objc private func openProjectReleases() {
        NSWorkspace.shared.open(projectReleasesURL)
    }

    private func handleLinkTransition(wifiStatus: String, ssid: String) {
        guard linkStateInitialized else {
            linkStateInitialized = true
            previousWiFiStatus = wifiStatus
            previousConnectedSSID = ssid
            return
        }
        let wasConnected = previousWiFiStatus == "Connected" &&
                           !previousConnectedSSID.isEmpty
        let isConnected = wifiStatus == "Connected" && !ssid.isEmpty
        if isConnected && (!wasConnected || previousConnectedSSID != ssid) {
            postNotification(key: "connected:\(ssid)", title: "Wi-Fi connected",
                             body: "Connected to \(ssid).")
        } else if wasConnected && !isConnected {
            if !localDisconnectRequested {
                postNotification(key: "disconnected:\(previousConnectedSSID)",
                                 title: "Wi-Fi disconnected",
                                 body: "The connection to \(previousConnectedSSID) was lost.")
            }
            localDisconnectRequested = false
        }
        previousWiFiStatus = wifiStatus
        previousConnectedSSID = ssid
    }

    private func handleLinkEvent(generation: UInt32, type: String,
                                 ssid: String, reason: String) {
        guard let previousGeneration = lastLinkEventGeneration else {
            lastLinkEventGeneration = generation
            previousWiFiStatus = type == "connected" ? "Connected" : "Idle"
            previousConnectedSSID = type == "connected" ? ssid : ""
            return
        }
        guard generation != previousGeneration else { return }
        lastLinkEventGeneration = generation

        switch type {
        case "connected":
            localDisconnectRequested = false
            postNotification(key: "link:\(generation):connected",
                             title: "Wi-Fi connected",
                             body: "Connected to \(ssid).")
            previousWiFiStatus = "Connected"
            previousConnectedSSID = ssid
        case "disconnected":
            postNotification(key: "link:\(generation):disconnected",
                             title: "Wi-Fi disconnected",
                             body: ssid.isEmpty ?
                                "The Wi-Fi connection was lost." :
                                "The connection to \(ssid) was lost.")
            previousWiFiStatus = "Idle"
            previousConnectedSSID = ""
            localDisconnectRequested = false
        case "local-disconnect":
            previousWiFiStatus = "Idle"
            previousConnectedSSID = ""
            localDisconnectRequested = false
        default:
            _ = reason
        }
    }

    private func postNotification(key: String, title: String, body: String) {
        guard key != lastNotificationKey,
              !notificationKeysInFlight.contains(key) else { return }
        guard notificationAuthorizationResolved else {
            pendingNotification = (key, title, body)
            return
        }
        guard notificationAuthorizationGranted else { return }
        notificationKeysInFlight.insert(key)
        let content = UNMutableNotificationContent()
        content.title = title
        content.body = body
        content.sound = .default
        let request = UNNotificationRequest(
            identifier: "org.realtekrtl8822c.\(UUID().uuidString)",
            content: content, trigger: nil)
        UNUserNotificationCenter.current().add(request) { [weak self] error in
            DispatchQueue.main.async {
                guard let self else { return }
                self.notificationKeysInFlight.remove(key)
                if error == nil {
                    self.lastNotificationKey = key
                    self.notificationDeliveryError = nil
                } else {
                    self.notificationDeliveryError = error?.localizedDescription
                    self.rebuildMenu()
                }
            }
        }
    }

    @objc private func openNotificationSettings() {
        let address: String
        if #available(macOS 13.0, *) {
            address = "x-apple.systempreferences:com.apple.Notifications-Settings.extension"
        } else {
            address = "x-apple.systempreferences:com.apple.preference.notifications"
        }
        if let url = URL(string: address) { NSWorkspace.shared.open(url) }
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification,
        withCompletionHandler completionHandler:
            @escaping (UNNotificationPresentationOptions) -> Void) {
        _ = center
        _ = notification
        completionHandler([.banner, .sound])
    }

    @objc private func toggleLaunchAtLogin() {
        guard #available(macOS 13.0, *) else { return }
        do {
            if SMAppService.mainApp.status == .enabled {
                try SMAppService.mainApp.unregister()
            } else {
                try SMAppService.mainApp.register()
            }
        } catch {
            showError(title: "Unable to change Login Item",
                      message: error.localizedDescription)
        }
        rebuildMenu()
    }

    private func showError(title: String, result: Int32) {
        showError(title: title, message: ioReturnDescription(result))
    }

    private func showError(title: String, message: String) {
        popover.performClose(nil)
        _ = MenuDialog(title: title, detail: message, accept: "OK", dismiss: nil).run()
    }

    private func performAsync(_ work: @escaping @Sendable () -> Int32,
                              completion: @escaping @MainActor (Int32) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async {
            let result = work()
            DispatchQueue.main.async { completion(result) }
        }
    }
}

@main
private struct RealtekRTL8822CMenuApplication {
    @MainActor
    static func main() {
        let application = NSApplication.shared
        let delegate = AppDelegate()
        application.delegate = delegate
        application.setActivationPolicy(.accessory)
        application.run()
    }
}
