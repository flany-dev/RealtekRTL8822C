# Realtek RTL8822CE Native Skywalk

`RTL8822CSkywalk` is the native Wi-Fi frontend for the Realtek RTL8822CE
(`10ec:c822`) on x86_64 macOS 15. It uses the installed `IO80211Family` and
`IOSkywalkFamily` to make the adapter available through macOS Wi-Fi settings.

**v0.0.2** adds experimental WPA2-Personal with CCMP, native country
updates, HT20/40 and non-DFS 5 GHz VHT20/40/80. Check the applied Wi-Fi
country against your operating location. If macOS sends no country request,
the fallback order is `SKYWALK_REGION`, a recognized board country, then US.
For example, use `make check SKYWALK_REGION=RU` in Russia. See the [integration audit](docs/INTEGRATION_AUDIT.md)
and [release notes](RELEASE_NOTES.md)
for region limits and the outstanding hardware checks.

**v0.0.1** has been tested in Debug and Release on macOS 15.8.5
(`24H350`). It supports passive discovery and Open infrastructure networks on
2.4 GHz channels 1–11 at 20 MHz. The reference card is RTL8822C cut D with two
RF paths and RFE option 1. The native frontend and the existing Ethernet
frontend are alternative drivers for the same PCI device. Enable one at a time.

This subtree was imported from the standalone v0.0.1 source archive at
commit `bd6e6c3a4f7882e05d69e6d42526a01d9d57f032` and includes the local
WLAN declarations from laboratory revision `e7e5c39`.

[Release notes and known limitations](RELEASE_NOTES.md)

## Build

Install Apple Clang, a macOS SDK and Python 3. Supply an unmodified
MacKernelSDK and the original linux-firmware file `rtw88/rtw8822c_fw.bin`.
See the [build guide](docs/BUILD.md) for setup.

```sh
make -j4 check
make -j4 release TARGET_ROOT="/path/to/Other macOS"
make source
```

The builder validates the selected macOS Boot Kernel Collection before
publishing the kext. A different macOS 15 build can reuse a reviewed ABI profile
if its checks pass. On a host or target outside macOS 15, the builder warns
and prompts before attempting the same checks.

Host bundles are available in `build/Debug` and `build/Release`, with their
target identity in `build/target.json`. See the [build guide](docs/BUILD.md)
for external inputs, offline targets and the RealtekRTL8822C build targets.

## Repository layout

- `src/` and `include/` contain the controller, station logic and native interface.
- `abi/` contains the reviewed ABI profiles used by the build.
- `scripts/` and `tests/` contain the build, audit and verification tools.

[IORegistry diagnostics](docs/DIAGNOSTICS.md) · [BSD-3-Clause license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)
