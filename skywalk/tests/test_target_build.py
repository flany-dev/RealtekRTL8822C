#!/usr/bin/env python3
"""Exercise the real Make entry points with temporary, never-booted KC fixtures."""
import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from check_skywalk_vtable import KC_PATH, KC_SHA256_BY_BUILD, vtable_symbol
from build_layout import CRYPTO, source_path
from build_target import FIRMWARE_SHA256, firmware_input, kernel_headers
from target_abi import (CONTROLLER_START, DISPATCH, GET_OFFICE, KC_RELATIVE, POST, POST_SYNC,
                        VERSION_PLIST, function, protocol_consumers, read_target, select_profile)


def volume(root, build, kc):
    metadata = root / VERSION_PLIST
    metadata.parent.mkdir(parents=True)
    metadata.write_bytes(plistlib.dumps({'ProductVersion': '15.9', 'ProductBuildVersion': build}))
    path = root / KC_RELATIVE
    path.parent.mkdir(parents=True)
    if isinstance(kc, Path):
        path.symlink_to(kc)
    else:
        path.write_bytes(kc)
    return path


def shifted_fixture(native, kc):
    data = bytearray(kc.read_bytes())
    for symbol in (GET_OFFICE, POST, POST_SYNC, DISPATCH, CONTROLLER_START):
        image, start, code = function(native, symbol)
        old = struct.pack('<I', 0xb08)
        assert code.count(old) == 1
        pos = image.filepos(start, len(code)) + code.index(old)
        data[pos:pos+4] = struct.pack('<I', 0xb40)
    # The abstract methods are pure. Update both concrete suppliers and both
    # actual IOUC consumers. Changing only a vtable must be rejected.
    for cls in ('AppleBCMWLANInfraProtocol', 'AppleBCMWLANSkywalkInterface'):
        sym = vtable_symbol(cls)
        owner, = native.owners[sym]
        a = owner.filepos(owner.defined[sym] + 590*8, 16)
        data[a:a+8], data[a+8:a+16] = data[a+8:a+16], data[a:a+8]
    for idx, (_, symbol) in enumerate(protocol_consumers(native), 465):
        if idx in (588, 589):
            im, start, code = function(native, symbol)
            operand = bytes.fromhex('488b80') + struct.pack('<I', idx*8)
            assert code.count(operand) == 1
            pos = im.filepos(start, len(code)) + code.index(operand) + 3
            data[pos:pos+4] = struct.pack('<I', (1177 - idx)*8)
    return data


def run_suite(tmp, reference_kc):
    # Build with paths unlike the driver checkout; the checkout and its accepted
    # binaries remain untouched. No private binary or generated SDK file is archived.
    project = tmp / 'source tree'
    project.mkdir()
    for name in ('Makefile', 'VERSION', 'Info.plist', 'LICENSE', 'THIRD_PARTY_NOTICES.md'):
        shutil.copy2(ROOT / name, project / name)
    for name in ('src', 'include', 'scripts', 'abi', 'mk', 'tests', 'licenses'):
        shutil.copytree(ROOT / name, project / name, ignore=shutil.ignore_patterns('build', '__pycache__'))
    for name in CRYPTO:
        shutil.copy2(source_path(name), project / name)
    firmware = tmp / 'external inputs/rtw8822c_fw.bin'
    firmware.parent.mkdir()
    firmware.write_bytes(firmware_input())
    sdk = tmp / 'Kernel SDK'
    sdk.mkdir()
    (sdk / 'Headers').symlink_to(kernel_headers() / 'Headers', target_is_directory=True)
    native, meta, _, _ = read_target(kc_override=reference_kc)
    reference_build = meta['build']
    assert reference_build in ('24H32', '24H350') and native.sha256 == KC_SHA256_BY_BUILD[reference_build]
    profile = select_profile(native)[0]
    alias, shifted = tmp / 'Unlisted build', tmp / 'Changed ABI'
    volume(alias, '24Z810', reference_kc)
    data = shifted_fixture(native, reference_kc)
    kc = volume(shifted, '24Z811', data)

    def make(root, *goals, success=True, extra=()):
        env = {k: v for k, v in os.environ.items() if k not in ('ABI_KC', 'ABI_BUILD', 'TARGET_ROOT', 'MAKEFLAGS', 'MFLAGS', 'MAKELEVEL', 'SKYWALK_REGION')}
        env['RTL8822C_FIRMWARE'] = str(firmware)
        cmd = ['/usr/bin/make', '-j3', *goals, f'TARGET_ROOT={root}', f'MAC_KERNEL_SDK={sdk}', *extra]
        res = subprocess.run(cmd, cwd=project, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        assert (res.returncode == 0) == success, f'{cmd}: {res.returncode}\n{res.stdout[-4500:]}'
        return res.stdout

    with concurrent.futures.ThreadPoolExecutor() as pool:
        jobs = [pool.submit(make, alias, 'all'), pool.submit(make, shifted, 'release')]
        for job in jobs:
            job.result()
    out = project / 'build/targets'
    def finished(build, config):
        directory, = (out / build).iterdir()
        plist = directory / config / 'RTL8822CSkywalk.kext/Contents/Info.plist'
        return directory, plistlib.loads(plist.read_bytes())['RTL8822CTarget']
    ad, at = finished('24Z810', 'Debug')
    sd, st = finished('24Z811', 'Release')
    assert 'station_region' not in at and at['station_default'] == 'US'
    assert 'unsupported SKYWALK_REGION' in make(alias, 'debug', success=False, extra=['SKYWALK_REGION=DB'])
    make(alias, 'all', extra=['SKYWALK_REGION=00'])
    restricted = finished('24Z810','Release')[1]
    assert restricted['station_region'] == '00' and 'station_default' not in restricted
    make(alias, 'all', extra=['SKYWALK_REGION=DZ'])
    assert finished('24Z810','Release')[1]['station_region'] == 'DZ'
    make(alias, 'all')
    assert 'station_region' not in finished('24Z810','Debug')[1]
    assert at['build'] == '24Z810' and at['post_office_field'] == 0xb08
    assert st['build'] == '24Z811' and st['post_office_field'] == 0xb40
    assert (ad/'Debug').exists() and (ad/'Release').exists() and not (sd/'Debug').exists()
    current = (sd / 'current').resolve()
    before = (sd / 'target.json').read_bytes()
    assert st['firmware_sha256'] == at['firmware_sha256'] == FIRMWARE_SHA256
    bad = tmp / 'invalid firmware.bin'
    assert 'set RTL8822C_FIRMWARE' in make(shifted, 'release', success=False, extra=[f'RTL8822C_FIRMWARE={bad}'])
    bad.write_bytes(bytes(firmware.stat().st_size))
    assert 'firmware digest' in make(shifted, 'release', success=False, extra=[f'RTL8822C_FIRMWARE={bad}'])
    assert (sd / 'current').resolve() == current and (sd / 'target.json').read_bytes() == before
    print('PASS: absent and corrupted external firmware rejected before publication')
    require_no_compile = make(shifted, 'release')
    assert ' -c "src/' not in require_no_compile and (sd / 'current').resolve() == current
    assert before == (sd / 'target.json').read_bytes()
    # An isolated collection supplies the kernel minimum deployment version,
    # even when only the product build label is known to its caller.
    bare = tmp / 'archived BootKC.kc'
    bare.symlink_to(kc)
    assert 'supply TARGET_ROOT or ABI_BUILD' in make('', 'release', success=False, extra=[f'ABI_KC={bare}'])
    make('', 'release', extra=[f'ABI_KC={bare}', 'ABI_BUILD=24Z812'])
    bd, bt = finished('24Z812', 'Release')
    assert bt['deployment_target'] == st['deployment_target'] and bt['build_source'] == 'explicit ABI_BUILD'
    recovered = tmp / 'Archived system'
    volume(recovered, '24Z812', kc)
    audit = [sys.executable, '-B', str(project/'scripts/audit_release_abi.py'), 'check']
    for args, bundle in ((['--target-root', str(recovered)], bd), (['--kc', str(bare), '--build', '24Z811'], sd)):
        subprocess.run([*audit, *args, str(bundle/'Release/RTL8822CSkywalk.kext')], check=True,
                       stdout=subprocess.DEVNULL)
    # Alter a copy, never the selected generation. Standalone audit must catch both.
    sample = tmp / 'Release/RTL8822CSkywalk.kext'
    shutil.copytree(sd/'Release/RTL8822CSkywalk.kext', sample)
    extra = sample / 'Contents/Resources/local-only.py'
    extra.write_text('# private fixture')
    result = subprocess.run([*audit, '--target-root', str(shifted), str(sample)], text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    assert result.returncode and 'unexpected bundle contents' in result.stdout, result.stdout
    extra.unlink()
    for name in ('Resources/licenses/Realtek-firmware', 'Resources/licenses/wireless-regdb', 'MacOS/RTL8822CSkywalk'):
        path = sample / 'Contents' / name
        original = path.read_bytes()
        offset = original.index(firmware.read_bytes()) if name.startswith('MacOS') else 0
        corrupted = bytearray(original)
        corrupted[offset] ^= 1
        path.write_bytes(corrupted)
        result = subprocess.run([*audit, '--target-root', str(shifted), str(sample)], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        assert result.returncode and ('changed notice' if name.startswith('Resources') else 'embedded firmware') in result.stdout, result.stdout
        path.write_bytes(original)
    print('PASS: standalone bundle audit rejected extra files, a changed notice and altered embedded firmware')
    duplicate = project / 'abi/duplicate.json'
    duplicate.write_text(json.dumps(profile))
    try:
        assert 'ambiguous WLAN ABI profiles' in make(shifted, 'release', success=False)
        assert (sd / 'current').resolve() == current
    finally:
        duplicate.unlink()
    # A compiler error on a previously published target must not replace it.
    source = project / 'src/RTL8822CSkywalk_info.c'
    saved = source.read_bytes()
    source.write_bytes(b'#error expected compiler-failure control\n' + saved)
    try:
        msg = make(shifted, 'release', success=False)
        assert 'expected compiler-failure control' in msg and (sd/'current').resolve() == current
    finally:
        source.write_bytes(saved)
    make(shifted, 'clean', extra=['-n'])
    assert (sd/'current').resolve() == current and (sd/'Release').exists()
    # Concurrent requests for the same target use the lock and merge profiles.
    with concurrent.futures.ThreadPoolExecutor() as pool:
        jobs = [pool.submit(make, shifted, 'debug'), pool.submit(make, shifted, 'release')]
        for job in jobs:
            job.result()
    assert set(json.loads((sd/'target.json').read_text())['configurations']) == {'Debug', 'Release'}
    current = (sd / 'current').resolve()
    checked = make(shifted, 'check')
    assert 'Target controller declaration probe: compile-only checks passed.' in checked
    assert (sd / 'current').resolve() == current
    # Restore just the getter; independent consumer/producer evidence must disagree.
    im, start, code = function(native, GET_OFFICE)
    pos = im.filepos(start, len(code)) + code.index(struct.pack('<I', 0xb08))
    data[pos:pos+4] = struct.pack('<I', 0xb08)
    kc.write_bytes(data)
    msg = make(shifted, 'all', success=False)
    assert 'disagree' in msg and (sd/'current').resolve() == current and len(list((out/'24Z811').iterdir())) == 1
    assert 'does not match target volume' in make(alias, 'release', success=False, extra=[f'ABI_KC={kc}'])
    assert 'differs from target volume' in make(alias, 'release', success=False, extra=['ABI_BUILD=24Z999'])
    (alias / KC_RELATIVE).unlink()
    assert 'No such file' in make(alias, 'debug', success=False)
    assert not (project / 'build/Debug').exists()  # offline work never replaces a host bundle
    if plistlib.loads((Path('/') / VERSION_PLIST).read_bytes()).get('ProductBuildVersion') == reference_build:
        make('/', 'all')
        host = project / 'build'
        snapshot = (host / 'Debug').resolve(), (host / 'target.json').read_bytes()
        archive = tmp / 'reference archive.kc'
        archive.symlink_to(reference_kc)
        make('', 'release', extra=[f'ABI_KC={archive}', f'ABI_BUILD={reference_build}'])
        assert (host / 'Debug').exists() and (host / 'Release').exists()
        assert snapshot == ((host / 'Debug').resolve(), (host / 'target.json').read_bytes())
        make('/', 'release')
        assert snapshot == ((host / 'Debug').resolve(), (host / 'target.json').read_bytes())
        print('PASS: archive of the host KC preserved the selected host Debug, Release and manifest; host release-only rebuild recovered the matching pair.')
    make(alias, 'clean')
    assert not out.exists()
    print('PASS: renamed volume, parallel targets/profiles, field and IOUC reordering, full make check on shifted ABI, incremental rebuild, standalone KC build and cross-audit, compiler failure, ambiguous profile, drift, mixed/missing KC, dry run, clean and rollback')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-kc', type=Path, default=KC_PATH, help='24H32 or 24H350 reference BootKC used to derive test fixtures')
    args = parser.parse_args()
    scratch = ROOT / 'build'
    scratch.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch, prefix='target-integration-') as tmp:
        run_suite(Path(tmp), args.reference_kc.resolve(strict=True))
