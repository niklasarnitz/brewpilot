import asyncio
import io
import os
from contextlib import redirect_stdout
from pathlib import Path
import runpy
import struct
import sys
import tempfile
import unittest
from unittest.mock import AsyncMock, MagicMock, patch


SCRIPT = Path(__file__).resolve().parents[1] / 'tools' / 'ota-upload.py'
IMAGE = (bytes(range(256)) * 47)[:12000]
SIGNATURE = bytes(range(64, 128))


def status(received=0, phase=2, result=0, size=len(IMAGE)):
    return struct.pack('<BBBBII', 1, phase, result, 0, received, size)


class UploadTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        work = Path(directory.name) / 'work'
        work.mkdir()
        os.chdir(work)
        self.client = MagicMock(mtu_size=517)
        self.client.write_gatt_char = AsyncMock()
        self.client.read_gatt_char = AsyncMock()
        self.bleak = MagicMock()
        self.bleak.BleakClient.return_value.__aenter__.return_value = self.client
        device = MagicMock()
        device.name = 'BrewPilot-S27-123456789ABC'
        self.bleak.BleakScanner.find_device_by_address = AsyncMock(return_value=device)
        self.output = io.StringIO()

    def upload(self, *statuses, image=IMAGE, signature=SIGNATURE):
        self.client.read_gatt_char.side_effect = statuses
        path = Path('firmware.bin')
        path.write_bytes(image)
        if signature is not None:
            path.with_name('firmware.bin.sig').write_bytes(signature)
        self.run_cli(path)

    def run_cli(self, path):
        with patch.dict(sys.modules, {'bleak': self.bleak, 'bleak.exc': MagicMock(BleakError=ConnectionError)}), \
                patch.object(sys, 'argv', [str(SCRIPT), str(path), 'address']), redirect_stdout(self.output):
            runpy.run_path(str(SCRIPT), run_name='__main__')

    def test_rejects_image_and_signature_outside_working_directory(self):
        outside = Path('../firmware.bin')
        outside.write_bytes(IMAGE)
        path = Path('firmware.bin')
        path.symlink_to(outside)
        for image in (outside, outside.resolve(), path):
            with self.subTest(image=image), self.assertRaisesRegex(SystemExit, 'working directory'):
                self.run_cli(image)
        path.unlink()
        path.write_bytes(IMAGE)
        Path('firmware.bin.sig').symlink_to(outside)
        with self.assertRaisesRegex(SystemExit, 'working directory'):
            self.run_cli(path)
        self.bleak.BleakScanner.find_device_by_address.assert_not_awaited()

    def test_reads_final_confirmation_without_notifications_and_resends_dropped_bytes(self):
        self.upload(status(phase=1), status(), status(3556), status(11684), status(len(IMAGE), 3, 10))
        self.assertEqual(self.client.read_gatt_char.await_count, 5)
        writes = self.client.write_gatt_char.await_args_list
        self.assertTrue(writes[0].kwargs['response'])
        self.assertEqual(writes[0].args[1][:5], b'\x03\xe0\x2e\x00\x00')
        self.assertEqual(len(writes[0].args[1]), 69)
        self.assertEqual(writes[0].args[1][5:], SIGNATURE)
        offsets = []
        for write in writes[1:]:
            self.assertFalse(write.kwargs['response'])
            packet = write.args[1]
            offset, = struct.unpack_from('<I', packet)
            offsets.append(offset)
            self.assertEqual(packet[4:], IMAGE[offset:offset + 508])
        self.assertEqual(offsets, [*range(0, 8128, 508), *range(3556, 11684, 508), 11684])
        self.assertIn('Installed;', self.output.getvalue())

    def test_an_image_without_a_valid_signature_file_never_connects(self):
        for signature, reason in [(None, 'only signed images'), (SIGNATURE[:-1], '64 bytes'), (SIGNATURE + b'\0', '64 bytes')]:
            with self.subTest(signature=signature), self.assertRaisesRegex(SystemExit, reason):
                self.upload(signature=signature)
        self.bleak.BleakScanner.find_device_by_address.assert_not_awaited()
        self.client.write_gatt_char.assert_not_awaited()

    def test_reports_a_refused_signature(self):
        replies = [status(phase=1), status(phase=0, result=11)]
        with self.assertRaisesRegex(SystemExit, 'bad signature'):
            self.upload(*replies)

    def test_invalid_image_and_mtu_never_start_an_update(self):
        short_image = bytes(351)
        with self.assertRaisesRegex(SystemExit, 'image size'):
            self.upload(image=short_image)
        self.bleak.BleakScanner.find_device_by_address.assert_not_awaited()
        self.client.mtu_size = 22
        with self.assertRaisesRegex(SystemExit, 'MTU'):
            self.upload()
        self.client.write_gatt_char.assert_not_awaited()

    def test_stops_after_five_retries_without_progress(self):
        self.client.mtu_size = 23
        replies = [status()] * 7
        with self.assertRaisesRegex(SystemExit, 'stalled'):
            self.upload(*replies)
        self.assertEqual(self.client.write_gatt_char.await_count, 1 + 6 * 48)
        writes = self.client.write_gatt_char.await_args_list
        self.assertEqual(writes[48].args[1], struct.pack('<I', 752) + IMAGE[752:768])
        self.assertEqual(writes[49].args[1], struct.pack('<I', 0) + IMAGE[:16])

    def test_rejects_invalid_or_unconfirmed_status(self):
        for replies, reason in [
            ([b''], 'length'), ([status(phase=99)], 'Invalid'), ([status(phase=0, result=8)], 'another machine'),
            ([status(size=1)], 'size'), ([status(1)], 'offset'),
            ([status(), status(4000), status(3999)], 'backwards'),
            ([status(), status(8128), status(len(IMAGE), 3, 0)], 'not confirmed'),
            ([status(), status(8128), ConnectionError('reboot')], 'not confirmed'),
            ([status(), TimeoutError()], 'timed out'),
            ([asyncio.TimeoutError()], 'timed out'),
        ]:
            with self.subTest(reason=reason), self.assertRaisesRegex(SystemExit, reason):
                self.upload(*replies)
        self.assertNotIn('Installed;', self.output.getvalue())
