# RTL8822CSkywalk v0.0.1

First release of the native Skywalk frontend for Realtek RTL8822CE on x86_64
macOS 15. The bundle identifier is `org.flanydev.driver.RTL8822CSkywalk`.

## Features

- Native Wi-Fi interface publication, passive scanning and Open infrastructure
  association on channels 1–11 at HT20.
- Bidirectional IP traffic with WMM and TID 0 Block Ack aggregation.
- Target-specific builds with reviewed ABI profiles for macOS 15 builds
  `24H32` and `24H350`.
- Debug IORegistry diagnostics and a Release build without private Debug keys.

## Validation

The v0.0.1 Debug and Release kexts were validated on macOS 15.8.5
(`24H350`). This is the only build qualified for the release binaries.

## Known limitations

- **Power recovery.** Full Wi-Fi off/on under load and system sleep/wake
  recovery remain outside the validated release scope.
- **Throughput varies by setup.** In a hotspot test, TX throughput was
  approximately 80% of RX on the same link.
- **Open networks only.** WPA/WPA2, 5 GHz, roaming and Wake on WLAN are
  outside this release's scope. A protected network may appear in scan results.
- **Build for the destination system.** Compatibility depends on the exact
  target collection. Rebuild after macOS updates.

[Build and integration guide](docs/BUILD.md) · [IORegistry diagnostics](docs/DIAGNOSTICS.md)
