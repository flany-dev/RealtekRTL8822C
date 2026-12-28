# Changelog

## 0.1.1 (unreleased)

- Updated Skywalk to 0.0.2 with WPA2-Personal/CCMP, native password failure
  reporting, replay checks and GTK rotation.
- Added non-DFS 5 GHz, HT40, VHT up to 80 MHz, two-stream rate negotiation,
  firmware rate feedback and per-channel power checks.
- Added Apple80211 country updates and a build fallback for systems that
  determine a region without issuing a driver request. Fixed channel 40
  admission on boards without a recognized country.
- Kept recent scan observations across passes, revalidated older candidates
  and restored the associated channel width after off-channel visits.
- Hardened link loss and session cleanup. Separated TID 0 sequence numbers
  from non-QoS key replies during group rekeying.
- Restricted release archive contents and removed local compilation paths
  from Ethernet debug symbols.
- Added experimental Ethernet DFS station operation with passive beacon
  confirmation, regional 5 GHz power checks and CSA/ECSA reassociation.
- Added Ethernet WPA2-Personal/CCMP pairwise and group rekey handling,
  idempotent retries, separate non-QoS sequence numbers and BSSID selection
  in the menu app. Hardware qualification is pending.
- Deferred Ethernet automatic discovery until full wake. Retired interrupted
  requests on sleep, bounded connection attempts and kept network selection
  available during reconnection. Repeated cancellation preserves the firmware
  scan completion timer.
- Published Ethernet scan results incrementally and allowed selection before
  the full sweep finishes. Added passive refresh every 15 seconds while the
  scrollable network menu is open, animated row changes, a hidden/unsupported
  filter, and password saving after a successful handshake.
- Aligned Ethernet EAPOL transmit rates with rtw88 and added Debug ACK
  reports. Tightened PCI and EFUSE initialization, preserved the station
  address on resume, and reset both HT rate sections on return to 2.4 GHz.
- Corrected Ethernet Block Ack teardown and retry handling.

## 0.1.0

- Added the independent native macOS 15 Skywalk source tree and root build
  targets for the current system, a mounted target volume, or a detached Boot
  Kernel Collection. Its initial station scope is Open 2.4 GHz HT20.
- Retained the Ethernet kext, menu application and CLI as the alternative
  driver for the same PCI device.
- Qualified the native Debug and Release builds on the reference macOS 15.8.5
  (`24H350`) system and documented its exact-target build requirements.
- Pinned MacKernelSDK as a Git submodule. Skywalk uses project-owned WLAN
  declarations and generates a controller overlay from the target ABI.
- Added static Bluetooth coexistence for Ethernet using band-aware hardware
  PTA, and tried MSI first with legacy PCI interrupt fallback.
- Adjusted Ethernet scan dwell and distinguished new RX Block Ack agreements
  from retransmissions that reuse a dialog token.

## 0.0.6 - 2026-11-03

### Lifecycle

- Added automatic reconnection after S3 sleep/wake. The previous network is
  re-checked first with a directed probe on its old channel, then with a full
  sweep; if it is present with unchanged security it is rejoined, otherwise the
  driver stays idle without reporting a connection error. Manual interface
  down/up and explicit disconnects never trigger it.
- Fixed `RTL8822CStartStage` being reset to `firmware-download` on every wake.

### Scan and transport architecture

- Added the transport-neutral RtwRegulatoryPolicy foundation. Country
  power-domain mapping is separate from DFS-region/channel classification;
  known system-region profiles are bounded, worldwide/unknown profiles fail
  closed, and the current policy never authorizes TX. DFS channels remain
  receive-only pending regulatory and transmit-power validation.
- Added a separate fixed-size user-client selector for the alpha2 region code.
  The CLI and menu application source it from macOS locale APIs; the kext stores
  and reports the bounded lookup result without altering the legacy command ABI.
- Documented the current layer boundary in `docs/ARCHITECTURE.md`: scan and
  MGMTQ logic are transport-neutral, while PCI/DMA, lifecycle, and the
  `IOEthernetController` frontend remain adapter-owned.
- Moved scan phase ownership into the transport-neutral
  `RTL8822CScanController`; the existing `IOEthernetController` remains the
  hardware adapter.
- Added Linux-ordered scan transitions for DIG coverage, receive filtering,
  and firmware scan notification (`H2C 0x59` when supported). Scan completion
  closes that transaction before a queued connection starts.
- Made scan firmware closure an explicit asynchronous `Leave` phase. C2H
  `0x38` completion is observed without blocking the work loop; a bounded
  timeout cancels the scan, keeps output stopped, blocks a new scan until a
  lifecycle H2C reset, and prevents queued connection dispatch before cleanup.
- Serialized MGMTQ pointer sampling, descriptor construction, DMA sync, and
  doorbell updates with a dedicated lock. Probe requests retry once after a
  bounded ring-pressure delay.
- Unified target BSS selection across `DirectedScan` and `Connect`: fresh
  transmit-capable BSS observations are preferred over stale entries before
  selecting the highest RSSI. `DirectedScan` probes up to two known
  transmit-capable channels (covering dual-band SSIDs) with two active 55-ms
  dwells per channel, joins an already-running scan instead of failing with
  `kIOReturnBusy`, tears down incomplete unauthorized connection attempts
  before scanning, and falls back to a full channel sweep when the cached
  observation is older than 60 seconds or predates a completed directed scan.
- Restored the post-scan `fresh-sweep` connection path so `Connect` after a
  completed scan or `DirectedScan` does not fail with `kIOReturnNotReady` when a
  cached BSS misses a single probe response, and updated `rtl8822cctl connect`
  to automatically run a directed scan when the cache is older than 10 seconds.
- Synchronized connected-scan output pausing with `beqLock` so the independent
  `IOBasicOutputQueue` service thread cannot enqueue new BEQ descriptors or
  re-arm queue service while an off-channel scan excursion is draining or tuned
  away from the home channel.
- Generated `AppIcon.icns` for `RealtekRTL8822CMenu.app` during build from
  `app/Assets/AppIcon.appiconset`.

### Security and coexistence

- Preserve WPA and RSN information elements independently. Mixed WPA/WPA2
  advertisements select only a validated RSN PSK/CCMP suite; WPA1/TKIP,
  Enterprise, SAE, PMF-required, and malformed suites remain fail-closed.
- Reject truncated scan IE lists and malformed optional RSN fields. Privacy-only
  and oversized security advertisements remain secured and unsupported.
- Keep the original protocol-v2 snapshot selector compatible with older apps:
  unsupported protection uses a legacy secured value, never Open. A separate
  v3 selector provides explicit unsupported-security and connection eligibility;
  the new app falls back to v2 with older kexts and rejects unknown security values.
- Retain the proven WLAN-only coexistence grant policy (`Ind38=0x00007703`) at
  startup, resume, and association. Dynamic BT report/TDMA arbitration
  remains out of scope.

## 0.0.5 - 2026-08-17

### macOS compatibility

- Build the initial RX mbuf reserve in adaptive batches of at most 128 packets
  instead of one nonblocking 512-packet allocation. Older allocators can reduce
  the batch to 64/32/16 packets, with a bounded individual-allocation fallback.
- Preserve packet-pool setup status and Debug-only allocator details on the PCI
  provider so failed startup reports identify work-loop, timer, errno, batch,
  and ready-count failures separately.
- Remove the unused BKQ, VIQ, and VOQ descriptor/payload allocations. The
  active implementation transmits data through BEQ and management frames
  through MGMTQ, so the retired queues consumed about 0.75 MiB of contiguous
  DMA memory and added eighteen unnecessary allocation/command/mapping failure
  points.
- Runtime-confirmed both Debug and Release profiles on the reference RTL8822CE
  cut D hardware under macOS 14 Sonoma and macOS 15.

### Performance and robustness

- Keep CCX packet reports, raw RX descriptor formatting, management register
  snapshots, and sampled TX reports behind the Debug compile-time boundary.
  Release no longer asks firmware for diagnostic TX reports or parses their
  C2H responses on the receive path.
- Restrict the raw 802.11 transmit helper to its actual MGMTQ contract and
  reject invalid queue selectors or oversized frames. This prevents a future
  caller from bypassing BEQ locking, completion accounting, and backpressure.
- Correct the Debug RX packet-pool report so `fallback` reflects the allocator
  fallback mode instead of duplicating the pool-miss counter.

## 0.0.4 - 2026-08-17

### Hardware compatibility

- Added silicon-derived cut and 1T1R/2T2R handling across RF initialization,
  calibration, power validation, firmware configuration, and HT/VHT capability
  advertisement instead of assuming the reference 2T2R cut-D board.
- Ported Linux RTL8822C PCI handling for cut D+, REFCLK delay, RFE 5, and RFE 6
  sleep/wake, with a bounded PCI capability-list traversal.
- Added a local, table-driven PCI PHY compatibility boundary for gen1/gen2:
  negotiated PCIe generation/width and cut selection are recorded, while
  optional DBI/MDIO parameter failures are non-fatal compatibility warnings.
  The current RTL8822C parameter tables remain sentinel-only, matching the
  upstream chip data rather than inventing board-specific writes.
- Raised the exact RTL8822CE personality probe score and removed the redundant
  name match so another PCI personality cannot win binding solely because of
  ACPI topology or an alternate provider name.
- Stopped forcing PCIe Relaxed Ordering and No Snoop, and restore the original
  PCIe control state after partial start or stop.
- Reject unsupported or erased RFE options before the transmit path is enabled.

### Self-diagnostics and compatibility UI

- Added staged startup results persisted on the PCI provider so failed
  initialization remains distinguishable from an unloaded kext.
- Added bounded Release PCI/chip/RFE evidence and deeper Debug-only stage,
  PCI, chip, EFUSE, and CLKREQ snapshots with no packet-path publication.
- Removed all reliance on `IOLog` in both profiles.
- Updated the CLI and menu application to report initialization failures and
  read a compatibility report without a live controller service. A separate
  **Fail Info…** window exposes deep startup evidence only when the failed kext
  identifies itself as Debug.
- The single menu application now detects a running Debug kext from the
  controller's `BuildConfiguration`, falls back to the PCI provider identity,
  and merges provider startup evidence into **Debug Info…**.
- Added host models and binary checks for topology, RFE eligibility, failed
  startup state, Debug/Release separation, and macOS deployment targets.

### Release scope

- Retained experimental macOS 12 targets for Debug kext and userspace while
  keeping Release at macOS 15.5.
- Deferred DFS transmit support to a later independent milestone.

## 0.0.3 - 2026-07-31

### Scan and network discovery

- Added a fixed-size structured BSS snapshot keyed by BSSID. Hidden BSSes,
  same-name networks on different bands, security, channel, bandwidth, RSSI,
  and age are preserved without parsing formatted report text.
- Unified connected and disconnected scanning under one asynchronous
  timer-driven state machine with bounded active probes, passive DFS discovery,
  cancellation, restoration, and generation-based publication.
- Added directed discovery and **Join Other Network...** for manually entered
  SSIDs, including hidden Open and WPA2 networks.
- Added explicit connectable and DFS-required capability flags. Receive-only
  networks remain visible but cannot reach the TX path.

### Connection and credential lifecycle

- Added structured connection attempt IDs, phases, terminal results, failure
  codes, scan-time queuing, and cancellation across discovery, authentication,
  association, and WPA negotiation.
- Hardened stale attempt handling while retaining standards-compliant
  Auth/Association and EAPOL retry behavior.
- Restored complete WPA teardown between attempts, including replay, nonce,
  PTK/GTK, CAM, and remembered EAPOL state.
- Added cancellable wrong-password recovery, explicit password replacement and
  forgetting, and persistence only after successful WPA authorization.
- Added deduplicated native connection, disconnection, and failure banners.

### Application responsiveness and compatibility

- Moved structured scan snapshot retrieval and decoding off the main UI path,
  skipped unchanged generations, and guarded asynchronous completions against
  stale operations.
- Added persistent disabled presentation for hidden, DFS, and other receive-only
  BSS rows.
- Added clear loaded-driver, compatible-hardware/unloaded-kext, and unsupported
  hardware states.
- Set the application and CLI deployment target to macOS 12. Debug kext builds
  now use an experimental macOS 12 deployment target while Release remains at
  macOS 15.5. Older macOS kext operation is not yet runtime-confirmed.
- Added compatibility checks for deployment targets, weak-linked macOS 13 APIs,
  and exact `10ec:c822` matching without subsystem/revision restrictions.

### Validation and packaging

- Runtime-confirmed Debug and Release scanning, Open/WPA2 connection,
  credential recovery, notifications, sustained traffic, interface control,
  and sleep/wake on the reference system.
- Extended host models, profile checks, reproducibility gates, and the existing
  three-asset release packaging for v0.0.3.

## 0.0.2 - 2026-07-29

### Menu bar application

- Added the native `RealtekRTL8822CMenu.app` status item with operational
  state, Wi-Fi on/off control, scanning, available-network selection,
  disconnect, signal display, and status-aware menu bar icons.
- Added the project application icon and a lightweight four-level menu bar
  signal indicator sourced from received-frame RSSI. Connecting and scanning
  use an intentionally empty Wi-Fi glyph until the link is confirmed.
- Connected scans now retain recently observed BSS entries for five minutes
  instead of replacing the whole list from one short passive sweep. This avoids
  intermittent cross-band omissions without multiplying channel switches.
  Connection commands still require that the selected entry was seen during
  the last ten seconds, and a full cache evicts its oldest non-current entry.
- Menu opening shows cached results immediately and starts a background scan
  only when the previous attempt is at least 15 seconds old. Scan results are
  applied once after the sweep, even if the menu remains open, instead of
  rebuilding it for every received network. The scan item visibly changes to
  **Searching…** and rejects duplicate commands. Periodic status refreshes
  update the status icon without rebuilding an open menu.
- Removed the scan-time 20-ms channel-switch busy wait that is absent from the
  Linux RTL8822C path. Equivalent passive observation time is provided by the
  asynchronous dwell timer, and scan-only channel/TX-power diagnostics are
  suppressed.
- Reduced menu-app Keychain traffic: RSSI publication is rate-limited, session
  credentials are reused, and non-authentication failures no longer delete a
  valid saved password.
- Added a native macOS **Launch at Login** toggle without a helper daemon.
- Added secure WPA2 password prompting and per-SSID storage in the macOS user
  Keychain. Open networks connect without a credential prompt.
- Added a Debug-only diagnostic window with refresh and copy controls. The
  Release app contains neither the Debug menu item nor `Debug_*` report keys.

### Driver control boundary

- Added a fixed-size, versioned `IOUserClient` command protocol for status
  refresh, scan, connect, disconnect, and interface power state.
- Restricted the user client to the active local user and limited it to the
  explicit Wi-Fi command set; it exposes no memory mappings or arbitrary
  register access.
- Added an explicit user-disabled interface latch so BSD `IFF_UP` reconciliation
  cannot silently turn Wi-Fi back on after the menu app disables it.
- Updated `rtl8822cctl` to use the same non-root command path and added `on` and
  `off` commands.

### Stability and performance

- Preserved the Linux RTL8822C PCI queue stop/wake thresholds while separating
  temporary BEQ pressure from permanent TX preparation errors. Only real ring
  pressure is retried; invalid or no-longer-valid packets cannot poison the
  independent output queue.
- Removed the obsolete fabricated-BSSID fallback from the TX path and tightened
  command-specific user-client validation.
- Propagated scan programming failures, cancellation, and timeout states to the
  CLI and menu application instead of reporting an accepted asynchronous
  command as completed.
- Runtime-confirmed the Release candidate through scanning, WPA2 connection,
  reconnect, sustained bidirectional traffic, interface control, and
  sleep/wake with stable traffic delivery.
- Confirmed that AppleVTD/IOMMU is optional for this driver on the reference
  system. Operation was validated without IOMMU and with DMA protection
  enabled; platform policy remains user-specific.

### Build and packaging

- Added reproducible Debug and Release app bundles under `build/`, ad-hoc
  signing for local execution, app profile-separation checks, and an app-only
  GitHub Release archive. The v0.0.2 release assets comprise Release and Debug
  kext archives plus the standalone menu application archive.

## 0.0.1 - 2026-07-28

First public release for Realtek RTL8822CE `10ec:c822` on x86_64 macOS 15.

### Wireless functionality

- Added 2.4 GHz and guarded FCC/US non-DFS 5 GHz scanning and association.
- Added open and WPA2-Personal/CCMP networks with an in-driver four-way and
  group-key handshake, replay protection, CAM programming, and secure key
  teardown.
- Added HT/VHT negotiation, 20/40/80 MHz channel programming, WMM EDCA,
  firmware rate adaptation, TX/RX Block Ack, aggregation, BAR handling, and RX
  reorder.
- Added connected off-channel scanning with restoration of the home channel,
  bandwidth, filters, security state, and traffic service windows.
- Added explicit disconnect/reconnect, AP switching, stale credential removal,
  and interactive hidden password input in `rtl8822cctl`.

### Data path and performance

- Corrected RTL8822C PCI interrupt masks and implemented bounded RX polling.
- Moved output queue service off the serialized RX work loop and retained
  stalled packets in an independent bounded host queue.
- Added idempotent RX ADDBA retry handling and Linux-compatible queue stop/wake
  thresholds.
- Removed protected-frame allocation/copy from the RX hot path, added a batched
  receive packet reserve, and mapped bulk DMA payload arenas as coherent
  cacheable memory while retaining uncached hardware rings.
- Corrected 5 GHz short-slot WMM timing. Sustained traffic on the reference
  system remains responsive and performs comparably to the comparison client.

### Lifecycle and safety

- Added staged cold initialization, suspend/resume hardware restoration,
  H2C-generation reset, packet-filter restoration, and safe rollback with PCI
  bus mastering disabled before DMA-visible memory is released.
- Hardened scan, RSN, EAPOL, CCMP, descriptor, firmware, and partial-start input
  validation.
- Added deterministic key and CAM cleanup across disconnect, interface disable,
  sleep, resume failure, and shutdown.

### Build and release engineering

- Renamed the public project, kext, IOClass, bundle identifier, utility, and
  package to the RTL8822C-specific `RealtekRTL8822C` scope.
- Added strict Debug and Release profiles. Release contains no `IOLog`
  dependency, `Debug_*` IORegistry properties, or diagnostic CLI report keys.
- Added warnings-as-errors builds, host protocol models, WPA cryptographic
  vectors, ASan/UBSan checks, Linux table provenance verification, deterministic
  firmware embedding, reproducible binaries, and reproducible release archives.
- Added formal public documentation, macOS x86_64 CI, issue templates,
  contribution and security policies, firmware provenance, and complete
  third-party notices.

### Supported release boundary

- Reference hardware: RTL8822CE cut D on x86_64 macOS 15 with OpenCore. IOMMU
  state is not a driver requirement and should be selected for platform
  compatibility.
- 5 GHz TX is restricted to channels 36/40/44/48 and 149/153/157/161/165 with
  valid board EFUSE power data. DFS is not supported.
- WPA1/TKIP, WPA3/SAE, Enterprise authentication, PMF, Apple wireless services,
  Apple Silicon, and other Realtek chips are outside v0.0.1 scope.
