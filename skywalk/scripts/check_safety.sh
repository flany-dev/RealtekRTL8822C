#!/bin/sh
set -eu

project_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

# ─── Hard Boundaries (AGENTS.md §Hard Boundaries) ────────────────────────────
# The native station matches only the RTL8822CE PCI identity.
# No IO80211FamilyLegacy dependency.
# No install, deploy, or system paths in build targets.

forbidden_info='IOPCIPrimaryMatch|IOPCISecondaryMatch|IO80211FamilyLegacy|IOUSBHostInterface'
forbidden_src='IO80211FamilyLegacy|/Volumes/OPENCORE|/System/Library'
forbidden_pci_ops='attachPCIeBus|AppleBCMWLANBusInterfacePCIe|configWrite|extendedConfigWrite|registerInterrupt|enableInterrupt|DART'
forbidden_make='install|deploy|stage|kextload|kextunload'
forbidden_object_model='asm[[:space:]]+volatile|ctrlIvars|infraIvars|skywalkIfIvars|fakeFaultReporter|IOMallocZero.*[Ff]ault|_RESERVEDIO80211Controller[0-9]+.*override|_RESERVEDIO80211SkywalkInterface[0-9]+.*override'

rc=0

echo "=== Checking Info.plist for exact native RTL8822CE PCI personality and no legacy dependencies ==="
if grep -En "$forbidden_info" "$project_dir/Info.plist" 2>/dev/null; then
    echo "FAIL: Info.plist contains forbidden match key, USB trigger, or legacy dependency." >&2
    rc=1
fi
if [ "$(/usr/libexec/PlistBuddy -c 'Print :IOKitPersonalities:RTL8822CSkywalk:IOPCIMatch' "$project_dir/Info.plist" 2>/dev/null || true)" != "0xc82210ec 0xC82210EC" ]; then
    echo "FAIL: Info.plist must match only exact 0xc82210ec 0xC82210EC on RTL8822CSkywalk." >&2
    rc=1
fi

echo "=== Checking source files for forbidden strings ==="
if grep -ERn "$forbidden_src" "$project_dir/src" "$project_dir/include" 2>/dev/null; then
    echo "FAIL: Source files contain forbidden PCI IDs, legacy dependencies, or install paths." >&2
    rc=1
fi

if grep -ERn 'IOLog[[:space:]]*[(]|IOSkywalkNetworkInterface::enable[[:space:]]*[(]|hardware_scan_triggered|channel_tuned|event_posted' "$project_dir/src" "$project_dir/include"; then
    echo "FAIL: forbidden diagnostic or legacy driver control in driver" >&2
    rc=1
fi

echo "=== Checking PCI ownership, DMA and station profile ==="
if grep -ERn "$forbidden_pci_ops" "$project_dir/src" "$project_dir/include" 2>/dev/null; then
    echo "FAIL: Source files contain a prohibited PCI operation." >&2
    rc=1
fi

# Check the active PCI resource contract. Counts of historical diagnostic
# register reads do not describe ownership in the production startup path.
controller="$project_dir/src/RTL8822CSkywalk.cpp"
for operation in 'device->open(this)' '_pciDevice->close(this)' 'mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress2)' \
                 'IOMapper::copyMapperForDevice(device)' 'IODMACommand::kMapped' '_pciDevice->setBusMasterEnable(false)' \
                 'RtwStationPolicy::qualifiedSilicon(version)'; do
    if ! grep -Fq "$operation" "$controller"; then
        echo "FAIL: missing PCI ownership or mapping check: $operation" >&2
        rc=1
    fi
done
if grep -En 'getDeviceMemoryWithIndex|mapDeviceMemoryWithIndex|IODMACommand::kBypassed' "$controller"; then
    echo "FAIL: positional BAR or bypassed DMA mapping in controller" >&2
    rc=1
fi

echo "=== Checking Makefile for forbidden deployment targets ==="
if grep -En "^[[:space:]]*(${forbidden_make})[[:space:]]*:" "$project_dir/Makefile" "$project_dir/mk/kext.mk" 2>/dev/null; then
    echo "FAIL: Makefile contains forbidden deployment target." >&2
    rc=1
fi

echo "=== Checking that IOKitPersonalities exists ==="
if ! /usr/libexec/PlistBuddy -c 'Print :IOKitPersonalities' "$project_dir/Info.plist" > /dev/null 2>&1; then
    echo "FAIL: IOKitPersonalities key missing from Info.plist." >&2
    rc=1
fi

echo "=== Checking that DummyEthernet.cpp is absent ==="
if [ -f "$project_dir/src/DummyEthernet.cpp" ]; then
    echo "FAIL: src/DummyEthernet.cpp must not exist (obsolete Ethernet frontend)." >&2
    rc=1
fi

echo "=== Checking object-model integrity ==="
if grep -ERn "$forbidden_object_model" "$project_dir/src" "$project_dir/include" 2>/dev/null; then
    echo "FAIL: Source files contain a prohibited private-ABI forcing technique." >&2
    rc=1
fi

if grep -ERn '\*\([^)]*\*\).*\+[[:space:]]*0x(10|38|40|58|b0|180|360)' \
        "$project_dir/src" "$project_dir/include" 2>/dev/null; then
    echo "FAIL: Source files contain a raw private-ivar offset write/read." >&2
    rc=1
fi

if [ "$rc" -eq 0 ]; then
    echo "Safety policy passed."
else
    exit 1
fi

echo "=== Checking for infinite loop bug in *_info.c ==="
set -- "$project_dir/src"
if grep -ERn "_realmain[[:space:]]*=[[:space:]]*_start" \
        "$@" 2>/dev/null || \
   grep -ERn "_antimain[[:space:]]*=[[:space:]]*_stop" \
        "$@" 2>/dev/null; then
    echo "FAIL: Source files contain _realmain = _start or _antimain = _stop, which causes a recursive kernel panic." >&2
    exit 1
fi
