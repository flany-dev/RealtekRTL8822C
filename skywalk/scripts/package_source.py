#!/usr/bin/env python3
"""Write a reproducible source-only archive from reviewed build inputs."""
import fcntl
import gzip
import hashlib
import io
import os
from pathlib import Path
import re
import tarfile
import tempfile

from build_layout import BUILD, ROOT, CRYPTO, source_path

# List inputs explicitly. A developer's checkout can also contain proprietary
# collections, generated firmware, device captures and private local tools.
FILES = """
Makefile VERSION Info.plist LICENSE THIRD_PARTY_NOTICES.md README.md RELEASE_NOTES.md docs/BUILD.md docs/DIAGNOSTICS.md docs/WLAN_ABI.md docs/INTEGRATION_AUDIT.md
licenses/Realtek-firmware licenses/rtw88-BSD-3-Clause
mk/kext.mk abi/infra_protocol.def abi/sequoia-x86_64.json abi/sequoia-x86_64-24H350.json
scripts/package_source.py scripts/build_layout.py scripts/build_target.py scripts/target_abi.py scripts/audit_release_abi.py scripts/capture_station.py
scripts/check_controller_abi24g720.sh scripts/check_safety.sh scripts/check_skywalk_vtable.py
scripts/check_scan_completion_abi.py scripts/check_join_completion_abi.py
include/RtwStationRules.hpp licenses/wireless-regdb include/RtwTxPower.hpp include/RtwWpaStation.hpp tests/test_wpa_station.cpp include/RtwWlanTypes.hpp include/IO80211Controller24G720.hpp include/IO80211Dependencies.hpp include/IO80211FaultReporter.hpp
include/IO80211SkywalkABI24G720.hpp src/RtwBootTarget.c include/RtwBootTarget.h include/RtwChannel20.hpp
include/RtwControlSnapshot24G720.hpp include/RtwDataPath.hpp include/RtwDmaMapping.hpp src/RtwFaultReporter.cpp
include/RtwFaultReporter.hpp include/RtwJoin.hpp include/RtwJoinCompletion24G720.hpp include/RtwMgmtReport.hpp
include/RtwMgmtTransaction.hpp include/RtwMgmtTx.hpp include/RtwOpenJoin.hpp include/RtwPassiveScan.hpp
include/RtwRxRing.hpp include/RtwRxScanCache.hpp src/RtwRxScanResult24G720.cpp include/RtwRxScanResult24G720.hpp
include/RtwRxScanSnapshot.hpp include/RtwRxSchedule.hpp include/RtwRxSignal.hpp include/RtwScanCompletion.hpp
include/RtwScanResult24G720.hpp include/RtwStationMac.hpp include/RtwStationPolicy.hpp src/RTL8822CSkywalkInterface.cpp
include/RTL8822CSkywalkInterface.hpp src/RTL8822CSkywalk.cpp include/RTL8822CSkywalk.hpp
src/RTL8822CSkywalk_info.c include/power_seq.h include/rtw8822c_tables.h
tests/controller_abi24g720_probe.cpp tests/test_boot_target.c tests/test_channel20.cpp
tests/test_control_snapshot.cpp tests/test_data_path.cpp tests/test_dma_mapping.cpp tests/test_join.cpp
tests/test_mgmt_report.cpp tests/test_mgmt_tx.cpp tests/test_open_join.cpp tests/test_rx_ring.cpp
tests/test_rx_scan_result.cpp tests/test_rx_schedule.cpp tests/test_scan_completion.cpp
tests/test_scan_result_payload.cpp tests/test_skywalk_vtable.py tests/test_station_mac.cpp
tests/test_station_policy.cpp tests/test_target_abi.py tests/test_target_build.py
""".split() + list(CRYPTO)


def package():
    version = (ROOT / 'VERSION').read_text().strip()
    if not re.fullmatch(r'\d+\.\d+\.\d+', version) or len(set(FILES)) != len(FILES):
        raise ValueError('invalid version or duplicate source member')
    name = 'RTL8822CSkywalk-' + version + '-source'
    dest = BUILD / (name + '.tar.gz')
    with tempfile.TemporaryDirectory(dir=BUILD) as temp:
        candidate = Path(temp) / dest.name
        with candidate.open('wb') as raw, gzip.GzipFile(filename='', fileobj=raw, mode='wb', mtime=0) as stream, \
                tarfile.open(fileobj=stream, mode='w', format=tarfile.USTAR_FORMAT) as archive:
            for rel in sorted(FILES):
                path = source_path(rel)
                if path.resolve(strict=True) != path or not path.is_file():
                    raise ValueError('external or nonregular source member: ' + rel)
                data = path.read_bytes()
                if b'\0' in data or re.search(rb'/Users/[A-Za-z0-9._-]+/', data):
                    raise ValueError('binary or host-specific source member: ' + rel)
                item = tarfile.TarInfo(name + '/' + rel)
                item.size = len(data)
                item.mode = 0o755 if rel.endswith('.sh') else 0o644
                archive.addfile(item, io.BytesIO(data))
        os.replace(candidate, dest)
    print(hashlib.sha256(dest.read_bytes()).hexdigest(), dest)


if __name__ == '__main__':
    if BUILD.is_symlink():
        raise ValueError('build must be a directory in the project')
    BUILD.mkdir(exist_ok=True)
    with (BUILD / '.target.lock').open('a+b') as lock:
        fcntl.flock(lock, fcntl.LOCK_SH)
        package()
