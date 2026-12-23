#!/usr/bin/env python3
"""Compare the built interface vtable with a pinned macOS FILESET.

No source-header-derived expectations, SDK ABI assumptions, or flat KC offsets.
This checks slot identity and mangled arguments, not return types or payloads.
"""

import argparse
from bisect import bisect_right
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import uuid

KC_PATH = Path("/System/Library/KernelCollections/BootKernelExtensions.kc")
DEFAULT_BUILD = "24G720"
KC_SHA256_BY_BUILD = {
    "24G720": "56cdedb7f188d70f819761121579615340bb1890bc9ce955b41f26a515548ab6",
    "24H32": "cd013c14a7f21dbb8181fb06c44e079de8646b6a674abe21f6e47f42e8979af3",
    "24H350": "6e7585bbb5878c2875f6d93e3d9e99c1c669f0ac568e0bf021dbc74dd6e15bd2",
}
PROJECT_ROOT = Path(__file__).resolve().parent.parent
INTERFACE_CLASS = "RTL8822CSkywalkInterface"
NATIVE_TABLES = (
    ("IOSkywalkInterface", 0x8e8),
    ("IOSkywalkNetworkInterface", 0xa78),
    ("IOSkywalkEthernetInterface", 0xb18),
    ("IO80211SkywalkInterface", 0xe78),
    ("IO80211InfraInterface", 0xea0),
    ("IO80211InfraProtocol", 0x1490),
    ("AppleBCMWLANInfraProtocol", 0x1490),
    ("AppleBCMWLANSkywalkInterface", 0x1498),
)
INTERFACE_SPAN = 0x1490
FIRST_METHOD = 2
LAST_METHOD = 656


class ABIError(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise ABIError(message)


def vtable_symbol(class_name):
    return "__ZTV" + str(len(class_name)) + class_name


class MachO:
    def __init__(self, data, offset=0, name=""):
        self.data = data
        self.name = name
        self.segments = []
        self.files = []
        self.sections = {}
        self.fixup_formats = None
        self.build_version = None
        self.symbols = []
        self.undefined = set()
        self.external = set()
        self.defined = {}
        self.names_at = {}
        self.relocations = {}
        self.uuid = None
        self._ordered_symbols = None
        magic, cpu, _, self.filetype, count, command_bytes, _, _ = self.unpack(
            "<8I", offset)
        require(magic == 0xfeedfacf and cpu == 0x1000007,
                name + ": expected x86_64 Mach-O")
        position = offset + 32
        command_end = position + command_bytes
        self.bounds(position, command_bytes)
        symtab = None
        dysymtab = None
        for _ in range(count):
            command, size = self.unpack("<II", position)
            require(size >= 8 and position + size <= command_end,
                    name + ": invalid load command")
            if command == 0x19:  # LC_SEGMENT_64, offsets are collection-relative.
                require(size >= 72, "short segment command")
                seg, vm, vm_size, filepos, file_size, _, _, sections, _ = self.unpack(
                    "<16sQQQQiiII", position + 8)
                require(size >= 72 + sections * 80, "short section array")
                self.bounds(filepos, file_size)
                self.segments.append((vm, vm_size, filepos, file_size,
                                      seg.rstrip(b"\0").decode()))
                for index in range(sections):
                    sec, owner, addr, length = self.unpack("<16s16sQQ", position + 72 + 80 * index)
                    self.sections[(owner.rstrip(b"\0"), sec.rstrip(b"\0"))] = (addr, length)
            elif command == 0x80000035:  # LC_FILESET_ENTRY
                require(size >= 32, "short FILESET entry")
                _, filepos, name_offset, _ = self.unpack("<QQII", position + 8)
                require(32 <= name_offset < size, "invalid FILESET name offset")
                entry_name = self.cstring(position + name_offset, position + size)
                self.files.append((entry_name, filepos))
            elif command == 0x1b:
                require(size == 24 and self.uuid is None, "invalid UUID command")
                self.uuid = str(uuid.UUID(bytes=bytes(data[position + 8:position + 24]))).upper()
            elif command == 0x32:  # LC_BUILD_VERSION of the individual Mach-O image.
                require(size >= 24 and self.build_version is None, "invalid build version command")
                platform, minimum, _, tools = self.unpack("<4I", position + 8)
                require(size == 24 + 8 * tools, "invalid build tool array")
                self.build_version = platform, (minimum >> 16, minimum >> 8 & 255, minimum & 255)
            elif command == 0x80000034 and self.filetype == 0xc:
                require(size == 16 and self.fixup_formats is None, "invalid chained fixups command")
                off, length = self.unpack("<II", position + 8)
                self.bounds(off, length)
                require(length >= 28, "short chained fixups header")
                version, starts, _, _, imports, _, _ = self.unpack("<7I", off)
                require(version == 0 and imports == 0 and 28 <= starts <= length - 4,
                        "unsupported BootKC fixup header")
                count, = self.unpack("<I", off + starts)
                require(count <= (length - starts - 4) // 4, "truncated fixup starts")
                self.fixup_formats = set()
                for delta, in struct.iter_unpack("<I", data[off+starts+4:off+starts+4+count*4]):
                    if delta == 0:
                        continue
                    require(4 + count * 4 <= delta <= length - starts - 22, "invalid fixup segment")
                    segsize, _, fmt = self.unpack("<IHH", off + starts + delta)
                    require(22 <= segsize <= length - starts - delta, "truncated fixup segment")
                    self.fixup_formats.add(fmt)
            elif command == 2:
                require(size == 24 and symtab is None, "invalid symbol command")
                symtab = self.unpack("<4I", position + 8)
            elif command == 0xb:
                require(size == 80 and dysymtab is None, "invalid dysymtab command")
                dysymtab = self.unpack("<18I", position + 8)
            position += size
        require(position == command_end, name + ": load command extent mismatch")
        if symtab:
            symbol_offset, symbol_count, strings, string_size = symtab
            self.bounds(symbol_offset, symbol_count * 16)
            self.bounds(strings, string_size)
            for index in range(symbol_count):
                string_index, kind, _, _, value = self.unpack(
                    "<IBBHQ", symbol_offset + index * 16)
                require(string_index < string_size, "invalid symbol string index")
                symbol = self.cstring(strings + string_index, strings + string_size)
                self.symbols.append(symbol)
                if not kind & 0xe0 and kind & 1 and kind & 0xe in (2, 0xe):
                    self.external.add(symbol)
                if not kind & 0xe0 and kind & 0xe == 0:
                    self.undefined.add(symbol)
                if not kind & 0xe0 and kind & 0xe in (2, 0xe):
                    self.defined[symbol] = value
                    self.names_at.setdefault(value, set()).add(symbol)
        if dysymtab:
            ext_offset, ext_count = dysymtab[14:16]
            self.bounds(ext_offset, ext_count * 8)
            for index in range(ext_count):
                address, bits = self.unpack("<iI", ext_offset + index * 8)
                symbol_index = bits & 0xffffff
                require(symbol_index < len(self.symbols), "invalid relocation symbol")
                require(address not in self.relocations, "duplicate external relocation")
                self.relocations[address] = (
                    self.symbols[symbol_index], (bits >> 24) & 1,
                    (bits >> 25) & 3, (bits >> 27) & 1, bits >> 28)

    def bounds(self, offset, size):
        require(0 <= offset <= len(self.data) and 0 <= size <= len(self.data) - offset,
                self.name + ": truncated or invalid file range")

    def unpack(self, fmt, offset):
        self.bounds(offset, struct.calcsize(fmt))
        return struct.unpack_from(fmt, self.data, offset)

    def cstring(self, start, end):
        self.bounds(start, end - start)
        terminal = self.data.find(b"\0", start, end)
        require(terminal >= start, self.name + ": unterminated string")
        return self.data[start:terminal].decode()

    def filepos(self, address, size=8):
        matches = {offset + address - vm
                   for vm, _, offset, file_size, _ in self.segments
                   if vm <= address and address + size <= vm + file_size}
        require(len(matches) == 1,
                f"{self.name}: ambiguous/unmapped VM range {address:#x}+{size:#x}")
        result = matches.pop()
        self.bounds(result, size)
        return result

    def word(self, address):
        return self.unpack("<Q", self.filepos(address))[0]

    def symbol_end(self, start):
        if self._ordered_symbols is None:
            self._ordered_symbols = sorted(self.names_at)
        index = bisect_right(self._ordered_symbols, start)
        require(index < len(self._ordered_symbols), f"{self.name}: no symbol after {start:#x}")
        return self._ordered_symbols[index]

    def table_words(self, symbol, expected_span):
        require(symbol in self.defined, self.name + ": missing " + symbol)
        start = self.defined[symbol]
        end = self.symbol_end(start)
        require(end - start == expected_span,
                f"{self.name}: table span {end - start:#x}, expected {expected_span:#x}")
        words = [self.word(address) for address in range(start, end, 8)]
        require(words[:2] == [0, 0] and words[-1] == 0,
                self.name + ": unexpected table headers/terminal")
        return start, words


def canonical(symbol):
    # Preserve the entire mangled argument suffix, const qualifier and D0/D1/D2.
    # Only the declaring class differs for a legitimate override.
    match = re.match(r"^__ZN(K?)([0-9]+)", symbol)
    require(match is not None, "unresolved/non-method vtable target: " + symbol)
    length = int(match.group(2))
    start = match.end()
    owner = symbol[start:start + length]
    suffix = symbol[start + length:]
    require(owner and suffix and re.match(r"([0-9]+|D[012])", suffix),
            "unrecognized method encoding: " + symbol)
    return owner, match.group(1) + suffix


def method_key(symbols):
    keys = {canonical(symbol)[1] for symbol in symbols}
    require(len(keys) == 1, "ambiguous vtable target: " + ", ".join(sorted(symbols)))
    return keys.pop()


class NativeABI:
    def __init__(self, path=KC_PATH, *, build=DEFAULT_BUILD):
        require(build in KC_SHA256_BY_BUILD, "unrecognized macOS build: " + build)
        data = path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        require(digest == KC_SHA256_BY_BUILD[build],
                f"{path}: unrecognized KC SHA-256 {digest}; expected exact {build}")
        self._read(data, path, build, digest)

    @classmethod
    def for_target(cls, data, path, build):
        """Parse an explicit build target; the caller must qualify its contracts."""
        image = cls.__new__(cls)
        image._read(data, path, build, hashlib.sha256(data).hexdigest())
        return image

    def _read(self, data, path, build, digest):
        self.build = build
        self.sha256 = digest
        top = MachO(data, name=str(path))
        require(top.filetype == 0xc and top.files, "KC is not a FILESET")
        require(len({name for name, _ in top.files}) == len(top.files), "duplicate BootKC image")
        require(len({offset for _, offset in top.files}) == len(top.files), "duplicate FILESET image offset")
        self.uuid = top.uuid
        self.collection = top
        require(self.uuid and top.fixup_formats == {11}, "unaudited BootKC chained pointer format")
        # The audited BootKC images use the lowest VM segment as their cache base.
        self.base = min(vm for vm, vm_size, _, _, _ in top.segments if vm_size)
        self.images = [MachO(data, offset, name) for name, offset in top.files]
        self.names_at = {}
        self.owners = {}
        for image in self.images:
            for symbol, address in image.defined.items():
                self.names_at.setdefault(address, set()).add(symbol)
                self.owners.setdefault(symbol, []).append(image)
        self.tables = []
        for class_name, span in NATIVE_TABLES:
            symbol = vtable_symbol(class_name)
            candidates = self.owners.get(symbol, [])
            require(len(candidates) == 1, "missing/ambiguous native table: " + symbol)
            owner = candidates[0]
            start, words = owner.table_words(symbol, span)
            entries = []
            for raw in words[2:-1]:
                address = self.decode(raw)
                require(address in self.names_at,
                        f"{class_name}: unresolved native target {address:#x}")
                entries.append(self.names_at[address])
            self.tables.append((class_name, start, owner.filepos(start), entries))
        # Abstract parent tables have pure slots. Resolve their contracts from
        # the native concrete subclass, excluding its extra hardware start().
        concrete = self.tables[-1][3]
        self.expected = [method_key(names) for names in concrete[:655]]
        require(len(self.expected) == 655, "incomplete native callable table")
        self.allowed_owners = {canonical(symbol)[0] for names in concrete
                               for symbol in names}
        self.allowed_owners.update(name for name, _ in NATIVE_TABLES)
        self.allowed_owners.add(INTERFACE_CLASS)

    def decode(self, value):
        if value == 0 or value >> 48 == 0xffff:
            return value
        require((value >> 30) & 3 == 0, "unresolved chained cache level")
        require(value >> 63 == 0, "unexpected authenticated x86_64 pointer")
        return self.base + (value & 0x3fffffff)


def local_entries(image, native):
    require(image.filetype == 0xb, image.name + ": expected MH_KEXT_BUNDLE")
    require(image.uuid, image.name + ": missing UUID")
    start, words = image.table_words(vtable_symbol(INTERFACE_CLASS), INTERFACE_SPAN)
    entries = []
    for raw_index in range(FIRST_METHOD, LAST_METHOD + 1):
        address = start + raw_index * 8
        if address in image.relocations:
            symbol, relative, width, external, kind = image.relocations[address]
            require((relative, width, external, kind) == (0, 3, 1, 0),
                    f"{image.name}: unexpected relocation at raw {raw_index}")
            require(words[raw_index] == 0, "nonzero external relocation addend")
            require(symbol in native.owners, "native import does not exist: " + symbol)
            names = {symbol}
        else:
            names = image.names_at.get(words[raw_index], set())
            require(names, f"{image.name}: unresolved target at raw {raw_index}")
        for symbol in names:
            require(canonical(symbol)[0] in native.allowed_owners,
                    "target outside the interface class hierarchy: " + symbol)
        entries.append(method_key(names))
    return entries


def mismatches(actual, expected):
    require(len(actual) == len(expected) == 655, "incomplete callable table")
    return [(index + FIRST_METHOD, wanted, got)
            for index, (wanted, got) in enumerate(zip(expected, actual))
            if wanted != got]


def check_shared_vtable_relocations(image, native):
    class_pairs = (
        ("RTL8822CSkywalk", "__ZTV15RTL8822CSkywalk", "__ZTV17IO80211Controller"),
        ("RTL8822CSkywalkInterface", "__ZTV24RTL8822CSkywalkInterface", "__ZTV20IO80211InfraProtocol"),
    )
    rel_targets = {}
    for _, rtw_vt_sym, nat_vt_sym in class_pairs:
        if rtw_vt_sym not in image.defined:
            continue
        nat_owners = native.owners.get(nat_vt_sym, [])
        if len(nat_owners) != 1:
            continue
        nat_im = nat_owners[0]
        nat_start = nat_im.defined[nat_vt_sym]
        rtw_start = image.defined[rtw_vt_sym]
        for raw_idx in range(FIRST_METHOD, LAST_METHOD + 1):
            raw_val = struct.unpack_from("<Q", nat_im.data, nat_im.filepos(nat_start + raw_idx * 8, 8))[0]
            if raw_val == 0:
                break
            va = rtw_start + raw_idx * 8
            if va not in image.relocations:
                continue
            rel_sym = image.relocations[va][0]
            nat_target = frozenset(native.names_at.get(native.decode(raw_val), set()))
            rel_targets.setdefault(rel_sym, set()).add(nat_target)
    collisions = sorted(sym for sym, tgts in rel_targets.items() if len(tgts) > 1)
    require(not collisions,
            f"{image.name}: shared vtable relocation collides across classes: {', '.join(collisions)}")


def check_image(image, native):
    # Kext linking permits unresolved imports. Project-owned C++ storage/calls
    # cannot be supplied by the host, even when every vtable slot matches.
    unresolved_local = sorted(s for s in image.undefined
                              if re.match(r"__ZNK?\d+(?:Rtw[A-Z]|RTL8822C)", s))
    require(not unresolved_local,
            image.name + ": undefined project-local imports: " + ", ".join(unresolved_local))
    differences = mismatches(local_entries(image, native), native.expected)
    if differences:
        details = "\n".join(
            f"  raw {slot}, vptr +{(slot - 2) * 8:#x}: expected {want}; got {got}"
            for slot, want, got in differences[:12])
        raise ABIError(f"{image.name}: {len(differences)} slot/signature mismatches\n{details}")
    check_shared_vtable_relocations(image, native)


def add_kc_arguments(parser, *, require_build=False):
    parser.add_argument("--kc", type=Path,
                        help="Explicit target BootKC for offline inspection (verified against the build's pin)")
    parser.add_argument("--build", choices=KC_SHA256_BY_BUILD, default=DEFAULT_BUILD, required=require_build,
                        help="Expected macOS build" if require_build else "Expected macOS build (default: %(default)s)")
    parser.add_argument("--expected-kc-sha256",
                        help="Optional assertion of the selected build's pinned SHA-256")


def native_from_args(args):
    if args.kc is None:
        os_build = subprocess.check_output(["/usr/bin/sw_vers", "-buildVersion"], text=True).strip()
        require(os_build == args.build, f"host build is not {args.build}: {os_build}")
    if args.expected_kc_sha256 is not None:
        require(args.expected_kc_sha256.lower() == KC_SHA256_BY_BUILD[args.build],
                f"requested KC SHA-256 does not match the pinned digest for {args.build}")
    return NativeABI(args.kc or KC_PATH, build=args.build)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binaries", nargs="*", type=Path)
    add_kc_arguments(parser)
    args = parser.parse_args()
    native = native_from_args(args)
    print(f"KC: macOS build {native.build}, SHA-256 {native.sha256}")
    for name, vm, offset, _ in native.tables:
        print(f"  {name}: VM {vm:#x}, file {offset:#x}")
    binaries = args.binaries or [
        PROJECT_ROOT / "build" / profile / "RTL8822CSkywalk.kext/Contents/MacOS/RTL8822CSkywalk"
        for profile in ("Debug", "Release")]
    for path in binaries:
        data = path.read_bytes()
        image = MachO(data, name=str(path))
        check_image(image, native)
        print(f"{path}: 655/655 callable slots match (465 inherited + 190 protocol); "
              f"span {INTERFACE_SPAN:#x}; UUID {image.uuid}; SHA-256 {hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ABIError, OSError, UnicodeError, subprocess.CalledProcessError) as error:
        print("Skywalk ABI check failed: " + str(error), file=sys.stderr)
        sys.exit(1)
