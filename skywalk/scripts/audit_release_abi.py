#!/usr/bin/env python3
"""Audit unprelinked driver bundles against an explicitly identified target BootKC."""

import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import sys

sys.dont_write_bytecode = True
from check_skywalk_vtable import (KC_SHA256_BY_BUILD, MachO, check_image,
                                 method_key, require, vtable_symbol)


FIRMWARE_SHA256 = '3deecb31210986d98cdbfb000391e08d602a6eee4ffc883969faa2b907ab03ba'
NOTICE_FILES = ('LICENSE', 'THIRD_PARTY_NOTICES.md', 'licenses/rtw88-BSD-3-Clause', 'licenses/Realtek-firmware', 'licenses/wireless-regdb')
FIRMWARE_SIZE = 202600
ROOT = Path(__file__).resolve().parents[1]


def supported_region(region):
    return isinstance(region, str) and re.fullmatch('[A-Z]{2}|00', region) and (
        '{"' + region + '",' in (ROOT / 'include/RtwStationRules.hpp').read_text())


def check_notices(contents):
    expected = {'MacOS/RTL8822CSkywalk', 'Info.plist', *('Resources/' + name for name in NOTICE_FILES)}
    entries = list(contents.rglob('*'))
    require(not any(p.is_symlink() for p in entries) and
            {p.relative_to(contents).as_posix() for p in entries if not p.is_dir()} == expected,
            'unexpected bundle contents')
    for name in NOTICE_FILES:
        path = contents / 'Resources' / name
        require(path.is_file() and not path.is_symlink() and path.read_bytes() == (ROOT / name).read_bytes(),
                'missing or changed notice: ' + name)


def check_distribution(bundle, info, image):
    config = info.get('RTL8822CConfiguration')
    require(config in ('Debug', 'Release'), 'missing or invalid build configuration')
    expected = bundle.parent.name
    if expected in ('Debug', 'Release'):
        require(config == expected, 'configuration differs from requested output')
    check_notices(bundle / 'Contents')
    symbol = '__ZL11rtw8822c_fw'
    require(symbol in image.defined, 'missing RTL8822C firmware in executable')
    pos = image.filepos(image.defined[symbol], FIRMWARE_SIZE)
    require(hashlib.sha256(image.data[pos:pos + FIRMWARE_SIZE]).hexdigest() == FIRMWARE_SHA256,
            'embedded firmware differs from reviewed binary')
    require(not any(s in image.data for s in (b'Networking\0', b'hardware_scan_triggered\0',
            b'channel_tuned\0', b'event_posted\0', b'prepareRtwNetworkingRx24G720')),
            'legacy driver control or test fixture in executable')
    prefix = b'RTL8822C.Debug.'
    if config == 'Debug':
        require(prefix + b'Startup.StartCalled\0' in image.data, 'missing Debug startup diagnostics')
    else:
        require(prefix not in image.data, 'Debug IORegistry keys found in Release')
    print(f'  {config} firmware, notices and diagnostic policy match')


def inventory(system_root):
    version = plistlib.loads((system_root / "System/Library/CoreServices/SystemVersion.plist").read_bytes())
    path = system_root / "System/Library/KernelCollections/BootKernelExtensions.kc"
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    top = MachO(data, name=str(path))
    require(top.filetype == 0xc and top.files and top.uuid, "expected x86_64 BootKC FILESET with UUID")
    wanted = {"com.apple.kernel", "com.apple.iokit.IO80211Family", "com.apple.iokit.IOSkywalkFamily",
              "com.apple.iokit.IONetworkingFamily", "com.apple.iokit.IOPCIFamily",
              "com.apple.driver.AppleBCMWLANCoreMac", "com.apple.driver.corecapture"}
    images = {}
    for name, offset in top.files:
        if name in wanted:
            require(name not in images, "duplicate FILESET entry: " + name)
            image = MachO(data, offset, name)
            require(image.uuid, "missing image UUID: " + name)
            images[name] = image.uuid
    build = version["ProductBuildVersion"]
    return {"purpose": "inventory only", "arch": "x86_64", "product_version": version["ProductVersion"],
            "product_build": build, "bootkc_uuid": top.uuid, "bootkc_sha256": digest,
            "matches_recorded_kc_pin": digest == KC_SHA256_BY_BUILD.get(build),
            "image_uuids": images, "absent_images": sorted(wanted - images.keys())}


def extent(image, symbol):
    start = image.defined[symbol]
    end = image.symbol_end(start)
    image.filepos(start, end - start)
    return start, end


def local_target(image, address):
    if address in image.relocations:
        name, relative, width, external, kind = image.relocations[address]
        require((relative, width, external, kind) == (0, 3, 1, 0) and image.word(address) == 0,
                f"unexpected local relocation at {address:#x}")
        return {name}
    return image.names_at.get(image.word(address), set())


def compare_prefix(image, native, local_class, base_class, concrete_class=None):
    table = vtable_symbol(base_class)
    owners = native.owners.get(table, [])
    require(len(owners) == 1, "no unique vtable for " + base_class)
    owner = owners[0]
    start, end = extent(owner, table)
    anchor, words = owner.table_words(table, end - start)
    local = vtable_symbol(local_class)
    first, limit = extent(image, local)
    _, local_words = image.table_words(local, limit - first)
    fallback = None
    if concrete_class:
        concrete = vtable_symbol(concrete_class)
        candidates = native.owners.get(concrete, [])
        require(len(candidates) == 1, "no unique vtable for " + concrete_class)
        fallback = candidates[0]
        concrete_start, concrete_end = extent(fallback, concrete)
        require(concrete_end - concrete_start >= end - start, "short concrete vtable")
    different = []
    for raw in range(2, min(len(words), len(local_words)) - 1):
        names = native.names_at.get(native.decode(words[raw]), set())
        if "___cxa_pure_virtual" in names and fallback:
            names = native.names_at.get(native.decode(fallback.word(concrete_start + raw * 8)), set())
        got = local_target(image, first + raw * 8)
        # In IOService::probe(IOService*, int*) the first argument can use the
        # current class substitution. A subclass override spells out IOService.
        if (names == {"__ZN9IOService5probeEPS_Pi"} and
                got == {"__ZN15RTL8822CSkywalk5probeEP9IOServicePi"}):
            continue
        # The second parameter is IOService* in both declarations. Itanium
        # spells it as a self-substitution only on the IOService definition.
        if (names == {"__ZN9IOService13setPowerStateEmPS_"} and
                got == {"__ZN15RTL8822CSkywalk13setPowerStateEmP9IOService"}):
            continue
        if not names or not got or method_key(names) != method_key(got):
            different.append(str(raw))
    missing = max(0, len(words) - len(local_words))
    print(f"  {local_class} vs {base_class} [{anchor:#x}, {end:#x}): "
          f"{len(words) - 3} callable prefix entries, {missing} missing; "
          f"differing raw slots after probe normalization: {', '.join(different) or 'none'}")
    return not different and len(words) == len(local_words)


def check_bundle(bundle, native, *, target):
    info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
    bundle_id = 'org.flanydev.driver.RTL8822CSkywalk'
    require(info.get('CFBundleExecutable') == 'RTL8822CSkywalk' and info.get('CFBundleIdentifier') == bundle_id,
            'unexpected bundle identity')
    binary = bundle / "Contents/MacOS" / info["CFBundleExecutable"]
    image = MachO(binary.read_bytes(), name=str(binary))
    print(f"{bundle} version {info['CFBundleVersion']} UUID {image.uuid}")
    check_image(image, native)
    print("  Main interface: 655/655; shared vtable relocation check passed")

    providers = set(info["OSBundleLibraries"]) | {"com.apple.kernel"}
    exports = set().union(*(i.external for i in native.images if i.name in providers))
    missing = sorted(image.undefined - exports)
    print(f"  Imports: {len(image.undefined)}; absent from declared images/kernel: {len(missing)}")
    if missing:
        print("  Missing: " + ", ".join(missing))

    for cls in ("RTL8822CSkywalk", "RTL8822CSkywalkInterface"):
        first, end = extent(image, vtable_symbol(cls))
        print(f"  {cls} vtable [{first:#x}, {end:#x}), span {end - first:#x}")

    controller_ok = compare_prefix(image, native, "RTL8822CSkywalk", "IO80211Controller", "AppleBCMWLANCore")
    require(controller_ok and not missing, "compiled controller slots or declared imports do not match the target")
    personality = info['IOKitPersonalities']
    require(set(personality) == {'RTL8822CSkywalk'} and
            personality['RTL8822CSkywalk'].get('CFBundleIdentifier') == bundle_id and
            personality['RTL8822CSkywalk'].get('IOClass') == 'RTL8822CSkywalk' and
            personality['RTL8822CSkywalk'].get('IOProviderClass') == 'IOPCIDevice' and
            set(personality['RTL8822CSkywalk'].get('IOPCIMatch', '').lower().split()) == {'0xc82210ec'},
            'built personality differs from the driver PCI contract')
    required = {"__ZN17IO80211PostOffice15allocWithParamsEP16IO80211WorkQueue",
                "__ZN20IO80211FaultReporter15allocWithParamsEP15CCFaultReporter",
                "__ZN15CCFaultReporter18withStreamWorkloopEP12CCDataStreamP10IOWorkLoop",
                "__ZN17IO80211Controller4initEP12OSDictionary", "__ZN17IO80211Controller4freeEv"}
    require(required <= image.undefined, "compiled kext is missing native event/reporter factories")
    require(info["CFBundleVersion"] == info["CFBundleShortVersionString"] == target["version"],
            "bundle version does not match build inputs")
    require(info.get("RTL8822CTarget") == target, "bundle target identity mismatch")
    require(target['firmware_sha256'] == FIRMWARE_SHA256, 'firmware identity mismatch')
    check_distribution(bundle, info, image)
    require({'_kernel_uuid_string', '_kernelcache_uuid_string', '_osversion'} <= image.undefined,
            'missing early kernel identity lookup or published build check')
    for symbol, value in (("_rtwTargetBuild", target["build"]), ("_rtwTargetKC", native.sha256),
                          ("_rtwTargetKernelUUID", target['images']['com.apple.kernel']),
                          ("_rtwTargetBootKCUUID", native.uuid)):
        expected = value.encode() + b"\0"
        require(symbol in image.defined, "missing target marker: " + symbol)
        tag_pos = image.filepos(image.defined[symbol], len(expected))
        require(image.data[tag_pos:tag_pos+len(expected)] == expected, "compiled target identity differs: " + symbol)
    kmod = image.filepos(image.defined["_kmod_info"] + 0x10, 128)
    require(image.data[kmod:kmod+64].split(b"\0", 1)[0] == bundle_id.encode(),
            "kmod identifier does not match plist")
    require(image.data[kmod+64:kmod+128].split(b"\0", 1)[0] == target["version"].encode(),
            "kmod version does not match plist")
    require("_IOLog" not in image.undefined, "unexpected IOLog import")
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    discover = modes.add_parser("inventory", help="read build, SHA-256 and UUIDs from a target system volume")
    discover.add_argument("system_root", type=Path)
    verify = modes.add_parser("check", help="check built bundles against the target volume or BootKC")
    verify.add_argument("--build", help="optional assertion of the target product build")
    verify.add_argument("--kc", type=Path, help="explicit target BootKC")
    verify.add_argument("--target-root", type=Path, help="macOS target volume, default local system")
    verify.add_argument("--expected-kc-sha256", help="optional assertion of the target KC digest")
    verify.add_argument("bundles", nargs="+", type=Path)
    args = parser.parse_args()
    if args.mode == "inventory":
        print(json.dumps(inventory(args.system_root), indent=2, sort_keys=True))
        return 0
    from target_abi import (check_dependencies, detached_product_version, read_target, select_profile,
                            validate_product_build)
    native, identity, _, _ = read_target(args.target_root, args.kc, args.build)
    require(not args.expected_kc_sha256 or args.expected_kc_sha256.lower() == native.sha256,
            "target collection digest mismatch")
    profile, field, slot = select_profile(native)
    print(f"Target {native.build} BootKC SHA-256 {native.sha256}")
    passed = True
    for bundle in args.bundles:
        try:
            info = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
            check_dependencies(native, info['OSBundleLibraries'])
            target = dict(identity, version=info['CFBundleVersion'], profile=profile['name'],
                          profile_sha256=hashlib.sha256((json.dumps(profile, sort_keys=True, indent=2) + '\n').encode()).hexdigest(),
                          post_office_field=field, post_office_slot=slot)
            # Provenance may be supplied by an archive or by a mounted volume.
            # Both must describe the same kernel, arch, profile and build.
            stored = info['RTL8822CTarget']
            target['firmware_sha256'] = FIRMWARE_SHA256
            if 'station_region' in stored:
                require(supported_region(stored['station_region']), 'invalid station region')
                target['station_region'] = stored['station_region']
            elif 'station_default' in stored:
                target['station_default'] = 'US'
            origin = stored['build_source']
            require(origin in ('SystemVersion.plist', 'recorded KC digest', 'explicit ABI_BUILD'),
                    'unknown build provenance')
            if origin == 'explicit ABI_BUILD':
                target['product_version'] = detached_product_version(native.build)
            elif identity['build_source'] == 'explicit ABI_BUILD':
                product = stored['product_version']
                validate_product_build(product, native.build)
                target['product_version'] = product
            target['build_source'] = origin
            require(re.fullmatch(r'[0-9a-f]{64}', stored['source_sha256']), 'invalid source digest')
            target['source_sha256'] = stored['source_sha256']
            if not check_bundle(bundle, native, target=target):
                print("  Unprelinked release contract mismatch")
                passed = False
        except (OSError, ValueError, KeyError, plistlib.InvalidFileException) as error:
            print(f"{bundle}: {error}", file=sys.stderr)
            passed = False
    return 0 if passed else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, KeyError, ValueError, plistlib.InvalidFileException) as error:
        sys.exit(f"Target ABI unavailable: {error}")
