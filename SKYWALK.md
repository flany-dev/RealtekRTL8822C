# RTL8822CSkywalk

`RTL8822CSkywalk.kext` is the native Wi-Fi option introduced in
RealtekRTL8822C v0.1.0. Its bundle version is `0.0.1` and its bundle ID is
`org.flanydev.driver.RTL8822CSkywalk`. It presents the Realtek RTL8822CE
(`10ec:c822`) through macOS's installed `IO80211Family` and
`IOSkywalkFamily`. Wi-Fi control and network selection use the system menu
and settings. `RealtekRTL8822CMenu` and `rtl8822cctl` are for the Ethernet
kext.

## Tested hardware and capabilities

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
reviewed ABI profile for that build. Hardware qualification of the current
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
