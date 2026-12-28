# RealtekRTL8822C

Wi-Fi drivers for the **Realtek RTL8822CE** PCIe adapter (`10ec:c822`) on
**x86_64 macOS** with OpenCore.

[Downloads](https://github.com/flany-dev/RealtekRTL8822C/releases) ·
[Release notes](RELEASE_NOTES.md) ·
[Changelog](CHANGELOG.md) ·
[Roadmap](ROADMAP.md)

## Choose a driver

| | Ethernet | Skywalk |
| --- | --- | --- |
| Kext | `RealtekRTL8822C.kext` | `RTL8822CSkywalk.kext` |
| Wi-Fi controls | Menu bar app and `rtl8822cctl` | macOS Wi-Fi menu and System Settings |
| Networks | Open and WPA2-Personal/CCMP | Open and WPA2-Personal/CCMP |
| Radio | 2.4 GHz and eligible 5 GHz, including DFS in station mode | 2.4 GHz and eligible non-DFS 5 GHz |
| macOS | Tested on Sequoia and Tahoe | Release binaries for Sequoia 15.8.5 (`24H350`) |
| Setup | [Menu app](docs/MENU_APP.md) · [CLI](docs/RTL8822CCTL.md) | [Skywalk guide](SKYWALK.md) |

> [!IMPORTANT]
> Enable one kext for this adapter in each OpenCore configuration.
> Skywalk is built for a specific macOS Boot Kernel Collection. Rebuild it
> for the destination after a macOS update.

## Ethernet support

The Ethernet driver presents an Ethernet interface to macOS and manages Wi-Fi
through the companion app or CLI. The menu shows networks during a scan,
lets you choose a specific access point, and stores WPA2 passwords in Keychain
after a successful connection. The driver supports connected scanning,
WPA2 key rotation, and reconnection after a full wake.

Set **System Settings → General → Language & Region → Region** to the country
of operation before connecting. An unknown region leaves 5 GHz receive-only.
On 2.4 GHz, channels 12 and 13 are passive. On eligible DFS channels the
driver confirms an AP beacon before joining, and follows channel switches by
reassociating. Operation remains subject to local channel, indoor, and power
limits. See the [channel policy](docs/ARCHITECTURE.md#ethernet-station-policy).

Ethernet Debug and Release have been tested on macOS 15.8.5 Sequoia
(`24H350`) and macOS 26 Tahoe. The previous release was also verified on
macOS 26.7.4 (`25G429`). Earlier Ethernet releases were tested on macOS 14
Sonoma. macOS 12 and 13 remain experimental. AppleVTD/IOMMU is optional.
See the [hardware acceptance matrix](docs/HARDWARE_ACCEPTANCE.md) for the
scope of DFS and recovery validation.

## Skywalk support

Skywalk presents the adapter to macOS as a native Wi-Fi interface. It scans
while connected and negotiates HT or VHT up to 80 MHz on eligible channels.
The reference Sequoia configuration runs with SIP enabled and without root
patches or OCLP. See the tested configurations and remaining hardware checks
in the [Skywalk guide](SKYWALK.md#hardware-validation).

Check the applied country in macOS before use. The system Wi-Fi country has
priority. Without it, the driver uses the build override, the board country,
or the US fallback. For operation elsewhere, build for the appropriate
country. See [region setup](skywalk/docs/BUILD.md#station-region).

## Install

1. Choose the kext for your setup from [Downloads](https://github.com/flany-dev/RealtekRTL8822C/releases).
   Use Release for normal operation and Debug when collecting diagnostics.
2. Add the selected kext to OpenCore and reboot with that configuration.
   Keep a known-good EFI backup.
3. For Ethernet, install the matching menu app and set the macOS region.
   For Skywalk, open the macOS Wi-Fi menu.

Both drivers currently support station mode. WPA3/SAE, Enterprise
authentication, and networks that require Protected Management Frames are
outside the supported scope.

## Build from source

Use Xcode or its command-line tools, a macOS 15.5 or newer SDK, and Python 3.
The repository includes the pinned firmware and provides MacKernelSDK as a
submodule. Skywalk also needs the destination Boot Kernel Collection.

```sh
git submodule update --init
make clean
make -j4 all
```

Kexts and CLI binaries appear under `build/Debug/` and `build/Release/`.
The Ethernet app is under `build/app/`. Use `make ethernet` or
`make skywalk` to build one driver. The
[Skywalk build reference](skywalk/docs/BUILD.md) covers other macOS targets
and the [release notes](RELEASE_NOTES.md#build-and-installation) cover
release packaging.

## Project documentation

[Architecture](docs/ARCHITECTURE.md) ·
[Contributing](CONTRIBUTING.md) ·
[Security policy](SECURITY.md) ·
[Third-party notices](THIRD_PARTY_NOTICES.md)

The project code uses the [BSD 3-Clause licence](LICENSE). The bundled
firmware uses the [Realtek firmware licence](firmware/LICENCE.rtlwifi_firmware.txt).
