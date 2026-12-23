#!/bin/sh

set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
sdk_path=${SDK_PATH:-$(xcrun --sdk macosx --show-sdk-path)}
kernel_sdk=${MAC_KERNEL_SDK:-"$HOME/Developer/MacKernelSDK"}
probe_source="$project_root/tests/controller_abi24g720_probe.cpp"
if [ -z "${RTW_GENERATED:-}" ]; then
    exec /usr/bin/make -C "$project_root" check
fi
probe_dir="$RTW_CHECKS/controller-abi"
mkdir -p "$probe_dir"
probe_object="$probe_dir/probe.o"
probe_dump="$probe_dir/vtable.txt"

clang++ \
    -target "x86_64-apple-macos${MACOS_TARGET:?missing target kernel minimum version}" -arch x86_64 -mkernel -fapple-kext \
    -fno-rtti -fno-exceptions -ffreestanding -fno-builtin \
    -DKERNEL -DKERNEL_PRIVATE -D__KERNEL__ -DAPPLE -DNeXT \
    -DXNU_KERNEL_PRIVATE -D__IO80211_TARGET=150000 -D__PRIVATE_SPI__=1 \
    -isysroot "$sdk_path" \
    -I"$RTW_GENERATED" \
    -I"$kernel_sdk" \
    -I"$kernel_sdk/Headers" \
    -I"$kernel_sdk/Headers/IOKit" \
    -I"$project_root" -I"$project_root/include" \
    -Wall -Wextra -Werror -c "$probe_source" -o "$probe_object" \
    -Xclang -fdump-vtable-layouts >"$probe_dump" 2>&1

grep -q "Vtable for 'IO80211Controller'" "$probe_dump"
grep -q " 396 | bool IO80211Controller::isCommandProhibited(int)" "$probe_dump"
grep -q " 397 | bool IO80211Controller::createWorkQueue()" "$probe_dump"
grep -q " 398 | void IO80211Controller::debugStateInit()" "$probe_dump"
grep -q " 399 | IO80211WorkQueue \*IO80211Controller::getWorkQueue() const" "$probe_dump"
grep -q " 434 | IO80211FaultReporter \*IO80211Controller::getFaultReporterFromDriver()" "$probe_dump"
grep -q " 441 | IO80211PostOffice \*IO80211Controller::getPostOffice()" "$probe_dump"
grep -q " 442 | IO80211PostOffice \*IO80211Controller::CreatePostOffice()" "$probe_dump"
grep -Eq " [0-9]+ [|] IOReturn IO80211Controller::setMulticastList" "$probe_dump"

nm -arch x86_64 -nm "$probe_object" | grep -q "__ZN17IO80211Controller18getPLATFORM_CONFIGEP23IO80211SkywalkInterfaceP26apple80211_platform_config"
nm -arch x86_64 -nm "$probe_object" | grep -q "__ZN17IO80211Controller26getPrimarySkywalkInterfaceEv"
nm -arch x86_64 -nm "$probe_object" | grep -q "__ZN17IO80211Controller15attachInterfaceEP8OSObjectP9IOService"
nm -arch x86_64 -nm "$probe_object" | grep -q "__ZN17IO80211Controller22attachVirtualInterfaceEPP23IO80211VirtualInterfaceP10ether_addrjb"

echo "Target controller declaration probe: compile-only checks passed."
