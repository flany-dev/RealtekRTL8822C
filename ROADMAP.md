# RealtekRTL8822C Roadmap

This roadmap describes public release scope. Detailed development history and
machine-specific diagnostic evidence are intentionally excluded.

Last updated 2026-12-27.

## v0.0.1 - complete

- RTL8822CE `10ec:c822` firmware, EFUSE, calibration, PCI/DMA, interrupt, and
  lifecycle initialization.
- Open and WPA2-Personal/CCMP operation on 2.4 GHz and guarded non-DFS 5 GHz.
- HT/VHT, WMM, TX/RX Block Ack, aggregation, RX reorder, sustained traffic,
  connected scanning, reconnect, interface lifecycle, and sleep/wake.
- Strict Debug/Release separation, host models, sanitizers, provenance checks,
  reproducible builds, and public release packaging.

## v0.0.2 - complete

- Native macOS menu bar application and signal-aware status icon.
- Non-root scan, connect, disconnect, and Wi-Fi on/off controls through a
  narrow versioned `IOUserClient`.
- WPA2 Keychain integration and Launch at Login.
- Responsive connected scanning, stable sustained traffic, and Release-profile
  lifecycle validation.

## v0.0.3 - complete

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

## v0.0.4 - released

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

## v0.0.5 - released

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

## v0.0.6 - released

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

## v0.1.0 - released

Version 0.1.0 adds `RTL8822CSkywalk.kext` alongside the existing
`IOEthernetController` driver. Skywalk supports native Wi-Fi, passive
discovery, and Open 2.4 GHz HT20 station operation. Its Debug and Release
binaries are qualified on macOS 15.8.5 (`24H350`). Build tooling selects
and validates the destination ABI. See the [Skywalk guide](SKYWALK.md).

## v0.1.1 - release candidate

Skywalk 0.0.2 implements WPA2-Personal/CCMP, non-DFS 5 GHz, HT20/40,
VHT20/40/80, connected scanning, native country changes and a configurable
fallback on macOS 15. Earlier Debug builds joined WPA2 on both bands and
carried protected 2.4 GHz traffic at HT40. A boot without a country request
exposed a pre-authentication rejection on channel 40. The fix now has host
coverage. Verify both profiles on hardware with DHCP, bidirectional traffic,
GTK rotation and a return to Open 2.4 GHz after a band change. See the
[Skywalk test matrix](SKYWALK.md#experimental-changes-for-v011).

## Later work

### Skywalk on macOS 26

Port Skywalk to macOS 26 if native Wi-Fi can work without OCLP. Feasibility
of that configuration remains unverified.

### DFS support for station mode

Planned DFS support covers the STA/client role. Skywalk can use the Wi-Fi
country supplied by Apple80211. The Ethernet frontend still needs a source
for local regulatory policy.

- implement country-specific channel, transmit, and power-limit policy with
  fail-closed behavior for an unavailable or unsupported region;
- enable DFS-channel association and transmission only when the regional policy,
  board calibration, channel width, and rate-specific power profile all validate;
- keep DFS scanning passive and apply the same policy to discovery, connection,
  channel changes, and ongoing transmit;
- follow the access point's Channel Switch Announcement and stop transmitting
  or disconnect when a destination channel cannot be used safely;
- validate DFS-channel operation, channel-switch behavior, and non-DFS
  regression on hardware.

In STA/client mode, the access point is responsible for CAC and radar detection
before and during its DFS operation. The client does not implement AP-mode CAC,
radar sensing, or channel evacuation; it must honor the AP's channel-switch
announcement and cease operation when policy or channel state is invalid. Users must check that the active regulatory profile matches their location. AP-mode DFS is not included.

### Expanded Wi-Fi security

- implement WPA1-Personal with only cipher suites that pass hardware and
  security validation; include TKIP only if the RTL8822C path supports it safely;
- implement WPA2-Enterprise/802.1X authentication and credential handling;
- implement WPA3-Personal/SAE with required Protected Management Frames;
- handle mixed transition advertisements without silently downgrading security;
- add protocol fixtures, negative tests, and hardware acceptance for each
  supported authentication and cipher combination.

Unsupported or unvalidated cipher suites remain explicitly unavailable; WEP and
security downgrade behavior are not part of this milestone.

### Maintenance and hardware coverage

- Share identical radio inputs and independently testable descriptor encoding
  where both drivers have equivalent contracts.
- Fix reproduced compatibility and stability problems and retain regression
  coverage for the Ethernet driver.
- Continue replacing register literals with named definitions tied to the
  pinned Linux rtw88 reference.
- Expand supported macOS, board, bandwidth, interrupt, and lifecycle coverage
  based on runtime evidence.

## Release rule

A capability is supported only when implementation, automated checks, hardware
evidence, documentation, and limitations agree. Unverified behavior remains
experimental until that evidence exists.
