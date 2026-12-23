# Building RTL8822CSkywalk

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
