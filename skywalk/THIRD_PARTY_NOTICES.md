# Third-party components

The original driver code is distributed under BSD-3-Clause. The license chosen for the driver does not extend to external components. [Project license](LICENSE)

The RTL8822C register tables, regional power tables, rate and bandwidth programming, security CAM programming and power sequences derive from Linux rtw88, copyright 2018–2019 Realtek Corporation. The upstream reference is revision `a56bcd26e770257612a0803249cbd4095fc6feca`. This project uses the BSD-3-Clause option of the upstream dual license and retains the source notices. [rtw88 license](licenses/rtw88-BSD-3-Clause)

The generated station rules incorporate frequency ranges and power limits
from [wireless-regdb](https://kernel.googlesource.com/pub/scm/linux/kernel/git/wens/wireless-regdb/+/da89bb8dac619847fb8dad91e1d4a5306a07b066/db.txt),
revision `da89bb8dac619847fb8dad91e1d4a5306a07b066`, under the
[ISC license](licenses/wireless-regdb). The builder includes this notice
and the license with both profiles.

The firmware is the unmodified 202,600-byte linux-firmware `rtw88/rtw8822c_fw.bin`, SHA-256 `3deecb31210986d98cdbfb000391e08d602a6eee4ffc883969faa2b907ab03ba`. Supply it as an external build input. The build verifies the digest and includes the Realtek binary redistribution terms in the kext. Realtek's patent grant has its own scope as stated in those terms. [Firmware terms](licenses/Realtek-firmware) · [Upstream distribution](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/rtw88/rtw8822c_fw.bin)

MacKernelSDK, the Apple SDK and the target Kernel Collection are external build inputs. MacKernelSDK retains its upstream per-file notices. Apple system components come from the user's installation. [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK)

The build generates a local adaptation of MacKernelSDK's Apple APSL 1.1
`IONetworkController.h` and preserves its original notice. The source
archive excludes the generated header and the SDK. The WLAN declarations
in `include/IO80211SkywalkABI24G720.hpp` and `include/RtwWlanTypes.hpp` are
project code. [WLAN ABI evidence](docs/WLAN_ABI.md)
