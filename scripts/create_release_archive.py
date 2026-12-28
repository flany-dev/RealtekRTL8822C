#!/usr/bin/env python3
"""Create a deterministic release ZIP without AppleDouble metadata."""

from __future__ import annotations

import argparse
import pathlib
import stat
import tempfile
import zipfile


FIXED_TIME = (2026, 1, 1, 0, 0, 0)
PRIVATE_NAMES = {"agents.md", "internal", "scripts", "__macosx", "__pycache__"}
PRIVATE_SUFFIXES = {
    ".ips", ".jsonl", ".kc", ".log", ".logarchive", ".mobileprovision",
    ".p12", ".panic", ".pcap", ".pcapng", ".py", ".pyc", ".sh",
}
LOCAL_PATH_MARKERS = (b"/Users/", b"/Volumes/", b"/var/folders/")


def verify_entry(path: pathlib.PurePosixPath, data: bytes) -> None:
    if (any(part.startswith(".") or part.lower() in PRIVATE_NAMES
            or pathlib.PurePosixPath(part).suffix.lower() in PRIVATE_SUFFIXES
            for part in path.parts)
            or (path.suffix.lower() == ".md" and "audit" in path.stem.lower())):
        raise ValueError(f"private or unexpected archive entry: {path}")
    if any(marker in data for marker in LOCAL_PATH_MARKERS):
        raise ValueError(f"machine-local path in archive entry: {path}")


def add_directory(archive: zipfile.ZipFile, name: str) -> None:
    verify_entry(pathlib.PurePosixPath(name), b"")
    info = zipfile.ZipInfo(name.rstrip("/") + "/", FIXED_TIME)
    info.create_system = 3
    info.external_attr = (stat.S_IFDIR | 0o755) << 16
    archive.writestr(info, b"")


def add_file(archive: zipfile.ZipFile, path: pathlib.Path, name: str) -> None:
    data = path.read_bytes()
    verify_entry(pathlib.PurePosixPath(name), data)
    info = zipfile.ZipInfo(name, FIXED_TIME)
    info.create_system = 3
    mode = 0o755 if path.stat().st_mode & stat.S_IXUSR else 0o644
    info.external_attr = (stat.S_IFREG | mode) << 16
    info.compress_type = zipfile.ZIP_DEFLATED
    archive.writestr(info, data, compresslevel=9)


def create_archive(source: pathlib.Path, output: pathlib.Path) -> None:
    if source.is_symlink():
        raise ValueError(f"unexpected release symlink: {source}")
    source = source.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    root = source.name
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        candidate = pathlib.Path(temp) / output.name
        with zipfile.ZipFile(candidate, "w") as archive:
            add_directory(archive, root)
            for path in sorted(source.rglob("*"), key=lambda item: item.as_posix()):
                relative = pathlib.PurePosixPath(root, *path.relative_to(source).parts)
                if path.is_symlink():
                    raise ValueError(f"unexpected release symlink: {relative}")
                if path.is_dir():
                    add_directory(archive, relative.as_posix())
                elif path.is_file():
                    add_file(archive, path, relative.as_posix())
                else:
                    raise ValueError(f"unsupported release entry: {relative}")
        candidate.replace(output)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    if not args.source.is_dir():
        parser.error(f"source directory does not exist: {args.source}")
    create_archive(args.source, args.output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
