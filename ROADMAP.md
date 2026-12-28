# RealtekRTL8822C Roadmap

## v0.1.2

### Ethernet

- **2.4 GHz radio and regulatory policy.** Enable active operation on channels
  12 and 13 where the local rules permit it. Qualify 2.4 GHz HT40 and apply
  a complete regional transmit-power calculation for this band. Add SAR
  limits and dynamic PHY tracking, including temperature correction and
  carrier frequency offset (CFO) compensation.
- **Protected Management Frames (PMF).** Negotiate PMF and validate protected
  management-frame handling on networks where PMF is optional or required.

### Skywalk

- **DFS.** Support station operation on eligible DFS channels, with passive
  discovery, region and power checks, and AP-directed channel switches.
  The access point performs CAC and radar detection.
- **System compatibility.** Broaden testing across macOS builds, board and RF
  configurations, and power transitions. Keep the native ABI and recovery
  checks for each supported target.

## v0.1.3

### Ethernet

- **WPA2-Enterprise and WPA1-Personal.** Implement 802.1X/EAP authentication
  and credential handling for WPA2-Enterprise. Add WPA1-Personal with
  validated cipher suites and explicit selection on mixed networks.
- **Transmit path.** Use separate hardware queues for the four WMM access
  categories. Support TX Block Ack across multiple TIDs and TX A-MSDU.
  Complete the aggregation and PHY parameter configuration.

### Skywalk

- **Native capability reporting.** Verify which adapter capability flags
  macOS queries and publish the ones the hardware and driver can fulfill.
  Connect additional hardware features to the corresponding native macOS
  interfaces and verify their behavior through the system Wi-Fi stack.

## Later work

- Evaluate a macOS 26 Skywalk port that can run without OCLP.
- Implement WPA3-Personal/SAE with PMF and validate transition-mode handling.
- Extend the hardware qualification matrix across supported boards, macOS
  builds, channel widths, and power states.
- Share common radio inputs and descriptor encoding where the drivers have
  equivalent contracts. Tie register definitions to the pinned rtw88 source.

## Released versions

### v0.1.1

Ethernet supports DFS station operation and WPA2-Personal/CCMP key rotation.
The menu app supports live scanning, network filtering, and passive refresh.
Skywalk 0.0.2 supports WPA2-Personal and non-DFS 5 GHz through the macOS Wi-Fi
interface. See the [release notes](RELEASE_NOTES.md) for validation scope
and the [changelog](CHANGELOG.md) for the full changes.

### v0.0.1 - complete

- RTL8822CE `10ec:c822` firmware, EFUSE, calibration, PCI/DMA, interrupt, and
  lifecycle initialization.
- Open and WPA2-Personal/CCMP operation on 2.4 GHz and guarded non-DFS 5 GHz.
- HT/VHT, WMM, TX/RX Block Ack, aggregation, RX reorder, sustained traffic,
  connected scanning, reconnect, interface lifecycle, and sleep/wake.
- Strict Debug/Release separation, host models, sanitizers, provenance checks,
  reproducible builds, and public release packaging.

### v0.0.2 - complete

- Native macOS menu bar application and signal-aware status icon.
- Non-root scan, connect, disconnect, and Wi-Fi on/off controls through a
  narrow versioned `IOUserClient`.
- WPA2 Keychain integration and Launch at Login.
- Responsive connected scanning, stable sustained traffic, and Release-profile
  lifecycle validation.

### v0.0.3 - complete

Version 0.0.3 focuses on scan/connection stability and compatibility:

- BSSID-preserving structured scan snapshots with visible and hidden BSSes kept
  distinct across bands and security configurations.
- One asynchronous scan engine for connected and disconnected operation,
  bounded active probes, passive DFS discovery, and generation-based menu
  updates outside the main UI path.
- Manual hidden-network entry and directed discovery.
- Machine-readable connection attempts, queuing behind scans, cancellation,
  precise failure handling, and complete WPA state cleanup between retries.
- Corrected-password recovery, explicit replacement/forget actions, and
  Keychain persistence only after a successful WPA2 handshake.
- Deduplicated native connection, disconnection, and failure notifications.
- Explicit receive-only/DFS channel presentation instead of unsafe association
  attempts.
- macOS 12 deployment targets for the menu application and CLI. The Debug kext
  also has an experimental macOS 12 deployment target for compatibility
  testing. Runtime confirmation for macOS 14 was added later in v0.0.5.
  Release remains built with the macOS 15.5 target.
- Exact RTL8822CE `10ec:c822` matching without subsystem-vendor, laptop-model,
  or PCI-revision restrictions.
- Debug and log-free Release hardware validation, including scan, WPA2,
  sustained traffic, interface control, and sleep/wake.

### v0.0.4 - released

Version 0.0.4 expands hardware and system compatibility without changing the
established channel policy:

- persist a bounded initialization result, stage, PCI identity, silicon cut,
  RF-path topology, RFE option, and failure reason on the PCI provider when the
  controller cannot finish `start()`;
- expose a deeper Debug-only startup trace, PCI/chip snapshot, and selected
  EFUSE/RFE evidence without relying on unavailable kernel logs;
- distinguish unsupported hardware, an unloaded kext, a failed initialization,
  and a ready controller in the CLI and menu application;
- remove subsystem, PCI revision, 2T2R, cut-D-only, and reference-board PCIe
  policy assumptions from eligibility and initialization paths;
- follow Linux RTL8822C handling for cut D+, 1T1R/2T2R topology, RFE 5, RFE 6,
  and restoration of host PCIe policy;
- retain a start-only, bounded Release report and compile deeper diagnostics out
  of Release so the normal packet path has no additional reporting cost;
- retain macOS 12 deployment targets for Debug kext and userspace, with macOS
  12-14 runtime status still evidence-gated at the time of release, and
  use the pinned backward-compatible MacKernelSDK kmod startup objects;

The reference cut-D system completed the v0.0.4 release acceptance matrix on
macOS 15. The same reference hardware later completed Debug and Release
validation on macOS 14 as part of v0.0.5.

### v0.0.5 - released

Version 0.0.5 reduces startup allocation pressure and removes Release-only
diagnostic overhead:

- build the initial RX mbuf reserve in adaptive batches with a bounded
  individual-allocation fallback and provider-resident failure evidence;
- remove unused BKQ, VIQ, and VOQ DMA rings and payload arenas;
- restrict raw 802.11 submission to the implemented MGMTQ contract;
- compile CCX requests, C2H diagnostic parsing, raw RX formatting, and
  management register snapshots out of Release;
- retain the complete diagnostics in Debug without adding Release packet-path
  publication;
- runtime-confirm both Debug and Release on the reference RTL8822CE cut D
  hardware under macOS 14 Sonoma and macOS 15.

### v0.0.6 - released

Version 0.0.6 corrects scan, connection, and protocol behavior while creating
modular boundaries for later driver development. It uses the
`IOEthernetController` frontend.

- extract the asynchronous scan state machine from the monolithic controller;
- align scan transitions with Linux for firmware notification, DIG, channel,
  receive filtering, datapath pause/resume, and lifecycle cleanup;
- isolate MGMTQ ownership, pointer normalization, backpressure, retry, and
  lifecycle recovery behind transport-neutral interfaces;
- define and document reusable hardware, protocol, and transport boundaries
  while retaining the working `IOEthernetController` implementation;
- prepare DFS infrastructure: a bounded regulatory-policy core, a handoff for
  the region selected in macOS Language & Region, and explicit channel and
  transmit-power policy interfaces;
- keep DFS channels receive-only throughout v0.0.6; this milestone does not
  enable DFS transmission;
- audit Bluetooth coexistence, band-switch, power-save, PCI, interrupt, and
  firmware interactions while retaining the proven WLAN grant baseline; dynamic
  Bluetooth arbitration and a Bluetooth data path remain out of scope;
- parse mixed WPA/WPA2 capability sets without selecting an unsafe suite, and
  preserve old scan-snapshot compatibility while reporting unsupported security
  explicitly to newer clients;
- add automatic post-sleep network reconnection with presence and security
  verification before attempting association;
- update the CLI, menu application, architecture documentation, and hardware
  acceptance procedures;
- close the code, build, and hardware acceptance gates for the scan, lifecycle,
  security-reporting, Bluetooth-interaction, and Ethernet changes.

The supported security mode remains WPA2-Personal with RSN-CCMP pairwise and
group ciphers. WPA1/TKIP, WPA2-Enterprise, and WPA3 remain unsupported. The
system region is a user-selected policy input and does not verify the computer's
physical jurisdiction.

### v0.1.0 - released

Version 0.1.0 adds `RTL8822CSkywalk.kext` alongside the existing
`IOEthernetController` driver. Skywalk supports native Wi-Fi, passive
discovery, and Open 2.4 GHz HT20 station operation. Its Debug and Release
binaries are qualified on macOS 15.8.5 (`24H350`). Build tooling selects
and validates the destination ABI. See the [Skywalk guide](SKYWALK.md).

## Release rule

A capability is supported only when implementation, automated checks, hardware
evidence, documentation, and limitations agree. Unverified behavior remains
experimental until that evidence exists.
