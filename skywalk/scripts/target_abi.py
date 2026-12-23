"""Select and materialize a reviewed x86_64 WLAN ABI from a target FILESET."""
import hashlib
import json
from pathlib import Path
import plistlib
import re
import struct
import uuid

from check_skywalk_vtable import (ABIError, KC_SHA256_BY_BUILD, NativeABI, method_key, require,
                                 vtable_symbol)

ROOT = Path(__file__).resolve().parents[1]
PROFILE = ROOT / "abi/sequoia-x86_64.json"
KC_RELATIVE = Path("System/Library/KernelCollections/BootKernelExtensions.kc")
VERSION_PLIST = Path("System/Library/CoreServices/SystemVersion.plist")
GET_OFFICE = "__ZN17IO80211Controller13getPostOfficeEv"
POST = "__ZN17IO80211Controller11postMessageEP23IO80211SkywalkInterfacejPvmb"
POST_SYNC = "__ZN17IO80211Controller15postMessageSyncEP23IO80211SkywalkInterfacejPvmb"
DISPATCH = "__ZN11IO80211Glue22receiveMessageInternalER17CommonGlueMessage"
SEND = "__ZN17IO80211PostOffice8sendMailEP23IO80211SkywalkInterfacejPvmb"
SEND_SYNC = "__ZN17IO80211PostOffice12sendMailSyncEP23IO80211SkywalkInterfacejPvmb"
CONTROLLER_START = "__ZN17IO80211Controller5startEP9IOService"
MULTI_ROLE_IOUCS = {'getCHANNEL': 465, 'getOP_MODE': 469, 'setCIPHER_KEY': 536, 'setCHANNEL': 537}


def product_version(value):
    require(isinstance(value, str) and re.fullmatch(r"[1-9][0-9]*(?:\.[0-9]+){0,2}", value),
            f"invalid macOS product version: {value!r}")
    return tuple(map(int, value.split('.')))


def darwin_major(version):
    if version[0] == 10 and len(version) >= 2:
        return version[1] + 4
    if 11 <= version[0] <= 15:
        return version[0] + 9
    if version[0] >= 26:
        return version[0] - 1
    return None


def build_major(build):
    match = re.fullmatch(r"([1-9][0-9]?)[A-Z][0-9]+[a-z]?", build) if isinstance(build, str) else None
    require(match, f"invalid macOS product build: {build!r}")
    return int(match[1])


def detached_product_version(build):
    major = build_major(build)
    if major >= 25:
        return str(major + 1)
    if major >= 20:
        return str(major - 9)
    require(major >= 4, f"unrecognized Darwin build: {build}")
    return f"10.{major - 4}"


def validate_product_build(product, build):
    version = product_version(product)
    require(darwin_major(version) == build_major(build),
            f"macOS {product} disagrees with product build {build}")
    return version


def read_target(root=None, kc_override=None, expected_build=None, *, on_version=None):
    if root is None and kc_override is not None:
        # A volume-layout path carries its own SystemVersion.plist. Preserve
        # the path before resolving a symlink into Preboot or an archive.
        absolute = kc_override.absolute()
        if absolute.parts[-len(KC_RELATIVE.parts):] == KC_RELATIVE.parts:
            candidate = absolute.parents[len(KC_RELATIVE.parts) - 1]
            if (candidate / VERSION_PLIST).is_file():
                root = candidate
    if root is None and kc_override is None:
        root = Path('/')
    path = kc_override or root / KC_RELATIVE
    if root is None:
        data = path.read_bytes()
        pins = {value: key for key, value in KC_SHA256_BY_BUILD.items()}
        build = pins.get(hashlib.sha256(data).hexdigest())
        versions = {"24H32": "15.8.1", "24G720": "15.7.7", "24H350": "15.8.5"}
        require(build or expected_build, "standalone KC has no product build label; supply TARGET_ROOT or ABI_BUILD")
        label = build or expected_build
        version = {"ProductBuildVersion": label,
                   "ProductVersion": versions.get(build) or detached_product_version(label)}
        identity_source = 'recorded KC digest' if build else 'explicit ABI_BUILD'
    else:
        version = plistlib.loads((root / VERSION_PLIST).read_bytes())
        identity_source = 'SystemVersion.plist'
    build = version.get("ProductBuildVersion", "")
    product = version.get("ProductVersion", "")
    installed = validate_product_build(product, build)
    if on_version is not None:
        on_version(product)
    require(not expected_build or expected_build == build,
            f"requested build {expected_build} differs from target volume {build}")
    if root is not None:
        data = path.read_bytes()
    if root is not None and kc_override and path.resolve() != (root / KC_RELATIVE).resolve():
        # KCs carry a kernel revision but not necessarily the OS product build.
        # Bind an explicitly supplied Preboot/archived copy to this volume.
        require(hashlib.sha256(data).digest() == hashlib.sha256((root / KC_RELATIVE).read_bytes()).digest(),
                f"explicit KC does not match target volume {build}")
    native = NativeABI.for_target(data, path, build)
    kernels = [i for i in native.images if i.name == 'com.apple.kernel']
    require(len(kernels) == 1 and '_osrelease' in kernels[0].defined, "missing target kernel identity")
    kernel = kernels[0]
    require(kernel.uuid and uuid.UUID(kernel.uuid).int, 'missing or null target kernel UUID')
    for symbol in ('_kernel_uuid_string', '_kernelcache_uuid_string'):
        require(native.owners.get(symbol) == [kernel] and symbol in kernel.external,
                'missing unique kernel UUID storage: ' + symbol)
        addr = kernel.defined[symbol]
        require(kernel.symbol_end(addr) - addr >= 37 and any(
            seg == b'__DATA' and sec in (b'__common', b'__bss', b'__data') and start <= addr and addr+37 <= start+size
            for (seg, sec), (start, size) in kernel.sections.items()), 'incompatible kernel UUID storage: ' + symbol)
    release_prefix = f"{build_major(build)}.".encode()
    rel = kernel.filepos(kernel.defined['_osrelease'], len(release_prefix))
    require(data[rel:rel+len(release_prefix)] == release_prefix,
            "kernel Darwin major disagrees with target build metadata")
    require(kernel.build_version and kernel.build_version[0] == 1 and kernel.build_version[1][0] >= 10,
            "target kernel has no macOS LC_BUILD_VERSION")
    minimum = kernel.build_version[1]
    if identity_source != 'explicit ABI_BUILD':
        require(minimum <= installed + (0,) * (3 - len(installed)),
                "kernel deployment target exceeds target product version")
    deployment_target = '.'.join(map(str, minimum if minimum[2] else minimum[:2]))
    return native, {"build": build, "product_version": product, "build_source": identity_source, "arch": "x86_64",
                    "deployment_target": deployment_target,
                    "bootkc_uuid": native.uuid, "bootkc_sha256": native.sha256,
                    "images": component_uuids(native)}, path, root


def component_uuids(native):
    used = {'com.apple.kernel', 'com.apple.iokit.IO80211Family', 'com.apple.iokit.IOSkywalkFamily',
            'com.apple.iokit.IONetworkingFamily', 'com.apple.iokit.IOPCIFamily',
            'com.apple.driver.corecapture', 'com.apple.driver.AppleBCMWLANCoreMac'}
    result = {i.name: i.uuid for i in native.images if i.name in used}
    require(result.keys() == used and all(result.values()), 'missing dependency image or UUID')
    return result


def kext_version(version):
    match = re.fullmatch(r'(\d+(?:\.\d+){0,2})(?:(d|a|b|fc|f)(\d+))?', str(version))
    require(match, f'unreviewed kext version syntax: {version!r}')
    parts = tuple(map(int, match[1].split('.')))
    # Apple's development, alpha, beta, candidate and final stages in order.
    stage = {'d': 0, 'a': 1, 'b': 2, 'f': 3, 'fc': 3, None: 4}[match[2]]
    return parts + (0,) * (3 - len(parts)) + (stage, int(match[3] or 0))


def check_dependencies(native, dependencies):
    top = native.collection
    section = top.sections.get((b'__PRELINK_INFO', b'__info'))
    require(section, 'BootKC has no dependency metadata')
    start, size = section
    pos = top.filepos(start, size)
    metadata = plistlib.loads(top.data[pos:pos+size].rstrip(b'\0'))
    collection_uuid = uuid.UUID(native.uuid)
    require(collection_uuid.int and metadata.get('_PrelinkKCID') == collection_uuid.bytes,
            'BootKC LC_UUID and _PrelinkKCID disagree or are missing')
    rows = metadata['_PrelinkInfoDictionary']
    for name, wanted in dependencies.items():
        matches = [r for r in rows if r.get('CFBundleIdentifier') == name]
        require(len(matches) == 1, 'dependency is absent or ambiguous: ' + name)
        row = matches[0]
        current = row['CFBundleVersion']
        oldest = row.get('OSBundleCompatibleVersion', current)
        require(kext_version(oldest) <= kext_version(wanted) <= kext_version(current),
                f'{name} dependency {wanted} outside target interval {oldest}..{current}')


def function(native, symbol):
    owners = native.owners.get(symbol, [])
    require(len(owners) == 1, "absent or ambiguous target function: " + symbol)
    image = owners[0]
    start = image.defined[symbol]
    matches = [base + size for (seg, sec), (base, size) in image.sections.items()
               if sec == b"__text" and base <= start < base + size]
    require(len(matches) == 1, "function outside text: " + symbol)
    end = min(matches[0], image.symbol_end(start))
    pos = image.filepos(start, end - start)
    return image, start, image.data[pos:pos + end - start]


def table(native, cls):
    sym = vtable_symbol(cls)
    owners = native.owners.get(sym, [])
    require(len(owners) == 1, "absent or ambiguous target class: " + cls)
    image = owners[0]
    start = image.defined[sym]
    _, words = image.table_words(sym, image.symbol_end(start) - start)
    return [native.names_at.get(native.decode(word), set()) for word in words[2:-1]]


def field_operand(body, prefix, suffix, label):
    pattern = re.escape(bytes.fromhex(prefix)) + b"(.{4})" + re.escape(bytes.fromhex(suffix))
    hits = re.findall(pattern, body, flags=re.DOTALL)
    require(len(hits) == 1, "missing or ambiguous " + label)
    return int.from_bytes(hits[0], "little")


def post_office_contract(native):
    _, _, getter = function(native, GET_OFFICE)
    field = field_operand(getter, "554889e5488b8720010000488b80", "5dc3", "controller post office getter")
    require(0x368 <= field <= 0xb50 - 8 and field % 8 == 0, "post office outside audited controller ivars")
    _, _, start = function(native, CONTROLLER_START)
    stored = field_operand(start, "ff90c00d0000488b8b20010000488981", "4885c0", "post office factory result")
    require(stored == field, "controller start and post office getter disagree")
    methods = table(native, "IO80211PostOffice")
    for symbol, method in ((POST, SEND), (POST_SYNC, SEND_SYNC)):
        _, _, body = function(native, symbol)
        used = field_operand(body, "488b8720010000488bb8", "488b07", symbol + " field")
        slot = field_operand(body, "488b07488b80", "5dffe0", symbol + " dispatch")
        require(used == field and slot % 8 == 0 and slot // 8 < len(methods) and
                method in methods[slot // 8], symbol + ": getter, dispatch or method disagrees")
    _, _, glue = function(native, DISPATCH)
    used = field_operand(glue, "488bb720010000488bbe", "4c8b17", "WCL post office field")
    slot = field_operand(glue, "4531c941ff92", "31c05dc3", "WCL event dispatch")
    require(used == field and slot % 8 == 0 and slot // 8 < len(methods) and SEND in methods[slot // 8],
            "WCL event sender does not select the native post office sendMail")
    return field, slot


def select_profile(native):
    matches, errors = [], []
    for path in sorted(PROFILE.parent.glob('*.json')):
        profile = json.loads(path.read_bytes())
        try:
            field, slot = qualify(native, profile)
        except ABIError as error:
            errors.append(f"{path.name}: {error}")
        else:
            matches.append((profile, field, slot))
    require(matches, "no matching WLAN ABI profile: " + "; ".join(errors))
    require(len(matches) == 1, "ambiguous WLAN ABI profiles")
    return matches[0]


def protocol_declarations(expected, schema):
    known = {}
    for line in schema.splitlines():
        if not line or line.startswith("//"):
            continue
        match = re.fullmatch(r"virtual IOReturn (\w+)\((\w+(?: int)?) \*\) = 0;", line)
        require(match, "invalid reviewed protocol declaration: " + line)
        name, arg = match.groups()
        param = {"void": "v", "unsigned int": "j"}.get(arg, f"{len(arg)}{arg}")
        key = f"{len(name)}{name}EP{param}"
        require(key not in known, "duplicate protocol declaration: " + name)
        known[key] = line
    require(len(set(expected)) == len(expected) and set(expected) == set(known),
            "target protocol has an unreviewed, missing or duplicate signature: " +
            ", ".join(sorted(set(expected) ^ set(known))[:4]))
    return "\n".join("    " + known[key] for key in expected) + "\n"


def protocol_consumers(native):
    for index, key in enumerate(native.expected[465:], 465):
        length = re.match(r'\d+', key)
        require(length, "unknown protocol method encoding: " + key)
        end = length.end() + int(length[0])
        name = key[length.end():end]
        label = 'apple80211' + name
        symbol = f'__Z{len(label)}{label}P23IO80211SkywalkInterface' + key[end+1:]
        _, _, code = function(native, symbol)
        if name in MULTI_ROLE_IOUCS:
            # Their role-dependent computed dispatch is separately fingerprinted.
            require(index == MULTI_ROLE_IOUCS[name], 'changed multi-role IOUC dispatch: ' + name)
        else:
            operand = bytes.fromhex('488b80') + struct.pack('<I', index*8)
            require(code.count(operand) == 1, 'native IOUC dispatch disagrees with table: ' + name)
        yield name, symbol


def controller_tail(native):
    entries = table(native, "IO80211Controller")
    anchor = "__ZN17IO80211Controller22detachVirtualInterfaceEP23IO80211VirtualInterfaceb"
    found = [i for i, names in enumerate(entries) if anchor in names]
    require(found == [445], "incompatible IO80211Controller prefix")
    declarations = []
    names_seen = set()
    for names in entries[found[0] + 1:]:
        key = method_key(names)
        match = re.fullmatch(r"\d+(_RESERVEDIO80211Controller\d+)Ev", key)
        require(key not in names_seen, "duplicate controller tail entry: " + key)
        names_seen.add(key)
        if match:
            declarations.append("    virtual void " + match[1] + "();")
        elif key == "16setMulticastListEPK10ether_addrj":
            declarations.append("    virtual IOReturn setMulticastList(const ether_addr *, UInt);")
        else:
            raise ABIError("unreviewed controller tail signature: " + key)
    require("16setMulticastListEPK10ether_addrj" in names_seen, "missing setMulticastList")
    return "\n".join(declarations) + "\n"


def network_header(sdk, native):
    entries = table(native, "IONetworkController")
    header = (sdk / "Headers/IOKit/network/IONetworkController.h").read_text()
    for slot, expected, reserved, declaration in (
        (331, "__ZN19IONetworkController20allocatePacketNoWaitEj", 6, "mbuf_t allocatePacketNoWait(UInt32 size)"),
        (332, "__ZN19IONetworkController18setHardwareAssistsEjj", 7, "IOReturn setHardwareAssists(UInt32, UInt32)"),
    ):
        require(len(entries) > slot - 2 and expected in entries[slot - 2], "incompatible network controller: " + expected)
        old = rf"virtual\s+void\s+_RESERVEDIONetworkController{reserved}\s*\(\s*\)\s*\{{\s*\}}"
        macro = rf"OSMetaClassDeclareReservedUnused\s*\(\s*IONetworkController\s*,\s*{reserved}\s*\)\s*;"
        header, count = re.subn(f"{macro}|{old}", "virtual " + declaration + ";", header)
        require(count <= 1, "ambiguous SDK network controller reserve")
        # An SDK may already expose the native method. Require one declaration
        # with the expected return and argument types in the generated view.
        method = re.search(r"(\w+)\(", declaration)[1]
        signature = (r"mbuf_t\s+allocatePacketNoWait\s*\(\s*UInt32(?:\s+\w+)?\s*\)"
                     if reserved == 6 else
                     r"IOReturn\s+setHardwareAssists\s*\(\s*UInt32(?:\s+\w+)?\s*,"
                     r"\s*UInt32(?:\s+\w+)?\s*\)")
        require(len(re.findall(r"\bvirtual\s+" + signature + r"\s*;", header)) == 1,
                "unknown or ambiguous SDK network controller declaration for " + method)
    return header


def fingerprint(native, symbol, reviewed, post_field, protocol_slot):
    """Recheck the reviewed instruction stream without a runtime disassembler.

    The profile records operand positions, widths and distance to the end of the
    instruction. Everything outside those operands participates in the code hash.
    Relative operands must still resolve to the same named symbol(s); scalar
    substitutions must agree with the independently decoded getter/table slot.
    """
    _, start, data = function(native, symbol)
    require(len(data) == reviewed['extent'], 'changed function extent: ' + symbol)
    code = bytearray(data)
    references = []
    relative = [(pos, 4, 0) for pos in reviewed.get('rel32', [])]
    relative.extend(tuple(entry) for entry in reviewed.get('relative', []))
    for pos, size, trailing in sorted(relative):
        require(size in (1, 2, 4) and 0 <= pos <= len(data)-size and trailing >= 0,
                'invalid reference recipe: ' + symbol)
        disp = int.from_bytes(data[pos:pos+size], 'little', signed=True)
        dest = start + pos + size + trailing + disp
        names = native.names_at.get(dest)
        require(names, 'changed or unresolved reference in ' + symbol)
        references.append(sorted(names))
        code[pos:pos+size] = bytes(size)
    for group, expected in [('post_office', post_field), ('selector', protocol_slot)]:
        for pos in reviewed.get(group, []):
            require(0 <= pos <= len(data)-4 and struct.unpack_from('<I', data, pos)[0] == expected,
                    'inconsistent ' + group + ' operand in ' + symbol)
            code[pos:pos+4] = bytes(4)
    return hashlib.sha256(code + json.dumps(references, separators=(',', ':')).encode()).hexdigest()


def qualify(native, profile):
    require(profile['format'] == 2, "unsupported ABI profile format")
    field, slot = post_office_contract(native)
    dispatch = {symbol: index * 8 for index, (name, symbol) in enumerate(protocol_consumers(native), 465)
                if name not in MULTI_ROLE_IOUCS}
    for cls, _, _, entries in native.tables:
        # Protocol declarations can be reordered as a group, provided the native
        # consumer and implementation agree. Inherited prefixes stay fixed.
        names = [sorted(group) for group in entries]
        layout = [names[:465], sorted(names[465:655]), names[655:]]
        actual = hashlib.sha256(json.dumps(layout, separators=(',', ':')).encode()).hexdigest()
        require(actual == profile['vtables'][cls], "unreviewed vtable prefix or method set: " + cls)
    for index in range(465, 655):
        require(method_key(native.tables[-2][3][index]) == native.expected[index],
                f"concrete and protocol tables disagree at raw slot {index + 2}")
    for cls, layout in profile['classes'].items():
        expected = layout['size']
        sym = f"__ZN{len(cls)}{cls}9MetaClassC1Ev"
        _, start, code = function(native, sym)
        hits = list(re.finditer(rb"\xb9(.{4})\xe8(.{4})", code, re.DOTALL))
        require(len(hits) == 1, "missing or ambiguous metaclass size: " + cls)
        size, rel = struct.unpack('<Ii', hits[0][1] + hits[0][2])
        dest = start + hits[0].end() + rel
        require(any(name.startswith('__ZN11OSMetaClassC') for name in native.names_at.get(dest, ())) and
                size == expected, f"{cls}: superclass/instance size changed (expected {expected:#x}, found {size:#x})")
        parents = list(re.finditer(rb"\x48([\x8b\x8d])\x15(.{4})\xb9", code, re.DOTALL))
        require(len(parents) == 1 and parents[0].end() == hits[0].start()+1,
                "unknown metaclass superclass operand: " + cls)
        ref = parents[0]
        address = start + ref.start() + 7 + int.from_bytes(ref[2], 'little', signed=True)
        if ref[1] == b'\x8b':
            address = native.decode(native.owners[sym][0].word(address))
        parent = layout['parent']
        require(f"__ZN{len(parent)}{parent}10gMetaClassE" in native.names_at.get(address, ()),
                "superclass mismatch for " + cls)
    for symbol, reviewed in profile['function_fingerprints'].items():
        _, _, body = function(native, symbol)
        if native.sha256 == profile['reference_bootkc_sha256']:
            require(hashlib.sha256(body).hexdigest() == reviewed['bytes'], "reference profile mismatch: " + symbol)
        else:
            require(fingerprint(native, symbol, reviewed, field, dispatch.get(symbol)) == reviewed['normalized'],
                    "ABI profile needs review: " + symbol)
    return field, slot
