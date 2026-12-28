# RealtekRTL8822C

RealtekRTL8822C is an x86_64 macOS PCIe driver for the Realtek RTL8822CE
(`10ec:c822`). The **v0.1.1 release candidate** includes two drivers for the same PCI device.

- **Ethernet** (`RealtekRTL8822C.kext`) presents an `IOEthernetController`
  interface and uses `RealtekRTL8822CMenu` and `rtl8822cctl` for Wi-Fi
  control.
- **Skywalk** (`RTL8822CSkywalk.kext` version `0.0.2`) uses the native
  macOS Wi-Fi interface and system menu. This build targets macOS 15.8.5
  Sequoia (`24H350`). It adds WPA2-Personal with CCMP, non-DFS 5 GHz,
  HT20/40, VHT20/40/80 and connected scans. Earlier Debug builds joined
  WPA2 on both bands and carried 2.4 GHz traffic at HT40. The latest
  regional fallback and 5 GHz wide operation still need hardware testing.
  The reference installation runs with SIP enabled and requires no root
  patches or OpenCore Legacy Patcher (OCLP).

Enable only one driver for the device in a boot configuration.

**Check the Skywalk Wi-Fi country before use.** Apple80211 country requests take
priority. If macOS sends none, Skywalk uses the build setting, then a known
board country and finally US. Outside the US, build for the country of use,
for example `make -j4 all SKYWALK_REGION=RU` for Russia. Use
`SKYWALK_REGION=00` for a restrictive fallback. Observe indoor and power
limits. See the [Skywalk guide](SKYWALK.md#experimental-changes-for-v011).

## Ethernet support

Both v0.1.0 Ethernet profiles were validated on macOS 15.8.5 Sequoia
(`24H350`) and macOS 26.7.4 Tahoe (`25G429`).
Previous Ethernet releases were also validated on macOS 14 Sonoma.
AppleVTD/IOMMU is optional. The Ethernet path has been validated with DMA
protection enabled and no IOMMU.

Hardware-confirmed functionality includes:

- structured active/passive scanning across 2.4 GHz and 5 GHz, with unsupported
  transmit channels shown explicitly as receive-only;
- open and WPA2-Personal/CCMP association;
- DHCP, DNS, and sustained bidirectional IP traffic;
- HT and VHT operation, WMM, TX/RX Block Ack, aggregation, and RX reorder;
- 20 MHz and VHT80 links, including lower and upper 5 GHz operation;
- disconnect, reconnect, AP switching, interface down/up, and sleep/wake
  recovery;
- connected off-channel scanning with restoration of the active link;
- hidden-network directed discovery, queued/cancellable connection attempts,
  credential recovery, and native link notifications;
- separate diagnostic Debug and log-free Release profiles.

The [hardware acceptance procedure](docs/HARDWARE_ACCEPTANCE.md) describes
the Ethernet qualification matrix.

## Ethernet channel policy and limitations

**Experimental in v0.1.1.** Ethernet can join Open and WPA2-Personal/CCMP
networks on eligible DFS channels in station mode. The access point handles
radar detection and channel availability checks. The station scans passively,
waits for a matching beacon after tuning, and stops transmission on a channel
switch announcement. Following a switch requires a new association and can
interrupt traffic while the AP completes its channel check.

The Ethernet driver defers automatic reconnection during macOS maintenance
wakes. You can cancel a pending join or select another network directly.
A WPA2 connection and sustained traffic were verified on DFS channel 52 at
80 MHz in development, and ordinary sleep/wake recovery was verified. Channel
switches, radiated power, key rotation and the release binaries still need
hardware qualification.

Set **System Settings → General → Language & Region → Region** to the country
of operation. The Ethernet app and CLI pass this setting to the kext. It cannot
verify the physical location or whether the computer is indoors. Respect local
indoor and power limits. An unknown or missing region leaves all 5 GHz channels
receive-only. Channels 1–11 retain the previous 2.4 GHz policy. Channels 12 and
13 remain passive. A region change disconnects an active 5 GHz link. The
country label broadcast by an access point leaves the macOS region in effect.
Advertised channel coverage and power limits can further restrict that link.

The driver checks the entire occupied bandwidth, local rules, AP power
constraints, board calibration and per-rate limits. See the
[Ethernet architecture](docs/ARCHITECTURE.md#ethernet-station-policy) and
[hardware acceptance procedure](docs/HARDWARE_ACCEPTANCE.md).

Unsupported features include

- AP operation, local radar sensing and AP-mode CAC
- WPA1/TKIP, WPA3/SAE, Enterprise authentication, and required PMF;
- Apple's own Wi-Fi menu integration, IO80211 integration, AirDrop, and AWDL;
- Apple Silicon or Realtek devices other than RTL8822CE `10ec:c822`;
- automatic installation or modification of an OpenCore configuration.

HT40/VHT40 selection is implemented, but the published reference matrix is
centered on hardware-confirmed 20 MHz and VHT80 links. Unvalidated AP, macOS,
and bandwidth combinations remain experimental.

## Build

Requirements:

- macOS Command Line Tools with a macOS 15.5 or newer SDK;
- an x86_64 target;
- Acidanthera MacKernelSDK, pinned as a Git submodule at `MacKernelSDK/`;
- the pinned `firmware/rtw8822c_fw.bin` included in this repository;
- Python 3 and access to the target Boot Kernel Collection for Skywalk.

```sh
git submodule update --init
make clean
make -j4 all
```

The default build targets the current macOS system for Skywalk and puts both
kexts in each profile directory:

- `build/Debug/` contains `RealtekRTL8822C.kext`,
  `RTL8822CSkywalk.kext` and `rtl8822cctl`.
- `build/Release/` contains both kexts, `rtl8822cctl` and
  `RealtekRTL8822C.dSYM`.
- `build/app/RealtekRTL8822CMenu.app` (the single runtime-profile-aware app).

Run `make debug` or `make release` for one profile, or `make ethernet` for
the Ethernet build on its own.

Debug publishes `Debug_*` operational state plus deep `RTL8822CDebug*` startup
diagnostics. The single distributed menu app discovers the kext profile at
runtime: it shows **Debug Info** for a loaded Debug kext and **Fail Info…** for
a failed Debug start, reading the latter from the PCI provider without a
controller service. Release retains only a bounded start-time compatibility
result, so both diagnostic buttons stay hidden for a Release kext. Neither
profile relies on `IOLog`, and no v0.0.5
compatibility property is updated from the packet path. Automated binary checks
enforce this boundary.

The application and CLI use a macOS 12 deployment target. The Ethernet Debug
kext also targets macOS 12 for compatibility testing and links the pinned
MacKernelSDK startup objects. The Ethernet Release kext targets macOS 15.5
at build time. Ethernet runtime validation on macOS 14 applies to earlier
releases. macOS 12 and macOS 13 remain experimental.

Deployment is deliberately outside the build system. Copy the selected kext
and utility manually to the locations used by your boot configuration. Keep a
known-bootable EFI backup before replacing a kernel extension.

## Skywalk on a different macOS build

This Skywalk release was developed exclusively for macOS 15. A macOS 26
port is planned if it can run without OCLP. That feasibility is still
unverified.

Rebuild Skywalk for the destination after every macOS update. On the
destination system, use `make skywalk`. To build for a mounted installation,
use `make skywalk TARGET_ROOT="/path/to/target"`. The builder verifies the
destination's Boot Kernel Collection before producing a kext. See the
[Skywalk guide](SKYWALK.md) for SDK inputs, detached collections, and
diagnostics.

## Release packaging

The five planned archives are listed in the
[release notes](RELEASE_NOTES.md). Ethernet users can also use the
standalone menu app. The Skywalk archives are built for macOS 15.8.5
(`24H350`).

With the [Skywalk build inputs](SKYWALK.md#build-inputs) configured on the
qualified target, `make release-assets` runs both verification suites and
stages the GitHub Release ZIPs and SHA-256 checksums in
`build/release-assets/`. It accepts the standard US Skywalk fallback. Regional
builds stay local. The Ethernet verification gate used by GitHub
Actions (`make release-check`) also needs the pinned Linux rtw88 checkout
listed in [firmware provenance](firmware/README.md). This checkout is used
to verify the register tables and is optional for building the kexts.

## Runtime control

Launch `RealtekRTL8822CMenu.app` for menu bar scanning, connection,
disconnect, and Wi-Fi on/off control. WPA2 credentials are stored in the user
Keychain. Driver commands use a narrow local-user `IOUserClient` and do not
require `sudo`.

If initialization fails, the app and `rtl8822cctl availability` report that
state separately from an unloaded kext. `rtl8822cctl report` then reads the
postmortem directly from the surviving `IOPCIDevice`; the Debug build includes
the deeper startup trace and selected EFUSE/RFE evidence.

Run `rtl8822cctl help` for the command list. Interactive `connect` prompts for a
password without echoing it or placing it in shell history. See the
[menu app reference](docs/MENU_APP.md),
[command reference](docs/RTL8822CCTL.md) and the repeatable
[hardware acceptance procedure](docs/HARDWARE_ACCEPTANCE.md).

## Project documents

- [Roadmap](ROADMAP.md)
- [Changelog](CHANGELOG.md)
- [Release notes](RELEASE_NOTES.md)
- [Contributing](CONTRIBUTING.md)
- [Security policy](SECURITY.md)
- [Third-party notices](THIRD_PARTY_NOTICES.md)
- [Firmware provenance](firmware/README.md)

## Licence

Project code is BSD-3-Clause. Linux rtw88-derived material retains Realtek's
copyright and uses the BSD-3-Clause option of its upstream dual licence. The
unmodified RTL8822C firmware is redistributed under the included Realtek
firmware licence. See [Third-party notices](THIRD_PARTY_NOTICES.md) for exact
provenance and the firmware patent-grant limitation relevant to macOS use.
