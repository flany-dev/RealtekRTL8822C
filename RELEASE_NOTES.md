# RealtekRTL8822C v0.1.1 release candidate

This update includes Ethernet 0.1.1 and Skywalk 0.0.2 for the x86_64 Realtek RTL8822CE
(`10ec:c822`). Enable one driver for this device in each OpenCore
configuration. Hardware qualification is still in progress.

## Planned archives

| Archive | Contents |
| --- | --- |
| `RealtekRTL8822C-0.1.1-Release.zip` | Ethernet kext |
| `RealtekRTL8822C-0.1.1-Debug.zip` | Ethernet Debug kext and matching `rtl8822cctl` |
| `RealtekRTL8822CMenu-0.1.1.zip` | Ethernet menu bar application |
| `RTL8822CSkywalk-0.0.2-24H350-Release.zip` | Native Skywalk kext for macOS 15.8.5 (`24H350`) |
| `RTL8822CSkywalk-0.0.2-24H350-Debug.zip` | Native Skywalk Debug kext for the same target |
| `SHA256SUMS.txt` | SHA-256 checksums for the five ZIPs |

## Skywalk

- Join Open and WPA2-Personal networks through macOS Wi-Fi settings. The
  driver checks the RSN selection, installs CCMP keys, handles GTK updates
  and reports a password-related timeout to the native supplicant UI.
- Connect on eligible 2.4 GHz and non-DFS 5 GHz channels. The station
  negotiates HT20/40 or VHT20/40/80 with up to two streams. Rate reporting
  comes from the firmware. The PHY rate and application throughput differ.
- Scan while connected. Short visits alternate with service on the home
  channel. Cached observations remain visible for up to 90 seconds and older
  candidates need fresh confirmation before a join.
- Fix a channel 40 refusal before authentication when macOS determined a
  country without passing it to the driver. Native country updates take
  precedence. Without an update, Skywalk uses `SKYWALK_REGION`, a recognized
  board country or finally US. **Build for the operating country** if it
  differs from the fallback. Explicit `00` limits TX to channels 1–11.

On `24H350`, earlier Debug builds connected on both bands at HT20 and
carried WPA2 traffic at HT40 on 2.4 GHz. The corrected 5 GHz path, VHT80,
rekeying under load, power cycles and sleep/wake need hardware validation.
DFS TX, required PMF, Enterprise authentication, WPA3 and roaming remain
outside this version. Rebuild for the destination Boot Kernel Collection
after macOS updates. See the [Skywalk guide](SKYWALK.md).

## Ethernet

The following Ethernet changes are experimental until both profiles pass the
[hardware matrix](docs/HARDWARE_ACCEPTANCE.md).

- Use the macOS Language & Region setting for 5 GHz channel and power limits.
  An unknown region blocks 5 GHz TX. Check the region and indoor restrictions
  before use.
- Join an eligible DFS access point after passive confirmation and follow
  a channel change by reassociating with the same BSSID. Traffic pauses while
  the driver verifies the destination. The AP handles CAC and radar detection.
- Rotate WPA2-Personal/CCMP pairwise and group keys. Retry authenticated key
  messages without reinstalling an existing key. Select the intended BSSID
  from the matching menu app when several radios share a network name.
- Wait for full wake before automatic reconnection. Cancel an attempt or
  choose another network directly from the menu. A Wi-Fi off/on cycle can
  reinitialize hardware after a firmware scan timeout.
- Show networks as they are discovered and let them be selected before the
  sweep completes. The open menu requests a passive scan every 15 seconds
  when Wi-Fi is available. Networks age out after two completed sweeps
  without an observation. New and missing rows animate inside a scrollable
  list with a stable window size. The eye control toggles hidden and
  unsupported networks. WPA passwords are saved after a successful handshake.
- Send EAPOL at a fixed legacy rate and include EAPOL transmit reports in
  Debug. Preserve the station address across wake, including when an erased
  EFUSE address required a locally administered address at startup.
- Handle standard-length Block Ack teardown frames and preserve an active
  receive agreement if retransmitting an ADDBA response fails.

Both v0.1.1 Ethernet profiles were tested on macOS 15.8.5 (`24H350`) and
macOS 26. On `24H350`, Debug completed WPA2, carried protected traffic on
DFS channel 52 at VHT80, and restored the same channel and width after a
connected passive scan. Ordinary sleep/wake was verified separately in
development. CSA/ECSA under load, measured RF power, and rekey qualification
remain pending.

The previous Ethernet baseline includes these features.

- Uses static hardware PTA and band-aware Bluetooth coexistence. Dynamic
  TDMA and Bluetooth profile tracking remain outside this release's scope.
- Prefers MSI and falls back to a legacy PCI interrupt if MSI registration fails.
- Adjusts scan dwell and distinguishes retransmitted RX ADDBA requests from
  new agreements with a different starting sequence.
- Supports Open and WPA2-Personal/CCMP across 2.4 GHz and the guarded
  non-DFS 5 GHz channels.

Both v0.1.0 Ethernet profiles were validated on macOS 15.8.5
(`24H350`) and macOS 26.7.4 Tahoe (`25G429`).
The [README](README.md) lists channel and compatibility limits.

## Build and installation

The root build puts both kexts in each Debug and Release output directory.
MacKernelSDK is pinned as a Git submodule. Skywalk's WLAN declarations
are part of the project and the builder verifies the destination ABI
against its Boot Kernel Collection.

Install the selected kext manually and reboot using its matching OpenCore
entry. Keep a bootable fallback configuration. Use the matching Ethernet
menu app or CLI to select networks and pass the macOS region to the kext.
The menu app is ad-hoc signed. Verify downloads with
`shasum -a 256 -c SHA256SUMS.txt`.
