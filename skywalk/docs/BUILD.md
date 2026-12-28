# Building RTL8822CSkywalk

## Station region

Use the system Wi-Fi menu. Apple80211 `COUNTRY_CODE` SET takes priority.
On macOS 15, airportd may identify a country without issuing this request.
When the request is absent or cleared, the driver uses the first available
entry in the following order.

1. The explicitly selected `SKYWALK_REGION`, including restrictive `00`.
2. A recognized two-letter EFUSE country.
3. US for a board without a recognized country.

Build for the operating location and verify the applied country before use.
For example, to set the fallback explicitly for operation in the United States,
run these commands from the combined checkout.

```sh
make clean
make -j4 all SKYWALK_REGION=US
make -j4 skywalk-check SKYWALK_REGION=US
```

For a standalone tree use `make -j4 check SKYWALK_REGION=US`. Keep the
same flag for every rebuild and check. Use uppercase country entries from
`include/RtwStationRules.hpp`. A system SET of `00` always limits TX to
channels 1–11. A null request clears the override. AP labels such as DB and
language preferences cannot select a country.

The manifest and kext Info.plist record the configured `station_region` or
the final `station_default` of US. Debug also records the fallback source
and effective country. The public release collector accepts the default
build only. It excludes machine-specific builds and local diagnostic files.

## Requirements

- Apple Clang, a macOS SDK from Xcode and Python 3.
- An unmodified [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK)
  checkout at `05094e5e88cec7caedbfb35e8449ed0db94bf95b`.
- The unmodified linux-firmware file `rtw88/rtw8822c_fw.bin`.
- An x86_64 target Boot Kernel Collection with a reviewed WLAN ABI.

The project supplies the WLAN ABI declarations. The builder checks two
`IONetworkController` slots in the target collection and adds the matching
method declarations to a generated copy of the SDK header.
[WLAN ABI evidence](WLAN_ABI.md)

In the combined checkout the builder reads RtwWpaCrypto.hpp and
RtwWpaCrypto.cpp from the parent project's include and src directories.
It hashes both inputs and stages them in the generated directory. The
standalone source archive includes the same files within its own tree.

The build checks the firmware digest before compilation and again in the
linked Mach-O. The source archive excludes firmware, SDKs, kernel collections
and machine-specific configuration. The built kext includes the applicable
firmware terms. [Third-party notices](../THIRD_PARTY_NOTICES.md)

## Build and verify

```sh
export MAC_KERNEL_SDK="/path/to/MacKernelSDK"
export RTL8822C_FIRMWARE="/path/to/rtw8822c_fw.bin"
make -j4 check
python3 -B scripts/audit_release_abi.py check --target-root / \
  build/Debug/RTL8822CSkywalk.kext build/Release/RTL8822CSkywalk.kext
make source
```

Without explicit paths, the builder looks for MacKernelSDK inside the checkout,
beside it or under `~/Developer`. It looks for firmware in `firmware/`, in a
sibling `rtw88/firmware/` or under `~/Developer/rtw88/firmware/`. Use `SDK_PATH`
to override the Apple SDK.

Plain `make` builds and audits both profiles. Use `make debug` or
`make release` for one profile. `make check` also runs host tests.
`make source` packages the source tree using the version in `VERSION`.
`make clean` removes generated outputs under `build/`.

## Build for a specific macOS installation

```sh
make -j4 release TARGET_ROOT="/path/to/Other macOS"
make -j4 check ABI_KC="/path/to/BootKernelExtensions.kc" ABI_BUILD=24H350
```

Use the actual product build for a detached collection. The builder verifies
native dependencies, method signatures, layouts and dispatch against a reviewed
ABI profile. It rejects a collection if a contract cannot be verified.
Rebuild after macOS updates and check the manifest against the boot volume.
The runtime UUID check runs after prelink, so a mismatched kext can fail
before that check executes.

A host or target outside macOS 15 prompts `[Y/n]`. For unattended builds,
`ALLOW_UNTESTED_MACOS=1` confirms the prompt. Target architecture and ABI
checks still apply.

For the host, use `build/target.json` and the kexts under `build/Debug` and
`build/Release`. Offline targets have a separate manifest and packages under
`build/targets/<product-build>/<BootKC-SHA256>/`. Check the build exit status
and selected manifest before copying a package. A failed build can leave the
previous package in place.

## RealtekRTL8822C repository

From the parent repository, `make` builds both drivers in Debug and Release.
Use `make debug` or `make release` for a shared profile. To build just the
native kext, use `make skywalk`, `make skywalk-debug` or
`make skywalk-release`. `make skywalk-check` runs both native builds and
the target checks. `make skywalk-source` creates the standalone source
archive. `make skywalk-clean` removes only the Skywalk outputs.

The parent build supplies its pinned firmware and defaults to the Git
submodule at `MacKernelSDK/`. Use `SKYWALK_MAC_KERNEL_SDK` to select a separate
SDK tree for Skywalk. Relative firmware, SDK and target paths are relative
to the directory where the parent Makefile runs. Host builds put the native
kext next to Ethernet in `build/Debug/` and `build/Release/` and write
`build/target.json`. Offline builds keep their profiles and manifest under
`build/targets/<product-build>/<BootKC-SHA256>/`. Native bundle versions
come from `skywalk/VERSION`.

For a boot configuration using the native frontend, select
`RTL8822CSkywalk.kext` with executable `Contents/MacOS/RTL8822CSkywalk` and
disable the stable driver's entry for this PCI device. Keep a separate boot
configuration with the stable frontend for recovery. The build does not edit
boot settings.
