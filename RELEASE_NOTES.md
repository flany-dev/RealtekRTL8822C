# RealtekRTL8822C v0.1.0

This release adds native Wi-Fi through Skywalk alongside the Ethernet driver
for the x86_64 Realtek RTL8822CE (`10ec:c822`). Enable one driver for this
device in each OpenCore configuration.

## Downloads

| Archive | Contents |
| --- | --- |
| `RealtekRTL8822C-0.1.0-Release.zip` | Ethernet kext |
| `RealtekRTL8822C-0.1.0-Debug.zip` | Ethernet Debug kext and matching `rtl8822cctl` |
| `RealtekRTL8822CMenu-0.1.0.zip` | Ethernet menu bar application |
| `RTL8822CSkywalk-0.0.1-24H350-Release.zip` | Native Skywalk kext for macOS 15.8.5 (`24H350`) |
| `RTL8822CSkywalk-0.0.1-24H350-Debug.zip` | Native Skywalk Debug kext for the same target |
| `SHA256SUMS.txt` | SHA-256 checksums for the five ZIPs |

## Skywalk

Skywalk publishes a native interface in macOS Wi-Fi settings. It supports
passive scanning and Open infrastructure networks on 2.4 GHz channels 1–11
at HT20, with WMM, Block Ack, and bidirectional IP traffic. Both profiles
were validated on macOS 15.8.5 (`24H350`). Rebuild the kext against the
destination Boot Kernel Collection after any macOS update. WPA, 5 GHz,
roaming, and Wake on WLAN are outside this release's scope. Full Wi-Fi radio
recovery under load and system sleep/wake remain unverified.
[Skywalk guide](SKYWALK.md)

## Ethernet

- Uses static hardware PTA and band-aware Bluetooth coexistence. Dynamic
  TDMA and Bluetooth profile tracking remain outside this release's scope.
- Prefers MSI and falls back to a legacy PCI interrupt if MSI registration fails.
- Adjusts scan dwell and distinguishes retransmitted RX ADDBA requests from
  new agreements with a different starting sequence.
- Supports Open and WPA2-Personal/CCMP across 2.4 GHz and the guarded
  non-DFS 5 GHz channels. DFS channels remain receive-only.

The maintainer tested both v0.1.0 Ethernet profiles on macOS 15.8.5
(`24H350`) and macOS 26.7.4 Tahoe (`25G429`).
The [README](README.md) lists channel and compatibility limits.

## Build and installation

The root build puts both kexts in each Debug and Release output directory.
MacKernelSDK is pinned as a Git submodule. Skywalk's WLAN declarations
are part of the project and the builder verifies the destination ABI
against its Boot Kernel Collection.

Install the selected kext manually and reboot using its matching OpenCore
entry. Keep a bootable fallback configuration. The Ethernet menu app is
ad-hoc signed.
