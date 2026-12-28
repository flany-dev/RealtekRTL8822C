# Architecture

## Scope

The repository contains two macOS PCI drivers for the RTL8822CE
(`10ec:c822`). Each kext has its own bundle and claims the same PCI identity,
so a boot configuration selects one. The root source tree builds the
`IOEthernetController` driver. The `skywalk/` subtree builds the native
Wi-Fi driver for a verified macOS 15 target collection.

## Ethernet layers

### Transport-neutral core

The following modules do not include IOKit, Ethernet packet types, PCI register
access, or macOS work-loop APIs:

- `RTL8822CScanController` owns the serialized scan transaction. It validates
  channel input, drives drain/tune/dwell/home phases, bounds retries, handles
  cancellation, and calls `leave` exactly once per accepted transaction. The
  terminal `Leave` phase is asynchronous: the adapter polls firmware closure
  through `pollLeave` and output remains stopped until C2H completion or the
  bounded timeout. A failed `leave` is terminal and never resumes output.
- `RTL8822CMgmtQueue` owns MGMTQ pointer normalization, reserved-slot
  backpressure, host/hardware accounting, and Linux-aligned descriptor/BD
  encoding. It returns typed submit outcomes; only `RingFull` is retryable.
- WPA capability and crypto helpers parse/validate protocol data and perform
  WPA2 cryptographic operations without owning radio or frontend state.
- `RtwRegulatoryPolicy` and `RtwStationSpectrum.hpp` validate 5 GHz channel
  geometry, the country profile, AP constraints, RF paths, EFUSE, TXAGC and
  channel change announcements independently of IOKit.
- `RtwEthernetWpa.hpp` owns the EAPOL-Key transaction, candidate and installed
  keys, replay checks and per-TID receive counters. The controller supplies
  random bytes, CAM programming, queue control and transport callbacks.

These objects are value-oriented state machines. Callbacks are supplied by the
adapter and must not re-enter the object. The channel array and callback
contexts must outlive an active scan transaction.

### macOS PCI adapter

`RealtekRTL8822C` owns the hardware-facing callbacks and all IOKit details:

- PCI provider discovery, BAR/MMIO access, firmware, EFUSE, PHY/RF, channel
  programming, HW PTA / band-aware coexistence, and lifecycle power transitions;
- DMA allocation, IOVA mapping, cache synchronization, descriptor memory, and
  MMIO doorbells;
- BEQ, H2CQ, RX ring, and MGMTQ adapter state;
- conversion between core outcomes and driver properties, connection state, and
  queue control.

The adapter serializes MGMTQ submit, completion sampling, and live reset with
`mgmtLock`. A lifecycle reset is valid only after interrupts and producers are
quiesced; it must reset both the core accounting and hardware indices before
reprogramming the doorbell. `beqLock` remains independent because BEQ data
submission and completion have different ownership and wake thresholds.

### Ethernet frontend

The `IOEthernetController` surface owns `outputPacket`, the independent output
queue, link/medium publication, multicast filter callbacks, and the BSD-facing
interface lifecycle. It does not own scan phase transitions or MGMTQ descriptor
formatting. The connected-scan adapter pauses output during off-channel dwell
and resumes it only after home restoration and successful hardware `leave`.

The menu application and `rtl8822cctl` use the fixed-size local `IOUserClient`
protocol. They consume versioned scan snapshots and never receive register, DMA,
or memory-map access. A separate fixed-size region selector receives the
alpha2 country code from Foundation Locale in the menu app and
`CFLocaleCopyCurrent()` in the CLI without changing the legacy command record.
The kext reevaluates 5 GHz eligibility after a region change. Selector 4 adds
an optional BSSID to the v2 Connect request. The matching app uses it for
individual scan rows, including queued attempts. Legacy selectors 0–3 and
both snapshot layouts keep their ABI.

## Ethernet sleep and cancellation

The driver follows the system capability notifications described in the
[IOPM header](https://github.com/apple-oss-distributions/xnu/blob/xnu-11417.140.69/iokit/IOKit/pwr_mgt/IOPM.h)
and [IOPMrootDomain](https://github.com/apple-oss-distributions/xnu/blob/xnu-11417.140.69/iokit/Kernel/IOPMrootDomain.cpp).
The callback records graphics capability atomically. It does no hardware
work and requests no extra acknowledgment time. Device power can return
in DarkWake. Automatic scan and association wait for full wake, including a
promotion without another PCI power transition. If notification registration
fails, the driver waits for positive user activity in the power root.

Firmware readiness uses the rtw88 check_hw_ready mask and 1,000 polls
spaced by 10 microseconds. Slow resumes get up to 100 additional one-millisecond
sleeps and a final read. The scheduler can extend the elapsed time. A timeout
enters the normal failure path and leaves bus mastering disabled on rollback.

A saved link contains only a previously authorized network and its PMK for
WPA2. Sleep cancels pending user requests and clears queued credentials before
stopping timers. The saved link is armed after scan cleanup. A new attempt
requires an observation after resume with the same security. A missing AP
leaves the station idle after the directed check and one full pass.
Repeated interface enable preserves a live connection. If BSD temporarily
disables the interface during discovery or the automatic handshake, discovery
can restart once the closing scan has finished and the interface is enabled.
An explicit user cancellation or Wi-Fi off erases that profile.

Repeated cancellation leaves the firmware close timer armed. The watchdog
checks a 16-second scan budget and a 30-second total connection budget on
the serialized work loop. It also retires requests that have lost their scan
or connection phase. These bounds assume the work loop is running. An explicit
Wi-Fi off/on can reuse the hardware suspend and resume sequence for an
unconfirmed firmware close, a blocked MAC queue or a failed CAM clear.
The driver only attempts this recovery with provider power available.

## Bluetooth coexistence

The PCIe Wi-Fi driver applies band- and state-dependent PTA tables from
RTL8822C and uses the shared scoreboard during scan, association and power
transitions. RF calibration uses the firmware handshake to wait for
Bluetooth to become idle. Bluetooth uses a separate USB function and
driver. Linux-style dynamic TDMA and Bluetooth profile tracking remain
outside the Ethernet driver's scope.

## Ethernet station policy

The 5 GHz input is the system alpha2 code. A Country IE with a label such as
`US` or `DB` leaves the system alpha2 in effect. The Country IE triplets can
limit the permitted 20 MHz slots and cap power, and the Power Constraint
element can reduce that cap further. Unknown, missing and worldwide codes
disable 5 GHz transmission. The existing 2.4 GHz profile stays limited to 1–11.
The driver visits channels 52–64 and 100–144 passively even where local
rules omit a DFS flag. Regional DFS restrictions also override active probes
on other channels. NO-IR and outdoor-only rules have no TX path. Indoor-only
rules reject an AP explicitly marked outdoor. Users must verify the operating
environment.

The offline generator checks hashes of wireless-regdb da89bb8d and rtw88
a56bcd26. Supply the pinned db.txt described in the
[notices](../THIRD_PARTY_NOTICES.md). The generated header is part of the
source so ordinary builds need no network access.

~~~sh
make tables-check WIRELESS_REGDB=db.txt LINUX_RTW88=../rtw88
~~~

The policy requires a rule spanning the complete channel and all occupied
20 MHz slots. The rate table follows rtw88 phy.c and rtw8822c_table.c.
OFDM uses the primary 20, HT includes the containing 40 and VHT includes
80 MHz where applicable. Missing entries block that width. RFE 5 uses its
own table and Linux domain alternatives. Other supported boards use type 0.
The station tries narrower valid widths and verifies each programmed TXAGC
section via the report mux. For example, the US profile and FCC table allow
an 80 MHz DFS block spanning channels 100–112 with center channel 106. All
four occupied channels are subject to the selected region and AP constraints.

The station requires a fresh observation and a matching post-calibration
beacon before DFS authentication. The RX producer index captured after
calibration excludes already queued beacons from confirmation. The access
point owns CAC and radar
detection. A CSA or ECSA from the current AP pauses the independent producer
under beqLock and stops hardware queues via TXPAUSE. The driver cancels an
active scan, waits for firmware closure and observes the switch countdown.
It then listens passively on the destination and rejoins only after matching
BSSID, SSID, security and announced geometry. The firmware scan closes before
an extended passive wait. The station allows up to 610 seconds for a DFS
AP completing CAC and five seconds on other destinations. The user can
cancel either wait. A timeout never grants TX. The link drops during this
transition. A blocked destination, failed confirmation or lost DFS beacons
leave the station disconnected. Pending MAC pages keep TX paused until a
safe reset. No timed delay or unverified register write overrides this gate.

## Ethernet WPA2-Personal

Association and M2 use the same selected RSN PSK/CCMP suite. M3 must carry
a matching AP RSN and a wrapped GTK. Initial M4 is queued before installing
PTK and GTK. During pairwise rotation the established key protects replies.
The Secure bit follows hostapd PTKSTART and wpa_supplicant_send_2_of_4.
Ordinary submissions stall under beqLock until both PCI BEQ and the LOW MAC
pages drain. Only then does CAM slot 4 change. A one-second drain timeout
closes the link. Group rotation uses slots 0–3. When an AP changes slots,
the old GTK keeps its own replay counters until the first new group frame
or a five-second grace period. The watchdog invalidates the retired slot.
A same-slot replacement takes effect immediately. Repeated authenticated
messages can be answered without resetting
packet numbers. After a PTK or same-slot GTK replacement, the RX producer
index marks the end of frames potentially decrypted under the previous key.
Those frames cannot advance the replacement replay counters. Rekeying keeps
carrier, DHCP and Block Ack sessions active.
The tests use CommonCrypto to wrap synthetic AP key data and verify MICs.

## Ethernet synchronization and lifetime rules

- IOKit callbacks execute on the controller work loop unless explicitly
  delegated to the output queue or packet-pool work loop. Core callbacks are
  short and must not sleep or publish unbounded diagnostics.
- `mgmtLock` covers the complete MGMTQ transaction: hardware RP observation,
  slot selection, descriptor construction, DMA synchronization, host pointer
  update, and doorbell write. It also covers live accounting reset.
- `beqLock` covers BEQ software indices, descriptor-to-doorbell submission, and
  completion accounting. It must not cover property publication or blocking
  waits.
- DMA-visible memory is not released until interrupts are masked and PCI bus
  mastering is disabled. Resume reprograms rings before enabling interrupts.
- The adapter must cancel an active scan before stop, suspend, disconnect, or
  interface disable. A stale timer may publish no second cleanup operation.
- `Release` excludes `IOLog`, `Debug_*` properties, and packet-path diagnostic
  report requests through the existing profile checks.

## Skywalk layers and build boundary

`RTL8822CSkywalk` owns PCI, DMA rings, firmware, PHY, scanning, and station
lifecycle. `RTL8822CSkywalkInterface` connects those operations to the
native `IO80211InfraProtocol` and Skywalk packet queues. The native WLAN
work queue owns scan and join transitions. The Skywalk work loop services
packet queues and schedules receive work. Retain their ordering and the
native scan completion contract when changing either layer.

The root Makefile links the transport-neutral modules into the Ethernet
kext and delegates the native build to `skywalk/` with the same pinned
firmware input. The native builder derives ABI declarations from the selected
Boot Kernel Collection, verifies the linked bundle and writes a target
manifest. It publishes host bundles beside Ethernet in `build/Debug` and
`build/Release`. Offline bundles stay under `build/targets/`.
PCI mapping, ring ownership and lifecycle are implemented within each driver.
See the [Skywalk build guide](../skywalk/docs/BUILD.md) for target selection.

## Current validation boundary

Host scan/MGMTQ/coex models, profile separation, and build checks cover the core
contracts alongside the hardware acceptance procedure in
`docs/HARDWARE_ACCEPTANCE.md`. The driver configures Linux-aligned static HW
PTA and band-aware BT coexistence from EFUSE while releasing control when Wi-Fi
is disabled or suspended; dynamic TDMA and Bluetooth profile tracking remain
unimplemented. The
[Skywalk guide](../SKYWALK.md) records hardware qualification for the native
kext and the limits of the tested configuration.
