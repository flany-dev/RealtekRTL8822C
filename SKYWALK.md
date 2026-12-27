# RTL8822CSkywalk

`RTL8822CSkywalk.kext` is the native Wi-Fi option introduced in
RealtekRTL8822C v0.1.0. The development bundle version is `0.0.2` and its ID is
`org.flanydev.driver.RTL8822CSkywalk`. It presents the Realtek RTL8822CE
(`10ec:c822`) through macOS's installed `IO80211Family` and
`IOSkywalkFamily`. Wi-Fi control and network selection use the system menu
and settings. `RealtekRTL8822CMenu` and `rtl8822cctl` are for the Ethernet
kext.

## Experimental changes for v0.1.1

RealtekRTL8822C v0.1.1 includes Skywalk 0.0.2 for macOS 15. On `24H350`,
Debug testing confirmed WPA2-Personal on both bands at HT20. A later build
carried 2.4 GHz traffic at HT40 with short GI, two streams and Block Ack.
That build refused channel 40 before authentication when macOS sent no
country update. The new fallback fixes admission in host tests. Hardware
qualification of the corrected profiles and 5 GHz VHT80 is pending.

| Band | Primary channels in the station plan | Maximum negotiated operation |
|---|---|---|
| 2.4 GHz | 1–13 | HT20 or HT40 |
| 5 GHz lower | 36, 40, 44, 48 | HT20/40 or VHT20/40/80, center 42 at 80 MHz |
| 5 GHz upper | 149, 153, 157, 161 | HT20/40 or VHT20/40/80, center 155 at 80 MHz |
| 5 GHz upper edge | 165 | 20 MHz |

**Choose the country of operation.** The system Wi-Fi country takes priority
when macOS issues a device SET. On `24H350`, airportd can compute a country
without sending that request. The fallback order is `SKYWALK_REGION`, a
recognized EFUSE country, then US. For Russia, run
`make all SKYWALK_REGION=RU` and keep the same flag for subsequent checks.
An explicit `00` permits TX only on channels 1–11 and retains passive
scanning on the other listed channels. Use the card indoors and verify
local channel and power restrictions. DFS TX and channel-switch following
remain unavailable.

Regional rules and valid EFUSE power data on both paths limit the table
above. An AP label such as DB or US cannot change the local country. When
present, the Country ranges must cover the selected spectrum. Power
Constraint can reduce the ceiling. The driver narrows the proposal if a
wider block fails validation. It checks the AP response before switching
width and programs the radio and rate mask before ordinary data starts.
HT supports MCS 0–15. VHT uses up to two streams, MCS 0–8 at 20 MHz and
MCS 0–9 at 40/80 MHz, subject to the peer's receive map.

The driver accepts Open and WPA2-Personal/CCMP-128 with one WCL candidate
and a 32-byte PMK. It requires GTK delivery in message 3 and handles group
key rotation. WPA1, TKIP, required PMF, Enterprise, SAE, roaming and in-place
PTK replacement remain outside this version.

The protected data port opens after key installation and native link setup.
Repeated M3 and group-key messages can be acknowledged without resetting
packet counters. A fresh challenge requires a successful M2 submission
before password-related errors become eligible. Non-QoS key replies leave
TID 0 sequence numbers intact during Block Ack. Link loss closes the packet
port in the receive batch that detects the disconnect.

While associated, a passive scan visits the requested channels for up to
32 ms each (12 ms in real-time mode), returning home for at least 75 ms
between visits. Busy queues can postpone discovery. A single visit may
miss a beacon. Results for the requested channels remain visible for up to
90 seconds. After 30 seconds the driver requires a matching fresh beacon or
probe response within 250 ms on the selected channel before transmitting.

After M2 submission a missing M3 can indicate either an incorrect password
or packet loss. The driver reports a native supplicant failure after 5.5 s
or a relevant peer rejection. On 24H350 two manual tests with a wrong
passphrase of valid length returned −3925 and triggered the system password
prompt. A local format error can produce −3900 before WCL contacts the
driver. The driver cannot change that dialog.

On a clean boot check the applied country, the WCL channel list and the
negotiated primary, center, rate mask and width. Repeat during a connected
scan. Confirm that traffic resumes at the original width. See the
[integration audit](skywalk/docs/INTEGRATION_AUDIT.md).

For each profile start with Open on 2.4 GHz, join WPA2 on the same band,
then test Open and WPA2 on an eligible 5 GHz channel. Return to Open on
2.4 GHz in the same boot. At each step verify the native link, a DHCP lease,
and both upload and download against a local peer. Verify rejection with
an incorrect password and recovery with the correct one. Check group traffic
after GTK rotation. Record the OS build, bundle UUID and channel. Keep
credentials, key material and network identifiers out of shared reports.

## Tested hardware and capabilities

The following results apply to Skywalk 0.0.1 in the v0.1.0 release.

**Debug and Release were validated on x86_64 macOS 15.8.5 Sequoia, build
`24H350`**, with an RTL8822CE cut D. This is the only hardware-qualified
macOS build for the release binaries.

The reference system runs Skywalk with System Integrity Protection (SIP)
enabled and requires no system root patches or OpenCore Legacy Patcher
(OCLP).

- Passive network discovery and stable station operation on **Open
  infrastructure networks at 2.4 GHz**, channels 1–11 at 20 MHz (HT20).
- DHCP and bidirectional IP traffic with WMM and TID 0 Block Ack. Driver
  counters track Block Ack agreements and descriptor completion. On-air
  aggregate size and radio acknowledgements require independent measurement.
- WPA/WPA2/WPA3, 5 GHz, roaming, and Wake on WLAN are outside this version's
  scope. Protected networks may appear in the passive scan list.
- Full Wi-Fi off/on recovery under load and system sleep/wake recovery
  remain outside the validated release scope.

Earlier laboratory revisions also ran on `24H32`. The repository retains a
reviewed ABI profile for that build. Hardware qualification of the released
kext applies to `24H350`. See the [Skywalk release notes](skywalk/RELEASE_NOTES.md).

## Why Skywalk is built for a specific macOS target

This release was developed exclusively for macOS 15. A macOS 26 port is
planned if it can run without OCLP. That feasibility is still unverified.

The native integration and its build tooling grew out of reverse engineering
the macOS kernel and the private WLAN and Skywalk interfaces. The project
uses reviewed declarations and ABI profiles to match Apple's object layouts,
virtual methods, callbacks, and framework imports. RTL8822C register tables
and radio behavior draw on Linux rtw88, and the kext embeds the original
Realtek firmware.

**Rebuild the kext after every macOS update using the destination build's
Boot Kernel Collection (BootKC).** Apple can change the private ABI between
updates within macOS 15. The builder checks the target's framework imports,
binary layouts, and dispatch contracts and rejects unsupported changes. It
binds the artifact to the target kernel and BootKC UUIDs. A mismatch can
fail during prelink, before the kext's runtime UUID check runs. A successful
build qualifies the binary against the selected collection. Hardware support
for that target still requires a boot and functional test.
The build reads system files from the target installation and generates its
overlays under the build directory. It leaves the installed Apple frameworks
and kernel collections intact.

## Build inputs

Use Xcode or its command-line tools, a macOS SDK, and Python 3. The repository
provides the pinned Realtek firmware and the pinned MacKernelSDK base as an
Acidanthera Git submodule.

```sh
git submodule update --init
```

Skywalk uses the project's own WLAN ABI declarations and the unmodified
MacKernelSDK submodule. The builder verifies two native controller methods
against the target BootKC, then generates an `IONetworkController.h` overlay.
See the [WLAN ABI evidence](skywalk/docs/WLAN_ABI.md) and the
[build reference](skywalk/docs/BUILD.md).

## Build and find the kext

Run these commands from the repository root:

```sh
make -j4 skywalk
make -j4 skywalk-check
make -j4 skywalk TARGET_ROOT="/path/to/mounted-macOS"
make -j4 skywalk-release ABI_KC="/path/to/BootKernelExtensions.kc" ABI_BUILD=24H350
```

The first command builds both profiles for the current system using its
BootKC. The second also runs the host models and the ABI test suite. The
third uses the mounted installation's product build and BootKC. For a
detached collection, supply its actual product build label. `ABI_BUILD`
alone asserts the selected installation's build.

On a host or target outside macOS 15, the builder asks for confirmation.
`ALLOW_UNTESTED_MACOS=1` answers that prompt for unattended use. The same ABI
checks still apply.

- Current system — `build/Debug/RTL8822CSkywalk.kext`,
  `build/Release/RTL8822CSkywalk.kext`, and `build/target.json`. Plain
  `make` builds both drivers beside each other in those profile folders.
- Other installation — `build/targets/<product-build>/<BootKC-SHA256>/`
  with profile folders and its own `target.json`. Check the build's exit
  status and the manifest before selecting a kext. The last successful
  artifacts can remain on disk after a failed build.

## Installation and diagnostics

Add `RTL8822CSkywalk.kext` to the appropriate OpenCore boot configuration
with executable `Contents/MacOS/RTL8822CSkywalk`. Enable only one of
`RTL8822CSkywalk.kext` and `RealtekRTL8822C.kext` for the card. Keep a
boot configuration with the Ethernet driver for recovery.

After startup, confirm the loaded bundle and UUID with `kmutil showloaded`
and compare them with the selected build's manifest. Scan in macOS Wi-Fi
settings, join an Open 2.4 GHz network, and check DHCP and traffic in both
directions. Debug exposes bounded `RTL8822C.Debug.*` IORegistry properties
for startup, link, power, TX/RX, and Block Ack. Release omits those properties.

```sh
python3 -B skywalk/scripts/capture_station.py --manifest build/target.json --samples 3
```

The capture helper checks the loaded artifact against the selected manifest.
Use the manifest from the target-specific build directory for an offline
build. See [IORegistry diagnostics](skywalk/docs/DIAGNOSTICS.md).
