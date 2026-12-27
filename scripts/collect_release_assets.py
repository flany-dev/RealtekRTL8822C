#!/usr/bin/env python3
"""Collect the public ZIPs after the Ethernet and Skywalk build checks."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import plistlib
import shutil
import tempfile
import zipfile

from create_release_archive import create_archive


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def verify_skywalk(contents, profile, target):
    plist = (contents / "Info.plist").read_bytes()
    info = plistlib.loads(plist)
    artifact = target["configurations"][profile]
    executable = contents / "MacOS/RTL8822CSkywalk"
    if (info["CFBundleVersion"] != target["version"]
            or info["RTL8822CConfiguration"] != profile
            or info["RTL8822CTarget"]["build"] != target["build"]
            or sha256(plist) != artifact["plist_sha256"]
            or sha256(executable.read_bytes()) != artifact["executable_sha256"]):
        raise ValueError(f"{profile} Skywalk bundle does not match target.json")


def verify_archive(path, root, required):
    with zipfile.ZipFile(path) as archive:
        entries = archive.namelist()
        if archive.testzip() or len(entries) != len(set(entries)):
            raise ValueError(f"invalid archive: {path.name}")
        expected = {f"{root}/{name}" for name in required}
        directories = {str(parent) + "/" for name in expected
                       for parent in PurePosixPath(name).parents if parent.parts}
        if set(entries) != expected | directories:
            raise ValueError(f"unexpected release contents: {path.name}")
        for name, source in required.items():
            contents = archive.read(f"{root}/{name}")
            if contents != source.read_bytes():
                raise ValueError(f"{path.name} contains stale data for {name}")
            if any(marker in contents for marker in (b"/Users/", b"/Volumes/", b"/var/folders/")):
                raise ValueError(f"{path.name} contains a local path in {name}")


def collect(build_number):
    build = Path("build")
    version = Path("VERSION").read_text().strip()
    target = json.loads((build / "target.json").read_text())
    if (target["build"] != build_number
            or target["version"] != Path("skywalk/VERSION").read_text().strip()):
        raise ValueError("Skywalk target.json does not identify the release target")
    if "station_region" in target or target.get("station_default") != "US":
        raise ValueError("public assets require the default Skywalk region policy")
    output = build / "release-assets"
    with tempfile.TemporaryDirectory(dir=build) as tmp:
        stage = Path(tmp) / "assets"
        stage.mkdir()
        for profile in ("Debug", "Release"):
            directory = build / profile
            native = directory / "RTL8822CSkywalk.kext"
            verify_skywalk(native / "Contents", profile, target)
            native_zip = stage / f"RTL8822CSkywalk-{target['version']}-{build_number}-{profile}.zip"
            create_archive(native, native_zip)
            verify_archive(native_zip, native.name, {
                name: native / name for name in (
                    "Contents/Info.plist", "Contents/MacOS/RTL8822CSkywalk",
                    "Contents/Resources/LICENSE", "Contents/Resources/THIRD_PARTY_NOTICES.md",
                    "Contents/Resources/licenses/Realtek-firmware",
                    "Contents/Resources/licenses/rtw88-BSD-3-Clause",
                    "Contents/Resources/licenses/wireless-regdb",
                )
            })
            ethernet_name = f"RealtekRTL8822C-{version}-{profile}"
            ethernet = directory / "RealtekRTL8822C.kext"
            ethernet_zip = stage / (ethernet_name + ".zip")
            shutil.copyfile(build / "package" / ethernet_zip.name, ethernet_zip)
            prefix = ethernet.name + "/" if profile == "Debug" else ""
            required = {prefix + name: ethernet / name for name in (
                "Contents/Info.plist", "Contents/MacOS/RealtekRTL8822C",
                "Contents/Resources/LICENSE", "Contents/Resources/LICENCE.rtlwifi_firmware.txt",
                "Contents/Resources/rtw88-BSD-3-Clause",
            )}
            if profile == "Debug":
                required["rtl8822cctl"] = directory / "rtl8822cctl"
            verify_archive(ethernet_zip, ethernet_name if profile == "Debug" else ethernet.name, required)
        app = build / "app/RealtekRTL8822CMenu.app"
        app_zip = stage / f"RealtekRTL8822CMenu-{version}.zip"
        shutil.copyfile(build / "package" / app_zip.name, app_zip)
        verify_archive(app_zip, app.name, {
            name: app / name for name in (
                "Contents/Info.plist", "Contents/MacOS/RealtekRTL8822CMenu",
                "Contents/Resources/LICENSE", "Contents/Resources/AppIcon.icns",
                "Contents/_CodeSignature/CodeResources",
            )
        })
        sums = [f"{sha256(path.read_bytes())}  {path.name}\n" for path in sorted(stage.glob("*.zip"))]
        (stage / "SHA256SUMS.txt").write_text("".join(sums))
        prior = Path(tmp) / "previous"
        if output.exists():
            output.rename(prior)
        try:
            stage.rename(output)
        except OSError:
            if prior.exists():
                prior.rename(output)
            raise
    print(f"Verified release ZIPs and SHA-256 checksums in {output}/")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_number")
    collect(parser.parse_args().build_number)
