# Ethernet hardware acceptance

This procedure covers scan and association, queue and DMA progress, and
lifecycle behavior across 2.4 GHz HT20 and 5 GHz VHT80. For native Wi-Fi,
use the [Skywalk qualification scope](../SKYWALK.md#experimental-changes-for-v011).

See [Ethernet architecture](ARCHITECTURE.md#bluetooth-coexistence) for the
scope of Bluetooth coexistence.

Run this procedure on the exact Debug and Release artifacts intended for the
release. Record artifact hashes, macOS version, OpenCore version, PCI ID, chip
revision, IOMMU state, access-point model, channel, and bandwidth.

IOMMU state is recorded for compatibility evidence, not as a pass/fail
requirement. The reference system operates without IOMMU and with DMA
protection enabled. Use the firmware and OpenCore policy that is stable for the
complete hardware configuration.

Use Debug for internal state validation. Repeat the user-facing scenarios with
Release to confirm normal operation without diagnostic output.

## 1. Boot and initialization

After deploying the selected artifact manually:

```sh
export RTL8822CCTL="/path/to/rtl8822cctl"
"$RTL8822CCTL" version
"$RTL8822CCTL" report
```

Debug acceptance:

- version and build configuration match the selected artifact;
- `DriverBuildTargetMacOS` reports `12.0` for Debug and `15.5` for Release;
- power and interface state are active;
- firmware, EFUSE, DMA, PHY, DACK, IQK, and TXGAPK complete without failure;
- `RTL8822CRXPacketPoolStatus` reports `ready` or
  `ready-individual-fallback`; Debug records the bounded request size, ready
  count, allocator result, and smallest successful batch;
- BEQ and MGMTQ have their reviewed descriptor counts while BKQ, VIQ, and VOQ
  remain disabled because the current data path has no producer for them;
- TXDMA and TX error status are zero;
- interrupt masks are `000004fd/00000a00/00010000`;
- when MSI is available after the legacy interrupt, `Debug_MSI` identifies the
  selected messaged index and ISR/C2H counters advance during a scan.

Complete at least ten cold boots. Every boot must scan and connect without a
firmware, calibration, DMA, or interface failure. Check that the bounded
FW_READY poll completes on cold boot and on each full resume. Record the
firmware stage and rollback status if it times out.

For every qualification run, record:

```sh
"$RTL8822CCTL" availability
"$RTL8822CCTL" report
ioreg -c IOPCIDevice -r -k vendor-id
```

If initialization fails, `availability` must explicitly report that failure,
and `report` must still contain `RTL8822CStartResult`, the last stage, PCI and
subsystem identity, chip cut/topology when BAR access succeeded, and the stable
failure reason. Debug must additionally contain `RTL8822CDebugStartTrace` and
the deepest PCI/chip/EFUSE snapshot reached. A generic "kext not loaded" result
for this case blocks the release.

Also record `RTL8822CPCIELinkSpeed`, `RTL8822CPCIELinkWidth`,
`RTL8822CPCIPhyConfig`, and `RTL8822CPCIeLinkConfig`. The PHY/link values may
report `no-matching-parameters` or `nonfatal-warning`; these describe the
optional compatibility layer and are not startup success criteria. A fatal
start failure must still be reported through `RTL8822CStartResult` and its
stable failure stage.

The Debug macOS 12 deployment target is an experimental compatibility-testing
option. It links the pinned backward-compatible MacKernelSDK kmod startup
objects. Version 0.1.0 Debug and Release were validated on macOS 15.8.5
(`24H350`) and macOS 26.7.4 Tahoe (`25G429`). Earlier Ethernet releases
were validated on macOS 14. macOS 12 and macOS 13 remain experimental.

## 2. Scan and channel coverage

Verify discovery and non-zero RSSI on:

- one 2.4 GHz access point;
- one lower-band 5 GHz access point on channels 36-48;
- one upper-band 5 GHz access point on channels 149-165 where locally legal.

Use `rtl8822cctl bss` to verify that same-name BSSes remain distinct by BSSID,
hidden entries retain their channel and age, and later Probe Responses can
upgrade a hidden entry without a subsequent beacon erasing its SSID. Confirm
that the scan plan reaches channels 12/13 and 52–144 passively. Confirm
that only eligible networks are selectable. Channel 165 must remain 20 MHz.

### Experimental Ethernet DFS station matrix

Use a controlled, locally permitted access point and confirm the actual
country and indoor restrictions. Run the following with both profiles.

1. Verify the macOS region in the status output. Verify that an unknown
   region disables 5 GHz transmission using the host tests. Do not change
   the region to enable an otherwise prohibited channel.
2. Use an independent monitor or AP capture. Verify passive-only discovery
   during full, directed, connected and post-wake scans. The first Auth
   must follow the AP beacon after CAC and the station's final retune.
3. Exercise an eligible lower and upper DFS channel where legal, each at
   20, 40 and 80 MHz where supported. Check primary, center, EFUSE group,
   RF18, TXAGC readback, regulatory cap and measured radiated power. Check
   the selected BSSID when an Open or WPA2 network shares its SSID.
4. Trigger AP-managed CSA and ECSA with and without traffic and during
   scanning. Check both switch modes, zero and nonzero countdowns, a
   non-DFS destination, and a DFS destination after the AP completes CAC.
   Confirm immediate silence on the old channel and a fresh association
   with the same AP. Include delayed availability during CAC, cancellation
   and an absent destination at the 610-second DFS deadline. Record any
   interruption and DHCP recovery.
5. Withhold the destination beacon or change its security. Require silence
   and a disconnected link. Verify blocked destinations and malformed
   announcements with host fixtures. Check manual reconnect, disable,
   sleep/wake, load and non-DFS regression. A pending MAC queue that
   requires reset remains a hardware qualification failure.

Reject any result where the selected primary channel, center channel,
bandwidth, RF state, or transmit-power table does not match the access point.

## 3. Connection and security lifecycle

Test a router and an Android hotspot using `RealtekRTL8822CMenu.app`:

1. Open the menu and confirm that a cached list appears immediately.
2. Verify that a background scan starts only when the previous scan is at
   least fifteen seconds old. Watch for networks to appear before the spinner
   stops and check that an AP missed in one pass remains in the list.
3. Select the intended SSID and connect using the secure password prompt.
4. Confirm that the credential is reused from Keychain on reconnect.
5. Verify WPA2/CCMP completion, DHCP, DNS, download, and upload.
6. Disconnect and confirm the link becomes idle.
7. Reconnect without rebooting.
8. Switch directly to the other access point and repeat.
9. Enter a wrong password and verify that a cancellable replacement prompt
   appears without saving the failed credential.
10. Retry with the correct password and confirm that it is saved only after the
    successful WPA2 handshake.
11. Replace and forget the password using the gear in the Wi-Fi header.
12. Select an early 2.4 GHz or 5 GHz result while the spinner is still visible.
    Confirm scan closure precedes authentication and the sweep ends with
    `reason=connect-selected`. Repeat and cancel during discovery,
    authentication, association, and WPA negotiation.
13. Use **Join Other Network...** to discover and connect to a controlled hidden
    SSID on a supported transmit channel.
14. Confirm bounded notifications for connection, disconnection, and actionable
    failure, including a queued connection.

Repeat the connection through `rtl8822cctl connect` as a CLI fallback. Neither
the application nor CLI commands should require `sudo`.

With the AP configured for periodic group and pairwise rekeying, exercise
at least three GTK changes and two PTK changes under bidirectional traffic.
Verify unicast and multicast delivery, DHCP renewal and connected scans.
Overlap a connected scan with a PTK change. Check that output resumes when
both operations finish, including when the scan closes first. Verify that
replay counters advance normally under RX backlog across a key change.
Check delivery on both sides of the AP group-key transition. Verify retirement
of the previous slot after traffic under the new GTK or the grace timeout.
Debug should show increasing group1 and m3 counts, an authorized port and
no additional association during successful rekeying. Verify that a dropped
reply causes a bounded retry without key reinstallation. Repeat after wake,
a same-SSID BSSID change and a CSA. Redact network identifiers and never
publish credentials, key material or raw handshake captures.

Reject stale credentials, stale CAM entries, replay failures, permanent queue
stalls, TXDMA faults, or an inability to reconnect.

## 4. Connected scan

While sustained WPA2 traffic is active:

```sh
"$RTL8822CCTL" scan
"$RTL8822CCTL" report
```

Run once on 2.4 GHz and once on a VHT80 5 GHz link. Debug must show a completed
connected scan with the original primary channel, center channel, bandwidth,
primary index, receive filter, WPA state, and Block Ack sessions restored.
Traffic must resume and all rings must drain without recovery or DMA errors.

## 5. Sustained receive and system responsiveness

Generate a large inbound TCP transfer for at least fifteen minutes, followed by
a bidirectional test. During the run:

- move windows and continuously scroll;
- hold and drag using the built-in touchpad;
- repeat the same actions with a USB mouse;
- monitor throughput, CPU usage, packet loss, and UI latency.

Debug acceptance for the bounded RX poll:

- the RX packet reserve records no packet-path miss; a transient batch failure
  is acceptable only when the bounded fallback replenishes the reserve and the
  final pool remains healthy;
- the reported `max_batch` does not exceed the configured `budget`, and the
  final budget/delay values match the reviewed release source;
- sustained downlink must not exceed 254 outstanding BEQ descriptors; the
  RX-side TX-service counter must advance and a stalled queue must restart as
  soon as hardware RP frees the reviewed threshold;
- Debug must report the independent basic output queue with the reviewed
  non-zero capacity;
  `kIOReturnOutputStall` must be consumed as queue backpressure and must not
  surface to `networkQuality` or other applications as error 0x102;
- a stable AP RX Block Ack agreement must not be repeatedly stopped by ADDBA
  retries with the same dialog token and parameters; retries may increase their
  own counter but must preserve the live reorder window;
- `HIMR0=0x000004fd`; RTL8822C must not enable the RDU interrupt. A latched RDU
  status observed together with another enabled cause is diagnostic only and
  must not independently re-enter the ISR;
- `input=immediate`; interface input-queue flushing must not occur while
  hardware interrupts are masked;
- protected RX uses an immutable CCMP payload view; no per-packet CCMP
  allocation, DMA-buffer compaction, or plaintext staging copy is permitted;
- `poll_avg_us` and `poll_max_us` remain bounded and are recorded with the
  throughput result;
- polling becomes inactive after traffic stops;
- RX, management, and data rings finish synchronized;
- no RX overflow, TXDMA fault, permanent output stall, or recovery loop occurs.

Release must remain responsive under the same load and provide comparable
throughput without kernel log output or `Debug_*` IORegistry properties.
Record several consecutive upload results: a single peak is insufficient.
Record the environment and comparison client rather than treating one machine's
measured rate as a universal minimum speed.

## 6. Interface and power lifecycle

While connected:

1. Bring the BSD interface down and back up.
2. Confirm the driver remains idle until an explicit reconnect.
3. Reconnect and verify ordinary protected traffic.
4. Sleep for at least thirty seconds.
5. Wake, confirm the driver automatically verifies and reconnects to the
   pre-sleep network without user intervention, and verify DHCP, DNS, download,
   and upload.
6. Sleep while connected, power off or move out of range of the AP, wake, and
   confirm the driver transitions cleanly to idle without reporting a
   connection failure.

7. Include at least one maintenance wake recorded by `pmset -g log`. Check AP
   logs for absence of automatic probes, association and DHCP during DarkWake.
   Test a second sleep and a direct promotion to full wake. On full wake
   expect one automatic discovery, followed by one attempt if the AP is present.
8. Repeat sleep while a scan is closing, with a queued join, during Auth,
   Association and WPA. Check `ScanState` and `ConnectionResult` for stale
   activity after resume. Cancel twice and select a different network without
   restarting the app. No late callback may rejoin the cancelled target.
9. Withhold an AP response. Verify that queued scans time out within the
   16-second budget and joins within 30 seconds plus the watchdog interval.
   Verify that reason 15 preserves the Keychain item. Confirm that user Wi-Fi
   off suppresses future automatic joins. Test off/on recovery after an
   unconfirmed scan close only if the condition occurs.
10. If a hang occurs, save `rtl8822cctl report` before running `status`, then
    capture a second report after cancellation. Compare the attempt ID, phase,
    result, wake state and scan state with the system wake reason and AP log.
    `Debug_LastConnectionProgress` records the last observed attempt age,
    deferred wake, scan closure and queue pause flags in Debug builds.
    Redact identifiers before sharing.

Repeat at least ten sleep/wake cycles. Reject lost `IFF_RUNNING`, failed packet
filter restoration, stale keys, disabled PCI bus mastering after successful
resume, non-zero TXDMA status, or loss of USB/network functionality attributable
to the driver.

## 7. Release profile

With the Release kext, CLI, and menu application installed:

- `report` contains only operational user-facing fields;
- the driver IORegistry service contains no `Debug_*` properties;
- the kext emits no RealtekRTL8822C kernel log messages;
- scan, connect, traffic, connected scan, disconnect, reconnect, and sleep/wake
  work exactly as in the Debug functional run;
- the application contains no **Debug Info** item and continues to handle
  automatic/manual scans, structured BSS results, queued/cancelled connections,
  hidden-network discovery, notifications, Keychain credentials, Wi-Fi on/off,
  and errors.

## 8. Shutdown and final evidence

Shut down and reboot while connected. There must be no raw C2H/CCX console
dump, panic, or inability to scan and reconnect on the next boot.

Preserve:

- Debug reports after boot, each connection, connected scan, load, and wake;
- Release status output and IORegistry/log checks;
- menu application scan, credential, on/off, and reconnect results;
- throughput and responsiveness measurements;
- artifact hashes and the completed environment matrix.

Any unexplained timeout, DMA error, security failure, panic, permanent stall,
or reproducible system-latency regression blocks the release.
