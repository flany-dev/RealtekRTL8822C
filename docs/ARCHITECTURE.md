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
- RtwRegulatoryPolicy owns the bounded country/power-domain and DFS-region
  handoff used to prepare later regulatory support. It keeps country-to-power
  mapping separate from DFS channel classification, treats macOS Language &
  Region as user policy input, and fails closed for unknown or worldwide (00)
  profiles. Its current evaluation never authorizes TX; DFS channels remain
  receive-only until a later milestone supplies validated board/rate power data
  and the STA channel-switch behavior. A dedicated fixed-size local-user
  selector receives the system alpha2 code without changing the legacy command
  record; the bridge sources it from CoreFoundation locale APIs.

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
The kext stores the supplied code and its bounded policy lookup result;
unsupported codes remain visible and do not fall back to another country. The
current TX implementation does not consume this handoff.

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
