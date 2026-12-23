"""Offline ABI regression tests; never load a kext or operate a device."""

import argparse
import importlib.util
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location(
    "skywalk_abi", ROOT / "scripts/check_skywalk_vtable.py")
abi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(abi)


class VtableChecks(unittest.TestCase):
    build = abi.DEFAULT_BUILD
    kc = abi.KC_PATH
    bundles = ROOT / "build"
    qualified_target = False

    @classmethod
    def setUpClass(cls):
        if cls.qualified_target:
            cls.native = abi.NativeABI.for_target(cls.kc.read_bytes(), cls.kc, cls.build)
        else:
            cls.native = abi.NativeABI(cls.kc, build=cls.build)
        cls.binary = cls.bundles / "Debug/RTL8822CSkywalk.kext/Contents/MacOS/RTL8822CSkywalk"
        cls.data = cls.binary.read_bytes()

    def image(self):
        return abi.MachO(bytearray(self.data), name="in-memory regression control")

    def address(self, image, raw):
        return image.defined[abi.vtable_symbol(abi.INTERFACE_CLASS)] + raw * 8

    def test_debug_and_release_match_native(self):
        for profile in ("Debug", "Release"):
            with self.subTest(profile=profile):
                path = self.bundles / profile / "RTL8822CSkywalk.kext/Contents/MacOS/RTL8822CSkywalk"
                abi.check_image(abi.MachO(path.read_bytes(), name=str(path)), self.native)

    def test_undefined_project_storage_is_rejected(self):
        image = self.image()
        # Observed in the first Exp371 linked kext with an unprovided constexpr
        # array definition; the C++17 portable executable did not expose it.
        image.undefined.add("__ZN14RtwPassiveScan8ChannelsE")
        with self.assertRaisesRegex(abi.ABIError, "undefined project-local imports"):
            abi.check_image(image, self.native)

    def test_same_size_scan_abort_swap_is_rejected(self):
        image = self.image()
        def slot(method):
            return self.address(image, 2 + next(i for i, k in enumerate(self.native.expected)
                                                if k.startswith(f"{len(method)}{method}E")))
        abort = slot("setWCL_SCAN_ABORT")
        scan = slot("setWCL_SCAN_REQ")
        self.assertNotIn(abort, image.relocations)
        self.assertNotIn(scan, image.relocations)
        abort_target, scan_target = image.word(abort), image.word(scan)
        struct.pack_into("<Q", image.data, image.filepos(abort), scan_target)
        struct.pack_into("<Q", image.data, image.filepos(scan), abort_target)
        with self.assertRaisesRegex(abi.ABIError, "2 slot/signature mismatches"):
            abi.check_image(image, self.native)

    def test_inherited_import_displacement_is_rejected(self):
        image = self.image()
        nf = self.address(image, 383)
        cca = self.address(image, 382)
        image.relocations[nf] = image.relocations[cca]
        with self.assertRaisesRegex(abi.ABIError, "raw 383"):
            abi.check_image(image, self.native)

    def test_void_pointer_cannot_replace_typed_argument(self):
        typed = "__ZN24RTL8822CSkywalkInterface22getLEAKY_AP_STATS_MODEEP27apple80211_leaky_ap_setting"
        untyped = "__ZN24RTL8822CSkywalkInterface22getLEAKY_AP_STATS_MODEEPv"
        actual = list(self.native.expected)
        index = actual.index(abi.canonical(typed)[1])
        actual[index] = abi.canonical(untyped)[1]
        self.assertEqual([row[0] for row in abi.mismatches(actual, self.native.expected)], [index + 2])

    def test_destructor_kind_and_const_qualifier_are_preserved(self):
        self.assertNotEqual(
            abi.canonical("__ZN24RTL8822CSkywalkInterfaceD0Ev")[1],
            abi.canonical("__ZN24RTL8822CSkywalkInterfaceD1Ev")[1])
        self.assertNotEqual(
            abi.canonical("__ZNK24RTL8822CSkywalkInterface9getLoggerEv")[1],
            abi.canonical("__ZN24RTL8822CSkywalkInterface9getLoggerEv")[1])

    def test_unknown_target_and_nonzero_terminal_are_rejected(self):
        for raw, value, message in (
                (594, 0, "unresolved target"),
                (657, 1, "headers/terminal"),
                (0, 1, "headers/terminal")):
            with self.subTest(raw=raw):
                image = self.image()
                address = self.address(image, raw)
                struct.pack_into("<Q", image.data, image.filepos(address), value)
                with self.assertRaisesRegex(abi.ABIError, message):
                    abi.check_image(image, self.native)

    def test_truncated_file_is_rejected(self):
        with self.assertRaises(abi.ABIError):
            abi.MachO(self.data[:64], name="truncated control")

    def test_explicit_target_is_checked_by_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "test.kc"
            target.write_bytes(b"wrong target")
            args = argparse.Namespace(kc=target, build="24H32", expected_kc_sha256=None)
            with mock.patch.object(abi.subprocess, "check_output", side_effect=AssertionError("queried host")):
                with self.assertRaisesRegex(abi.ABIError, "unrecognized KC SHA-256"):
                    abi.native_from_args(args)

    def test_implicit_target_still_checks_running_build(self):
        args = argparse.Namespace(kc=None, build="24H32", expected_kc_sha256=None)
        with mock.patch.object(abi.subprocess, "check_output", return_value="OTHER"):
            with self.assertRaisesRegex(abi.ABIError, "host build is not"):
                abi.native_from_args(args)

    def test_embedded_image_uses_absolute_segment_file_mapping(self):
        data = bytearray(0x4000)
        header, vm, filepos = 0x1000, 0x90000000, 0x3800
        struct.pack_into("<8I", data, header, 0xfeedfacf, 0x1000007, 3, 0xb, 1, 72, 0, 0)
        struct.pack_into("<II16sQQQQiiII", data, header + 32,
                         0x19, 72, b"__DATA", vm, 8, filepos, 8, 3, 3, 0, 0)
        struct.pack_into("<Q", data, filepos, 0x123456789abcdef)
        image = abi.MachO(data, offset=header, name="embedded control")
        self.assertEqual(image.filepos(vm), filepos)
        self.assertEqual(image.word(vm), 0x123456789abcdef)
        image.segments.append((vm, 8, filepos + 8, 8, "__AMBIGUOUS"))
        with self.assertRaisesRegex(abi.ABIError, "ambiguous/unmapped"):
            image.filepos(vm)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    parser.add_argument("--build", default=abi.DEFAULT_BUILD)
    parser.add_argument("--bundles", type=Path, default=ROOT / "build")
    parser.add_argument("--qualified-target", action="store_true")
    parser.add_argument("--kc", type=Path, default=abi.KC_PATH)
    args, remaining = parser.parse_known_args()
    VtableChecks.build = args.build
    VtableChecks.kc = args.kc
    VtableChecks.bundles = args.bundles
    VtableChecks.qualified_target = args.qualified_target
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
