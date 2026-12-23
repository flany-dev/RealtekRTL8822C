"""Host tests of target selection and the generated, typed ABI adapter."""
import argparse
import copy
import io
from pathlib import Path
import plistlib
import struct
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from build_target import confirm_macos_version
from check_skywalk_vtable import ABIError, KC_PATH, KC_SHA256_BY_BUILD, NativeABI
from target_abi import (DISPATCH, GET_OFFICE, KC_RELATIVE, POST, POST_SYNC,
                        VERSION_PLIST, check_dependencies, controller_tail, field_operand, function,
                        post_office_contract, protocol_declarations, qualify, read_target, select_profile,
                        detached_product_version, validate_product_build)


class TargetABI(unittest.TestCase):
    kc = KC_PATH
    build = '24H32'

    @classmethod
    def setUpClass(cls):
        cls.native = NativeABI.for_target(cls.kc.read_bytes(), cls.kc, cls.build)
        cls.schema = (ROOT / 'abi/infra_protocol.def').read_text()

    def volume(self, directory, build='24Z123', product=None):
        if product is None:
            kernel, = (image for image in self.native.images if image.name == 'com.apple.kernel')
            product = '.'.join(map(str, kernel.build_version[1]))
        root = Path(directory) / 'target volume'
        version = root / VERSION_PLIST
        version.parent.mkdir(parents=True)
        version.write_bytes(plistlib.dumps({'ProductVersion': product, 'ProductBuildVersion': build}))
        kc = root / KC_RELATIVE
        kc.parent.mkdir(parents=True)
        kc.symlink_to(self.kc.resolve())
        return root

    def test_exact_and_relocated_profile(self):
        build = next((build for build, sha in KC_SHA256_BY_BUILD.items() if sha == self.native.sha256), None)
        if build not in ('24H32', '24H350'):
            self.skipTest('requires one of the two Sequoia reference collections')
        profile, field, slot = select_profile(self.native)
        self.assertEqual(profile['reference_build'], build)
        self.assertEqual((field, slot), (0xb08, 0x120))
        relocated = copy.copy(self.native)
        relocated.sha256 = 'not the exact reference hash'
        self.assertEqual(qualify(relocated, profile), (field, slot))

    def test_explicit_collection_discovers_its_volume(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.volume(tmp)
            native, meta, _, selected = read_target(kc_override=root / KC_RELATIVE)
            self.assertEqual((native.build, selected), ('24Z123', root))
            self.assertEqual(meta['bootkc_sha256'], self.native.sha256)
            kernel, = (image for image in native.images if image.name == 'com.apple.kernel')
            declared = tuple(map(int, meta['deployment_target'].split('.')))
            self.assertEqual(kernel.build_version, (1, declared + (0,) * (3 - len(declared))))

    def test_volume_assertion_and_mixed_collection_are_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.volume(tmp)
            with self.assertRaisesRegex(ABIError, 'differs from target'):
                read_target(root, expected_build='24Z124')
            other = Path(tmp) / 'other.kc'
            other.write_bytes(b'wrong file')
            with self.assertRaisesRegex(ABIError, 'does not match target volume'):
                read_target(root, other)

    def test_boot_identity_matches_prelink_metadata(self):
        native = copy.copy(self.native)
        check_dependencies(native, {})
        for value in (uuid.UUID(native.uuid).int ^ 1, 0):
            native.uuid = str(uuid.UUID(int=value)).upper()
            with self.assertRaisesRegex(ABIError, '_PrelinkKCID'):
                check_dependencies(native, {})

    def test_version_identity_and_missing_plist(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.volume(tmp, product='26.1', build='24H999')
            with self.assertRaisesRegex(ABIError, 'disagrees with product build'):
                read_target(root)
            (root / VERSION_PLIST).write_bytes(plistlib.dumps(
                {'ProductVersion': '26.1', 'ProductBuildVersion': '25B99'}))
            seen = []
            with self.assertRaisesRegex(ABIError, 'kernel Darwin major disagrees'):
                read_target(root, on_version=seen.append)
            self.assertEqual(seen, ['26.1'])
            (root / VERSION_PLIST).unlink()
            with self.assertRaises(FileNotFoundError):
                read_target(root)
        for product, build, inferred in [('14.7.2', '23H311', '14'), ('15.8.5', '24H350', '15'),
                                         ('26.7.4', '25G429', '26')]:
            self.assertEqual(validate_product_build(product, build)[0], int(inferred))
            self.assertEqual(detached_product_version(build), inferred)

    def test_outside_macos_15_requires_confirmation(self):
        for host, target, answer, override, error, warn, prompt in (
                ('15.8.5', '15.8.1', '', '', None, False, False),
                ('14.7.2', '15.8.5', 'Y\n', '', None, True, True),
                ('26.7.4', '15.8.5', '\n', '', None, True, True),
                ('15.8.5', '26.7.4', 'n\n', '', 'build declined', True, True),
                ('15.8.5', '26.7.4', '', '1', None, True, False),
                ('15.8.5', '26.7.4', '', '', 'confirmation unavailable', True, True)):
            with self.subTest(host=host, target=target, answer=answer, override=override):
                err = io.StringIO()
                with patch.dict('os.environ', ALLOW_UNTESTED_MACOS=override), \
                     patch('sys.stdin', io.StringIO(answer)), patch('sys.stderr', err), \
                     patch('build_target.open', side_effect=OSError, create=True):
                    if error:
                        with self.assertRaisesRegex(ValueError, error):
                            confirm_macos_version(host, target)
                    else:
                        confirm_macos_version(host, target)
                self.assertEqual('Warning:' in err.getvalue(), warn)
                self.assertEqual('[Y/n]' in err.getvalue(), prompt)

    def test_reviewed_protocol_order_is_derived(self):
        keys = list(self.native.expected[465:])
        old = protocol_declarations(keys, self.schema).splitlines()
        keys[0], keys[-1] = keys[-1], keys[0]
        new = protocol_declarations(keys, self.schema).splitlines()
        self.assertEqual((new[0], new[-1]), (old[-1], old[0]))
        keys[0] += 'x'
        with self.assertRaisesRegex(ABIError, 'signature'):
            protocol_declarations(keys, self.schema)

    def test_independent_field_evidence_must_agree(self):
        field, slot = post_office_contract(self.native)
        original = function

        def moved(native, name):
            im, vm, code = original(native, name)
            if name in (GET_OFFICE, POST, POST_SYNC, DISPATCH):
                code = code.replace(struct.pack('<I', field), struct.pack('<I', field+8))
            return im, vm, code

        with patch('target_abi.function', side_effect=moved):
            with self.assertRaisesRegex(ABIError, 'start and post office getter disagree'):
                post_office_contract(self.native)
        self.assertEqual(slot % 8, 0)
        with self.assertRaisesRegex(ABIError, 'ambiguous'):
            field_operand(b'ABC1234DABC5678D', '414243', '44', 'test field')

    def test_semantic_drift_is_rejected_with_new_build_label(self):
        profile = copy.deepcopy(select_profile(self.native)[0])
        profile['function_fingerprints'][GET_OFFICE].update(bytes='changed', normalized='changed')
        with self.assertRaisesRegex(ABIError, 'profile.*' + GET_OFFICE):
            qualify(self.native, profile)

    def test_controller_tail_ends_at_native_method(self):
        decl = controller_tail(self.native)
        self.assertIn('virtual IOReturn setMulticastList(const ether_addr *, UInt);', decl)
        self.assertNotIn('Pad', decl)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--kc', type=Path, default=KC_PATH)
    parser.add_argument('--build', default='24H32')
    args, remaining = parser.parse_known_args()
    TargetABI.kc, TargetABI.build = args.kc, args.build
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
