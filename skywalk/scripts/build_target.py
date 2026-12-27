#!/usr/bin/env python3
"""Build the driver kext for one macOS system volume. All writes stay under build/."""
import argparse
import fcntl
import hashlib
import json
import os
import platform
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from audit_release_abi import (FIRMWARE_SHA256, FIRMWARE_SIZE, NOTICE_FILES, check_bundle, check_notices, supported_region)
from build_layout import BUILD, COMBINED, ROOT, CRYPTO, source_path
from check_join_completion_abi import check as check_join
from check_scan_completion_abi import check as check_scan
from check_skywalk_vtable import MachO, require
from target_abi import (KC_RELATIVE, VERSION_PLIST, check_dependencies, controller_tail,
                        network_header, product_version, protocol_declarations, read_target, select_profile)

NAME = 'RTL8822CSkywalk'
PROFILES = ('Debug', 'Release')


def put(path, data):
    """Replace only changed data. Make dependencies keep meaningful mtimes."""
    if isinstance(data, str):
        data = data.encode()
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        tmp.write(data)
    os.replace(tmp.name, path)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def json_bytes(value):
    return (json.dumps(value, sort_keys=True, indent=2) + '\n').encode()


def source_identity():
    paths = [p for directory in ('src', 'include') for p in (ROOT / directory).iterdir()
             if p.suffix in ('.c', '.cpp', '.h', '.hpp')]
    paths += [ROOT / name for name in ('mk/kext.mk', 'VERSION', 'Info.plist', 'abi/infra_protocol.def')]
    paths += [ROOT / name for name in NOTICE_FILES]
    paths += [ROOT / name for name in ('Makefile', 'scripts/build_layout.py', 'scripts/build_target.py', 'scripts/target_abi.py',
                                        'scripts/check_skywalk_vtable.py', 'scripts/audit_release_abi.py',
                                        'scripts/check_join_completion_abi.py', 'scripts/check_scan_completion_abi.py',
                                        'scripts/check_safety.sh')]
    paths += sorted((ROOT / 'abi').glob('*.json'))
    inputs = {str(p.relative_to(ROOT)): digest(p.read_bytes()) for p in paths}
    inputs.update({name: digest(source_path(name).read_bytes()) for name in CRYPTO})
    return digest(json_bytes(inputs))


def firmware_input():
    selected = os.environ.get('RTL8822C_FIRMWARE')
    name = 'rtw8822c_fw.bin'
    candidates = [Path(selected).expanduser()] if selected else [
        ROOT / 'firmware' / name, ROOT.parent / 'rtw88/firmware' / name,
        Path.home() / 'Developer/rtw88/firmware' / name]
    for file in candidates:
        if file.is_file():
            require(file.stat().st_size == FIRMWARE_SIZE, 'unexpected RTL8822C firmware size: ' + str(file))
            data = file.read_bytes()
            require(len(data) == FIRMWARE_SIZE and digest(data) == FIRMWARE_SHA256,
                    'unexpected RTL8822C firmware digest: ' + str(file))
            return data
    raise ValueError('set RTL8822C_FIRMWARE to the unmodified linux-firmware rtw88/rtw8822c_fw.bin')


def kernel_headers():
    configured = os.environ.get('MAC_KERNEL_SDK')
    options = ([Path(configured).expanduser()] if configured else
               [ROOT / 'MacKernelSDK', ROOT.parent / 'MacKernelSDK', Path.home() / 'Developer/MacKernelSDK'])
    for path in options:
        if (path / 'Headers/IOKit/network/IONetworkController.h').is_file():
            return path.resolve(strict=True)
    raise ValueError('MacKernelSDK headers unavailable; set MAC_KERNEL_SDK to its checkout')


def submake(work, sdk, sysroot, deployment_target, goals):
    args = ['/usr/bin/make', '-f', 'mk/kext.mk', 'WORK=' + os.path.relpath(work, ROOT),
            'MAC_KERNEL_SDK=' + str(sdk), 'SDK_PATH=' + str(sysroot), 'MACOS_TARGET=' + deployment_target, *goals]
    env = dict(os.environ, RTW_GENERATED=str(work / 'generated'), RTW_CHECKS=str(work / 'checks'),
               MAC_KERNEL_SDK=str(sdk), SDK_PATH=str(sysroot))
    # Recursive GNU make inherits the parent jobserver when invoked with '+'.
    subprocess.run(args, cwd=ROOT, env=env, close_fds=False, check=True)


def point(link, dest):
    """Commit a single relative symlink using rename inside its own directory."""
    link.parent.mkdir(parents=True, exist_ok=True)
    rel = os.path.relpath(dest, link.parent)
    if link.is_symlink() and os.readlink(link) == rel:
        return
    with tempfile.TemporaryDirectory(dir=link.parent) as tmp:
        pending = Path(tmp) / 'link'
        pending.symlink_to(rel)
        if link.is_dir() and not link.is_symlink():
            # One-time migration from the old build/<config> directories.
            legacy = BUILD / 'previous' / link.name
            legacy.parent.mkdir(exist_ok=True)
            require(not legacy.exists(), 'cannot migrate existing output: ' + str(legacy))
            link.rename(legacy)
            try:
                os.replace(pending, link)
            except OSError:
                legacy.rename(link)
                raise
        else:
            os.replace(pending, link)


def combined_bundle(config):
    directory = BUILD / config
    require(not directory.is_symlink(), f'expected a shared profile directory: {directory}')
    return directory / (NAME + '.kext')


def publish_combined_host(generation, ready):
    """Publish copyable bundles beside Ethernet and commit the host manifest."""
    host_set = BUILD / '.host'
    bundles = {config: combined_bundle(config) for config in PROFILES}
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        stage = Path(tmp)
        for config, artifact in ready.items():
            shutil.copytree(artifact / bundles[config].name, stage / config)
        point(BUILD / 'target.json', host_set / 'target.json')
        replaced = []
        try:
            for config, bundle in bundles.items():
                backup = stage / (config + '.previous')
                if bundle.exists() or bundle.is_symlink():
                    bundle.rename(backup)
                replaced.append((bundle, backup, stage / config))
                if config in ready:
                    bundle.parent.mkdir(exist_ok=True)
                    (stage / config).rename(bundle)
            point(host_set, generation)
        except (OSError, KeyboardInterrupt):
            for bundle, backup, pending in reversed(replaced):
                if bundle.exists() or bundle.is_symlink():
                    bundle.rename(pending)
                if backup.exists() or backup.is_symlink():
                    backup.rename(bundle)
            raise


def confirm_macos_version(host, target):
    untested = [f"{role} macOS {version}" for role, version in (('host', host), ('target', target))
                if version and product_version(version)[0] != 15]
    if not untested:
        return
    print("Warning: this kext was developed for macOS 15 and has not been tested on other macOS versions "
          f"({', '.join(untested)}). Continuing still requires a compatible x86_64 WLAN ABI.",
          file=sys.stderr, flush=True)
    if os.environ.get('ALLOW_UNTESTED_MACOS') == '1':
        return
    print('Continue the build? [Y/n] ', end='', file=sys.stderr, flush=True)
    # Parallel make may give its child an empty stdin even in a terminal.
    answer = sys.stdin.readline() if not sys.stdin.closed else ''
    if not answer and not sys.stdin.isatty():
        try:
            with open('/dev/tty', encoding='utf-8') as terminal:
                answer = terminal.readline()
        except OSError:
            pass
    if not answer:
        raise ValueError('confirmation unavailable; set ALLOW_UNTESTED_MACOS=1 for unattended builds')
    require(answer.strip().lower() in ('', 'y', 'yes'), 'build declined')


def clean_outputs():
    # Keep the lock inode across clean, including concurrent make processes.
    if COMBINED:
        paths = [BUILD / name for name in ('targets', '.locks', '.work', '.host', 'target.json')]
        paths.extend(combined_bundle(config) for config in PROFILES)
        paths.extend(BUILD.glob(NAME + '-*-source.tar.gz'))
    else:
        paths = [child for child in BUILD.iterdir() if child.name != '.target.lock']
    for child in paths:
        if child.is_symlink() or child.is_file():
            child.unlink()
        elif child.exists():
            shutil.rmtree(child)


def build(goals):
    if goals == {'clean'}:
        clean_outputs()
        return

    volume = os.environ.get('TARGET_ROOT')
    root = Path(volume).expanduser().resolve(strict=True) if volume else None
    kc = os.environ.get('ABI_KC')
    kc_override = Path(kc).expanduser() if kc else None
    expected = os.environ.get('ABI_BUILD')
    host = platform.mac_ver()[0]
    native, target, kc_path, root = read_target(
        root, kc_override, expected, on_version=lambda product: confirm_macos_version(host, product))
    if 'clean' in goals:
        clean_outputs()
    result = BUILD / 'targets' / native.build / native.sha256
    lock_dir = BUILD / '.locks'
    lock_dir.mkdir(exist_ok=True)
    with (lock_dir / (native.build + '-' + native.sha256)).open('a+b') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        build_target(goals, native, target, kc_path, root, result)


def build_target(goals, native, target, kc_path, root, result):
    firmware = firmware_input()
    require(not (ROOT / 'include/rtw8822c_fw.h').exists(), 'remove the legacy generated header from src before building')
    info = plistlib.loads((ROOT / 'Info.plist').read_bytes())
    check_dependencies(native, info['OSBundleLibraries'])
    profile, field, slot = select_profile(native)
    check_scan(native)
    check_join(native, full=True)
    subprocess.run(['./scripts/check_safety.sh'], cwd=ROOT, check=True)
    version = (ROOT / 'VERSION').read_text().strip()
    require(re.fullmatch(r'\d+\.\d+\.\d+', version) and len(version) < 64, 'invalid kext VERSION')
    region = os.environ.get('SKYWALK_REGION', '')
    require(not region or supported_region(region), 'unsupported SKYWALK_REGION')
    if region:
        target['station_region'] = region
    else:
        target['station_default'] = 'US'
    region_code = int.from_bytes(region.encode('ascii'), 'little')
    target.update(version=version, firmware_sha256=FIRMWARE_SHA256, profile=profile['name'], post_office_field=field, post_office_slot=slot,
                  profile_sha256=digest(json_bytes(profile)))
    print(f"Target macOS {target['product_version']} ({native.build}), {profile['name']}, KC {native.sha256}", flush=True)
    sdk = kernel_headers()
    selected_sdk = os.environ.get('SDK_PATH') or subprocess.check_output(
        ['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip()
    sysroot = Path(selected_sdk).expanduser().resolve(strict=True)
    require((sysroot / 'SDKSettings.plist').is_file(), f'invalid macOS SDK: {sysroot}')
    compiler = subprocess.check_output(['clang++', '--version'], text=True)
    deployment_target = target['deployment_target']
    key = digest(json_bytes([native.build, native.sha256, deployment_target, region, str(sdk), str(sysroot), compiler, shutil.which('clang++')]))
    target['source_sha256'] = source_identity()
    work = BUILD / '.work' / key
    temporary = work / 'tmp'
    temporary.mkdir(parents=True, exist_ok=True)
    os.environ['TMPDIR'] = str(temporary)
    gen = work / 'generated'
    for name in CRYPTO:
        put(gen / Path(name).name, source_path(name).read_bytes())
    rows = [', '.join(f'0x{b:02x}' for b in firmware[i:i+16]) for i in range(0, len(firmware), 16)]
    put(gen / 'rtw8822c_fw.h', 'alignas(4) static const unsigned char rtw8822c_fw[] = {\n' +
        ',\n'.join(rows) + '\n};\nstatic constexpr unsigned rtw8822c_fw_len = sizeof(rtw8822c_fw);\n')
    require(digest((ROOT / 'licenses/Realtek-firmware').read_bytes()) ==
            'a61351665b4f264f6c631364f85b907d8f8f41f8b369533ef4021765f9f3b62e', 'firmware notice digest mismatch')
    schema = (ROOT / 'abi/infra_protocol.def').read_text()
    put(gen / 'RtwInfraProtocol.inc', protocol_declarations(native.expected[465:], schema))
    put(gen / 'RtwControllerTail.inc', controller_tail(native))
    put(gen / 'IOKit/network/IONetworkController.h', network_header(sdk, native))
    put(gen / 'RtwTargetABI.h', '#pragma once\n' +
        f'#define RTW_STATION_REGION {region_code:#x}\n' +
        f'#define RTW_TARGET_BUILD "{native.build}"\n#define RTW_KEXT_VERSION "{version}"\n' +
        f'#define RTW_TARGET_KERNEL_UUID "{target["images"]["com.apple.kernel"]}"\n' +
        f'#define RTW_TARGET_BOOTKC_UUID "{native.uuid}"\n' +
        f'#define RTW_POST_OFFICE_FIELD {field:#x}\n#define RTW_TARGET_KC "{native.sha256}"\n')

    if goals & {'all', 'check', 'check-release-abi'}:
        configs = list(PROFILES)
    else:
        configs = [c for c in PROFILES if c.lower() in goals]
        if 'build-config' in goals:
            chosen = os.environ.get('CONFIG') or 'Debug'
            require(chosen in PROFILES, 'CONFIG must be Debug or Release')
            if chosen not in configs:
                configs.append(chosen)
    require(configs, 'no build configuration selected')
    submake(work, sdk, sysroot, deployment_target, configs)
    info.update(CFBundleVersion=version, CFBundleShortVersionString=version, RTL8822CTarget=target)
    result.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        stage = Path(tmp)
        ready = {}
        artifacts = {}
        for config in configs:
            bundle = stage / config / (NAME + '.kext')
            contents = bundle / 'Contents'
            program = contents / 'MacOS' / NAME
            program.parent.mkdir(parents=True)
            shutil.copy2(work / config / NAME, program)
            for name in NOTICE_FILES:
                notice = contents / 'Resources' / name
                notice.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / name, notice)
            (contents / 'Info.plist').write_bytes(plistlib.dumps(dict(info, RTL8822CConfiguration=config)))
            require(check_bundle(bundle, native, target=target), 'final ABI mismatch')
            payload = program.read_bytes()
            record = {'executable_sha256': digest(payload), 'uuid': MachO(payload).uuid,
                      'plist_sha256': digest((contents / 'Info.plist').read_bytes())}
            artifacts[config] = record
            ready[config] = result / '.artifacts' / config / digest(json_bytes(record))
        if 'check' in goals:
            submake(work, sdk, sysroot, deployment_target, ['host-tests'])
            subprocess.run([sys.executable, '-B', 'tests/test_skywalk_vtable.py', '--qualified-target',
                            '--kc', str(kc_path),
                            '--build', native.build, '--bundles', str(stage)], cwd=ROOT, check=True)
            subprocess.run([sys.executable, '-B', 'tests/test_target_abi.py', '--kc', str(kc_path),
                            '--build', native.build], cwd=ROOT, check=True)
        # Complete immutable artifact directories, then atomically select the
        # whole generation. A failed build can never mix Debug and Release.
        require(source_identity() == target['source_sha256'], 'source changed during build; retry')
        # The target volume can be updated or remounted during compilation.
        paths = {kc_path.resolve(strict=True)}
        if root is not None:
            version_plist = plistlib.loads((root / VERSION_PLIST).read_bytes())
            require(version_plist.get('ProductBuildVersion') == native.build and
                    version_plist.get('ProductVersion') == target['product_version'], 'target volume changed; retry')
            paths.add((root / KC_RELATIVE).resolve(strict=True))
        require(all(digest(path.read_bytes()) == native.sha256 for path in paths), 'target KC changed; retry')
        for config, dest in ready.items():
            if not dest.exists():
                dest.parent.mkdir(parents=True, exist_ok=True)
                (stage / config).rename(dest)
            else:
                check_notices(dest / (NAME + '.kext') / 'Contents')
                for rel in ('Contents/Info.plist', 'Contents/MacOS/' + NAME, *('Contents/Resources/'+n for n in NOTICE_FILES)):
                    require((dest / (NAME + '.kext') / rel).read_bytes() ==
                            (stage / config / (NAME + '.kext') / rel).read_bytes(),
                            'published artifact was modified: ' + str(dest))
        current = result / 'current'
        host_set = BUILD / '.host'
        prior_sets = [current, host_set] if root == Path('/') else [current]
        for prior in prior_sets:
            for config in PROFILES:
                previous = prior / config
                if config in ready or not previous.exists():
                    continue
                contents = previous / (NAME + '.kext') / 'Contents'
                plist = (contents / 'Info.plist').read_bytes()
                old = json.loads((prior / 'target.json').read_bytes())['configurations'].get(config)
                if isinstance(old, dict) and plistlib.loads(plist).get('RTL8822CTarget') == target:
                    check_notices(contents)
                    require(digest(plist) == old['plist_sha256'] and
                            digest((contents / 'MacOS' / NAME).read_bytes()) == old['executable_sha256'] and
                            previous.resolve().name == digest(json_bytes(old)), 'previous artifact was modified')
                    artifacts[config], ready[config] = old, previous.resolve()
        manifest = json_bytes(dict(target, configurations=artifacts))
        generation = result / '.sets' / digest(manifest)
        if not generation.exists():
            generation.parent.mkdir(exist_ok=True)
            candidate = stage / 'publication'
            candidate.mkdir()
            for config, dest in ready.items():
                (candidate / config).symlink_to(os.path.relpath(dest, generation), target_is_directory=True)
            (candidate / 'target.json').write_bytes(manifest)
            candidate.rename(generation)
        else:
            require((generation / 'target.json').read_bytes() == manifest, 'published manifest was modified')
            for config, dest in ready.items():
                require((generation / config).resolve(strict=True) == dest, 'published configuration was modified')
        point(current, generation)
        for config in PROFILES:
            if config in ready:
                point(result / config, current / config)
        point(result / 'target.json', current / 'target.json')
        if root == Path('/'):
            # An archived KC may have the same build and digest, but separate
            # provenance or sources. Only a host build selects the host generation.
            if COMBINED:
                publish_combined_host(generation, ready)
            else:
                point(host_set, generation)
                point(BUILD / 'target.json', host_set / 'target.json')
                for config in PROFILES:
                    alias = BUILD / config
                    if config in ready or alias.is_symlink() or alias.exists():
                        point(alias, host_set / config)
        for config in configs:
            directory = BUILD if COMBINED and root == Path('/') else result
            bundle = directory / config / (NAME + '.kext')
            print('Verified', bundle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('goals', nargs='+', choices=('all', 'debug', 'release', 'check', 'check-release-abi', 'build-config', 'clean'))
    args = parser.parse_args()
    BUILD.mkdir(exist_ok=True)
    require(not BUILD.is_symlink(), 'build must be a directory in the project')
    with (BUILD / '.target.lock').open('a+b') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX if 'clean' in args.goals else fcntl.LOCK_SH)
        build(set(args.goals))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, struct.error, subprocess.CalledProcessError, plistlib.InvalidFileException) as exc:
        sys.exit(f'Target build failed: {exc}')
