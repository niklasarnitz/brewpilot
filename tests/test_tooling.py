import importlib.util
import json
import os
from contextlib import redirect_stdout
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
BUILD_SCRIPT = ROOT / "tools" / "build-firmware.sh"
SIGN_SCRIPT = ROOT / "tools" / "sign-firmware.py"
# The firmware's real signature check (tests/ota_signature.cpp); tools/test-firmware.sh builds it and sets this.
SIGNATURE_CHECK = os.environ.get("OTA_SIGNATURE_CHECK")

spec = importlib.util.spec_from_file_location("sign_firmware", SIGN_SCRIPT)
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)

spec = importlib.util.spec_from_file_location("package_firmware", ROOT / "tools/package-firmware.py")
packager = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packager)


def throwaway_key():
    """A new private key (PEM text) and its public point as the firmware stores it, for tests only."""
    pem = subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout"],
                         capture_output=True, text=True, check=True).stdout
    return pem, signer.public_key(pem)


def firmware_root(directory, point):
    """A project directory whose firmware public key is `point`."""
    header = directory / "src" / "ota" / "SigningKey.h"
    header.parent.mkdir(parents=True)
    header.write_text("inline constexpr uint8_t signingKey[65] = {%s};\n" % ", ".join(f"0x{b:02x}" for b in point))
    return directory


def keyless_env(home):
    """An environment in which this machine has no signing key."""
    env = os.environ.copy()
    env.pop("FIRMWARE_SIGNING_KEY", None)
    env["HOME"] = str(home)
    return env


class BuildFirmwareTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.arguments = self.directory / "arguments"
        self.pio = self.directory / "pio"
        (self.directory / "dirname").symlink_to(shutil.which("dirname"))

    def run_build(self, *arguments):
        env = os.environ.copy()
        env.update(PATH=str(self.directory), PIO_ARGUMENTS=str(self.arguments))
        return subprocess.run(
            [str(BUILD_SCRIPT), *arguments], cwd=self.directory, env=env,
            text=True, capture_output=True,
        )

    def install_pio(self, exit_code=0):
        self.pio.write_text(
            '#!/bin/sh\nprintf "%s\\n" "$@" > "$PIO_ARGUMENTS"\n'
            f'exit {exit_code}\n'
        )
        self.pio.chmod(0o755)

    def test_builds_both_environments_without_upload(self):
        self.install_pio()
        result = self.run_build()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.arguments.read_text().splitlines(), [
            "run", "--project-dir", str(ROOT),
            "--environment", "rancilio-s27",
            "--environment", "la-cimbali-m29-select",
        ])

    def test_rejects_arguments_before_calling_pio(self):
        self.install_pio()
        for argument in ("--help", "upload", "rancilio-s27"):
            with self.subTest(argument=argument):
                result = self.run_build(argument)
                self.assertEqual(result.returncode, 2)
                self.assertIn("Usage:", result.stderr)
                self.assertFalse(self.arguments.exists())

    def test_missing_pio_is_reported(self):
        result = self.run_build()
        self.assertEqual(result.returncode, 127)
        self.assertIn("PlatformIO", result.stderr)

    def test_pio_failure_is_propagated(self):
        self.install_pio(exit_code=42)
        self.assertEqual(self.run_build().returncode, 42)


class ReleaseFirmwareTests(unittest.TestCase):
    def test_carries_forward_compatible_releases_when_a_target_is_dropped_or_outgrows_a_slot(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            pem, point = throwaway_key()
            firmware_root(root, point)
            env = {**keyless_env(root), 'FIRMWARE_SIGNING_KEY': pem}
            history = root / 'history.json'
            releases = []
            signatures = {}
            image = root / '.pio/build/board/firmware.bin'
            image.parent.mkdir(parents=True)
            (root / 'platformio.ini').write_text('[env:board]\n')

            def package(version, pcb, size):
                target = f'BrewPilot image: machine=rancilio-s27 pcb={pcb}'.encode()
                image.write_bytes((bytes(0x120) + target.ljust(64, b'\0')).ljust(size, b'x'))
                output = root / version
                with patch.object(packager.subprocess, 'run', side_effect=lambda args, **kwargs:
                                  subprocess.CompletedProcess(args, 0, signatures[args[2]])):
                    collected = packager.collect_history(version, [releases], {('rancilio-s27', pcb): size})
                history.write_text(json.dumps(collected))
                subprocess.run([sys.executable, str(ROOT / 'tools/package-firmware.py'), version,
                                str(output), str(history)], cwd=root,
                               env={**env, 'RELEASE_NOTES': f'Notes for {version}'},
                               check=True, capture_output=True)
                manifest = json.loads((output / 'firmware.json').read_text())
                assets = []
                for binary in output.glob('*.bin'):
                    url = f'https://api.github.com/repos/owner/repo/releases/assets/{len(signatures)}'
                    signatures[url] = Path(f'{binary}.sig').read_bytes()
                    assets.extend([{'name': binary.name, 'size': binary.stat().st_size},
                                   {'name': binary.name + '.sig', 'size': 64, 'url': url}])
                releases.append({'tag_name': version, 'body': f'Notes for {version}',
                                 'draft': False, 'prerelease': False, 'assets': assets})
                return manifest

            v1 = package('fw-v1.0.0', '0.3', 400)
            v2 = package('fw-v2.0.0', '0.3', 500)
            v3 = package('fw-v3.0.0', '0.4', 600)
            self.assertEqual(v3['releases'], [
                {key: v2[key] for key in ('tag', 'notes', 'images')}, v1])
            # A larger v4 must retain v3 for its smaller slots, as well as the dropped board.
            v4 = package('fw-v4.0.0', '0.4', 700)
            self.assertEqual([item['tag'] for item in v4['releases']],
                             ['fw-v3.0.0', 'fw-v2.0.0', 'fw-v1.0.0'])
            # A newer, smaller image dominates all older images of that target, not other PCBs.
            v5 = package('fw-v5.0.0', '0.4', 550)
            self.assertEqual([item['tag'] for item in v5['releases']], ['fw-v2.0.0', 'fw-v1.0.0'])
            self.assertEqual(v5['releases'][0]['images'], v2['images'])
            self.assertLessEqual(len((root / 'fw-v5.0.0/firmware.json').read_bytes()), 8192)

            # Every dropped PCB still matters. Do not truncate history to make the catalog fit.
            for index in range(40):
                name = f'BrewPilot-rancilio-s27-pcb-9.{index}-fw-v0.0.{index}.bin'
                url = f'https://api.github.com/repos/owner/repo/releases/assets/{len(signatures)}'
                signatures[url] = bytes(64)
                releases.append({'tag_name': f'fw-v0.0.{index}', 'body': 'Old board', 'draft': False,
                                 'prerelease': False, 'assets': [{'name': name, 'size': 400},
                                                               {'name': name + '.sig', 'size': 64, 'url': url}]})
            with self.assertRaises(subprocess.CalledProcessError) as failure:
                package('fw-v6.0.0', '0.4', 550)
            self.assertIn(b'above 8 KiB', failure.exception.stderr)
            self.assertFalse((root / 'fw-v6.0.0/firmware.json').exists())

    def test_metadata_history_downloads_only_retained_signatures_across_pages_without_a_key(self):
        def release(tag, pcb, size, asset_id, **flags):
            name = f'BrewPilot-rancilio-s27-pcb-{pcb}-{tag}.bin'
            return {'tag_name': tag, 'body': 'Notes $(must not run) "quoted"', 'draft': False,
                    'prerelease': False, 'assets': [{'name': name, 'size': size},
                    {'name': name + '.sig', 'size': 64,
                     'url': f'https://api.github.com/repos/owner/repo/releases/assets/{asset_id}'}], **flags}

        pages = [[release('fw-v9.0.0', '0.3', 600, 9), release('fw-v2.0.0', '0.3', 600, 2)],
                 [release('fw-v8.0.0', '0.3', 400, 8), release('fw-v9.0.0', '0.4', 700, 94),
                  release('fw-v11.0.0', '0.3', 352, 11), release('fw-v10.0.1-rc.1', '0.3', 352, 12),
                  release('fw-v7.0.0', '0.5', 400, 7, draft=True),
                  release('fw-v6.0.0', '0.5', 400, 6, prerelease=True),
                  release('fw-v5.0.0', '0.6', 400, 5, assets=[{'name': 'firmware.bin', 'size': 400}])]]
        unsigned = release('fw-v9.1.0', '0.3', 352, 91)
        unsigned['assets'].pop()  # An unsigned newer image must not hide a signed older one.
        pages[0].append(unsigned)
        wrong_size = release('fw-v9.2.0', '0.3', 352, 92)
        wrong_size['assets'][1]['size'] = 63
        pages[0].append(wrong_size)
        with patch.object(packager.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, b'a' * 64)) as get, \
                patch.object(packager.signer, 'find_key', side_effect=AssertionError('network step read signing key')):
            collected = packager.collect_history('fw-v10.0.0', pages, {('rancilio-s27', '0.4'): 500})
        self.assertEqual([item['tag'] for item in collected['releases']], ['fw-v9.0.0', 'fw-v8.0.0'])
        self.assertEqual([call.args[0] for call in get.call_args_list], [
            ['gh', 'api', f'https://api.github.com/repos/owner/repo/releases/assets/{asset_id}',
             '-H', 'Accept: application/octet-stream'] for asset_id in (9, 8)])
        for item in collected['releases']:
            self.assertEqual(item['notes'], 'Notes $(must not run) "quoted"')
            self.assertEqual(next(iter(item['images'].values()))['signature'], (b'a' * 64).hex())
        # Deleted releases and their assets disappear with the live inventory; no stale catalog is merged.
        with patch.object(packager.subprocess, 'run') as get:
            self.assertEqual(packager.collect_history('fw-v10.0.0', [[]], {})['releases'], [])
            self.assertEqual(packager.collect_history('fw-v10.0.0-rc.1', pages, {})['releases'], [])
            get.assert_not_called()

    def test_metadata_history_rejects_wrong_signature_lengths_and_foreign_asset_urls(self):
        release = {'tag_name': 'fw-v2.0.0', 'body': None, 'draft': False, 'prerelease': False, 'assets': [
            {'name': 'BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin', 'size': 400},
            {'name': 'BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin.sig', 'size': 64,
             'url': 'https://api.github.com/repos/owner/repo/releases/assets/2'}]}
        for signature in (bytes(63), bytes(65)):
            with patch.object(packager.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, signature)):
                with self.assertRaisesRegex(ValueError, '64-byte detached signature'):
                    packager.collect_history('fw-v3.0.0', [[release]], {})
        with patch.object(packager.subprocess, 'run', side_effect=subprocess.CalledProcessError(1, ['gh', 'api'])):
            with self.assertRaises(subprocess.CalledProcessError):
                packager.collect_history('fw-v3.0.0', [[release]], {})
        release['assets'][1]['url'] = 'https://example.com/$(untrusted)'
        with patch.object(packager.subprocess, 'run') as get:
            with self.assertRaisesRegex(ValueError, 'Invalid GitHub signature asset URL'):
                packager.collect_history('fw-v3.0.0', [[release]], {})
            get.assert_not_called()

    def test_release_paths_cannot_escape_the_build_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'outside').symlink_to(root.parent, target_is_directory=True)
            for path in ('../release', 'outside/history.json', str(root.parent / 'release')):
                result = subprocess.run([sys.executable, str(ROOT / 'tools/package-firmware.py'),
                                         'fw-v1.2.3', path], cwd=root, env=keyless_env(root),
                                        capture_output=True, text=True)
                self.assertIn('Invalid release path', result.stderr)

    def test_packages_only_complete_machine_revision_sets(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            pem, point = throwaway_key()
            firmware_root(root, point)
            signing_env = {**keyless_env(root), "FIRMWARE_SIGNING_KEY": pem, 'RELEASE_NOTES': 'Fixes "tea" für alle'}
            config = root / 'platformio.ini'
            output = root / 'release'
            command = [sys.executable, str(ROOT / 'tools/package-firmware.py'), 'fw-v1.2.3', str(output)]
            expected = {}
            for pcb in ('0.3', '0.4'):
                for machine in ('rancilio-s27', 'la-cimbali-m29-select'):
                    env = f'board-{len(expected)}'
                    with config.open('a') as file:
                        file.write(f'[env:{env}]\n')
                    image = root / '.pio/build' / env / 'firmware.bin'
                    image.parent.mkdir(parents=True)
                    target = f'BrewPilot image: machine={machine} pcb={pcb}'.encode()
                    data = bytes(0x120) + target.ljust(64, b'\0') + b'payload'
                    image.write_bytes(data)
                    expected[f'BrewPilot-{machine}-pcb-{pcb}-fw-v1.2.3.bin'] = data
                    if len(expected) == 3:
                        result = subprocess.run(command, cwd=root, env=signing_env, capture_output=True, text=True)
                        self.assertIn('Incomplete firmware build', result.stderr)
                        self.assertFalse(output.exists())
            subprocess.run(command, cwd=root, env=signing_env, check=True, capture_output=True)
            packaged = {p.name: p.read_bytes() for p in output.glob('*.bin')}
            self.assertEqual(packaged, expected)
            # Every image ships with its own 64-byte signature.
            self.assertEqual({p.name for p in output.iterdir() if p.name.endswith('.sig')},
                             {name + '.sig' for name in expected})
            for name, data in expected.items():
                signature = (output / (name + '.sig')).read_bytes()
                self.assertEqual(len(signature), 64)
                if SIGNATURE_CHECK:
                    verdict = subprocess.run([SIGNATURE_CHECK, point.hex(), str(output / name),
                                              str(output / (name + '.sig'))], capture_output=True, text=True)
                    self.assertEqual(verdict.returncode, 0, name + verdict.stderr)
            self.assertEqual(json.loads((output / 'firmware.json').read_text(encoding='utf-8')), {
                'tag': 'fw-v1.2.3', 'notes': 'Fixes "tea" für alle',
                'images': {name: {'size': len(data), 'signature': (output / (name + '.sig')).read_bytes().hex()}
                           for name, data in expected.items()}})

    def test_a_release_without_a_signing_key_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            firmware_root(root, throwaway_key()[1])
            (root / 'platformio.ini').write_text('[env:board]\n')
            image = root / '.pio/build/board/firmware.bin'
            image.parent.mkdir(parents=True)
            image.write_bytes(bytes(0x120) + b'BrewPilot image: machine=rancilio-s27 pcb=0.3'.ljust(64, b'\0'))
            output = root / 'release'
            result = subprocess.run([sys.executable, str(ROOT / 'tools/package-firmware.py'), 'fw-v1.2.3', str(output)],
                                    cwd=root, env=keyless_env(root), capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('no signing key', result.stderr)
            self.assertFalse(output.exists())


class SigningTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.pem, self.point = throwaway_key()
        self.root = firmware_root(self.directory / 'project', self.point)

    def sign(self, image_bytes, name='firmware.bin'):
        image = self.directory / name
        image.write_bytes(image_bytes)
        with redirect_stdout(io.StringIO()):
            signer.sign_images([image], self.pem, root=self.root)
        return image, image.with_name(name + '.sig')

    def check(self, image, signature):
        return subprocess.run([SIGNATURE_CHECK, self.point.hex(), str(image), str(signature)],
                              capture_output=True, text=True)

    @unittest.skipUnless(SIGNATURE_CHECK, 'needs the firmware verifier built by tools/test-firmware.sh')
    def test_the_firmware_verifier_accepts_what_the_tool_signs_and_rejects_a_changed_image(self):
        # ECDSA is randomised: sign many times so that short r and s values (leading zero bytes) occur too.
        for index in range(40):
            data = os.urandom(3000 + index)
            image, signature = self.sign(data)
            self.assertEqual(len(signature.read_bytes()), 64)
            verdict = self.check(image, signature)
            self.assertEqual((verdict.returncode, verdict.stdout.strip()), (0, 'accepted'), verdict.stderr)
            changed = bytearray(data)
            changed[index] ^= 1
            image.write_bytes(changed)
            verdict = self.check(image, signature)
            self.assertEqual((verdict.returncode, verdict.stdout.strip()), (1, 'rejected'), verdict.stderr)
            image.write_bytes(data + b'\0')  # A longer image is another image.
            self.assertEqual(self.check(image, signature).returncode, 1)

    @unittest.skipUnless(SIGNATURE_CHECK, 'needs the firmware verifier built by tools/test-firmware.sh')
    def test_the_firmware_verifier_rejects_a_signature_of_another_key(self):
        image, _ = self.sign(b'x' * 1000)
        other = self.directory / 'other.bin'
        other.write_bytes(b'x' * 1000)
        other_pem, other_point = throwaway_key()
        with redirect_stdout(io.StringIO()):
            signer.sign_images([other], other_pem, root=firmware_root(self.directory / 'other', other_point))
        self.assertEqual(self.check(image, other.with_name('other.bin.sig')).returncode, 1)

    def test_a_key_that_does_not_belong_to_the_firmware_signs_nothing(self):
        image = self.directory / 'firmware.bin'
        image.write_bytes(b'x' * 100)
        other_pem, _ = throwaway_key()
        with self.assertRaisesRegex(signer.SigningError, 'does not belong'):
            signer.sign_images([image], other_pem, root=self.root)
        self.assertFalse(image.with_name('firmware.bin.sig').exists())

    def run_tool(self, *arguments, env=None):
        image = self.directory / 'firmware.bin'
        image.write_bytes(b'image')
        return image, subprocess.run([sys.executable, str(SIGN_SCRIPT), *arguments, str(image)],
                                     env=env or keyless_env(self.directory), capture_output=True, text=True)

    def test_without_a_key_a_build_goes_on_unsigned_and_says_so(self):
        image = self.directory / 'firmware.bin'
        stale = image.with_name('firmware.bin.sig')
        stale.write_bytes(b'\0' * 64)
        image, result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('UNSIGNED', result.stdout)
        self.assertFalse(stale.exists(), 'the signature of an older build must not stay')
        image, result = self.run_tool('--require-key')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('no signing key', result.stderr)

    def test_the_key_comes_from_the_variable_and_otherwise_from_the_file(self):
        keys = self.directory / '.brewpilot-keys'
        keys.mkdir()
        (keys / 'firmware-signing-key.pem').write_text(self.pem)
        # The file is the throwaway key, which the real firmware does not trust: refused, and not echoed.
        image, result = self.run_tool()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('does not belong', result.stderr)
        self.assertNotIn('PRIVATE KEY', result.stdout + result.stderr)
        self.assertFalse(image.with_name('firmware.bin.sig').exists())
        # With the variable set, the variable decides and the file is not consulted.
        env = {**keyless_env(self.directory), 'FIRMWARE_SIGNING_KEY': 'not a key'}
        image, result = self.run_tool(env=env)
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn('does not belong', result.stderr)
        self.assertNotIn('not a key', result.stdout + result.stderr)

    def test_the_tool_needs_images(self):
        result = subprocess.run([sys.executable, str(SIGN_SCRIPT)], env=keyless_env(self.directory),
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Usage', result.stderr)


class ConfigurationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.compiler = shutil.which("c++")
        if cls.compiler is None:
            raise unittest.SkipTest("host C++ compiler not found")

    def compile_config(self, source, *definitions):
        return subprocess.run(
            [self.compiler, "-std=c++17", "-fsyntax-only", "-x", "c++",
             "-I", str(ROOT / "src"), *[f"-D{item}" for item in definitions], "-"],
            input=source, text=True, capture_output=True,
        )

    def test_machine_selection(self):
        for macro, driver in (
            ("BREWPILOT_MACHINE_RANCILIO_S27", "RancilioS27ButtonMatrixHandler"),
            ("BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT", "LaCimbaliM29ButtonMatrixHandler"),
        ):
            with self.subTest(machine=macro):
                result = self.compile_config(
                    '#include <type_traits>\n#include "input/matrix/ButtonMatrix.h"\n'
                    f'static_assert(std::is_same_v<ButtonMatrix, {driver}>, "wrong machine");\n',
                    macro,
                )
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_machine_selection_requires_exactly_one(self):
        for definitions in ((), ("BREWPILOT_MACHINE_RANCILIO_S27",
                                 "BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT")):
            with self.subTest(definitions=definitions):
                result = self.compile_config('#include "config/SelectedMachine.h"\n', *definitions)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("Select exactly one BrewPilot machine", result.stderr)

    def test_machine_settings_come_only_from_the_machine_config(self):
        for setting in ("GROUP_TWO_ACTIVE=1", "FLOWMETERS_ACTIVE=0"):
            with self.subTest(setting=setting):
                result = self.compile_config('#include "config/SelectedMachine.h"\n',
                                             "BREWPILOT_MACHINE_RANCILIO_S27", setting)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("not with -D", result.stderr)

    def test_a_machine_config_is_only_used_by_its_own_build(self):
        result = self.compile_config('#include "config/machines/LaCimbaliM29Select.h"\n',
                                     "BREWPILOT_MACHINE_RANCILIO_S27")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("belongs to another build", result.stderr)

if __name__ == "__main__":
    unittest.main()
