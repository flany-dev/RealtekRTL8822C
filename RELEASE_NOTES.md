# RealtekRTL8822C v0.1.1 release candidate

This update focuses on Skywalk 0.0.2 for the x86_64 Realtek RTL8822CE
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
after macOS updates. See the [Skywalk guide](SKYWALK.md) and
[validation record](skywalk/docs/INTEGRATION_AUDIT.md).

## Ethernet

Ethernet driver behavior remains unchanged from v0.1.0.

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
