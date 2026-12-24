import hashlib
import io
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from tools import flasher as u
from tools import openlcr
from tools import win32serial

if sys.platform != "win32":
    import pty
    import termios


class FirmwareTests(unittest.TestCase):
    def make_data(self):
        return struct.pack("<II", 0x200018c8, 0x080018d9) + b"x" * (u.FW_LEN - 8)

    def test_hash_and_load_bin_zip(self):
        data = self.make_data()
        expected = hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            f = root / "firmware.bin"
            f.write_bytes(data)
            z = root / "firmware.zip"
            with zipfile.ZipFile(z, "w") as archive:
                archive.writestr("a/b/firmware.bin", data)
            with patch.object(u, "FW_SHA", expected):
                self.assertEqual(u.read_stock_firmware(f).data, data)
                self.assertEqual(u.read_stock_firmware(z).data, data)
            with self.assertRaisesRegex(u.UpdaterError, "exact analyzed"):
                u.read_stock_firmware(f)

    def test_zip_ambiguity(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "bad.zip"
            with zipfile.ZipFile(f, "w") as z:
                z.writestr("a.bin", b"a")
                z.writestr("b.bin", b"b")
            with self.assertRaisesRegex(u.UpdaterError, "exactly one"):
                u.read_stock_firmware(f)

    def test_invalid_vector_even_if_hash_matches(self):
        data = bytes(u.FW_LEN)
        with tempfile.TemporaryDirectory() as d, patch.object(
            u, "FW_SHA", hashlib.sha256(data).hexdigest()
        ):
            f = Path(d) / "bad.bin"
            f.write_bytes(data)
            with self.assertRaisesRegex(u.UpdaterError, "vector"):
                u.read_stock_firmware(f)


class FramingTests(unittest.TestCase):
    def check_len(self, n):
        data = bytes(i % 251 for i in range(n))
        blocks = u.wire_plan(data)
        expected = (n + 511) // 512 + int(n % 512 in (0, 509, 510, 511))
        self.assertEqual(len(blocks), expected)
        wire = b"".join(blocks)
        self.assertEqual(wire[:n], data)
        # For 509..511, the original code leaves the unused suffix of
        # the marker in the data block, then appends a full terminal block.
        r = n % 512
        stranded = u.END[r - 508:] if r in (509, 510, 511) else b""
        self.assertEqual(wire[n:-4], stranded + b"\xff" * (len(wire) - n - 4 - len(stranded)))
        self.assertEqual(wire[-4:], bytes.fromhex("78 56 34 12"))
        self.assertTrue(all(len(b) == 512 for b in blocks))

    def test_actual_size(self):
        self.check_len(59324)
        self.assertEqual(len(u.wire_plan(b"a"*59324)), 116)

    def test_all_remainders(self):
        for size in range(1, 1025):
            with self.subTest(size=size):
                self.check_len(size)

    def test_early_marker_rejected(self):
        with self.assertRaisesRegex(u.UpdaterError, "collision"):
            u.wire_plan(b"x"*508 + u.END + b"z")

    def test_empty(self):
        with self.assertRaises(ValueError):
            tuple(u.frames(b""))

    def test_full_block_unmodified(self):
        data = bytes(range(256))*2
        a, b = u.wire_plan(data)
        self.assertEqual(a, data)
        self.assertEqual(b, b"\xff"*508+u.END)


class FakeSerial:
    def __init__(self, path, transcript, replies):
        self.path, self.transcript, self.replies = path, transcript, replies
    def __enter__(self):
        self.transcript.append(("open", self.path))
        return self
    def __exit__(self, *_):
        self.transcript.append(("close", self.path))
    def write(self, data):
        self.transcript.append(("write", data))
    def drain(self):
        self.transcript.append(("drain",))
    def read(self, n, timeout):
        return self.replies.pop(0) if self.replies else b""


class ProtocolTests(unittest.TestCase):
    def run_transfer(self, reply):
        transcript = []
        path = Path("/dev/mock")
        blocks = u.wire_plan(b"x"*59324)
        ack = u.transfer(path, blocks, lambda p: FakeSerial(p, transcript, reply),
                         lambda seconds: transcript.append(("delay", seconds)), ack_timeout=.02)
        return ack, transcript, blocks, path

    def test_exact_transcript(self):
        ack, events, blocks, path = self.run_transfer([b"\xac", b"\x55", b"\x03"])
        self.assertEqual(ack, bytes.fromhex("ac 55 03"))
        self.assertEqual(events,
                         [("open", path), ("write", bytes.fromhex("ac 55 02 03")),
                          ("drain",), ("delay", .002), ("close", path),
                          ("delay", .010), ("open", path)] +
                         [("write", b) for b in blocks] +
                         [("drain",), ("close", path)])

    def test_ack_vendor_condition(self):
        self.assertTrue(u.ack_matches(b"\xac\x55\x03"))
        self.assertTrue(u.ack_matches(b"\x00\x55\x03\x99"))
        for bad in (b"", b"\x55\x03", b"\xac\x55", b"\xac\x55\x02",
                    b"\x00\xac\x55\x03"):
            self.assertFalse(u.ack_matches(bad))

    def test_timeout_and_nack(self):
        for reply in ([], [b"\xac\x55\x02"], [b"\xac\x55"]):
            with self.subTest(reply=reply), self.assertRaisesRegex(u.UpdaterError, "acknowledgement"):
                self.run_transfer(reply)

    def test_dry_run_never_opens_port(self):
        data = struct.pack("<II", 0x200018c8, 0x080018d9) + b"x"*(u.FW_LEN-8)
        with tempfile.TemporaryDirectory() as d, patch.object(u,"FW_SHA",hashlib.sha256(data).hexdigest()), patch.object(u,"choose_port", side_effect=AssertionError("port access")), patch.object(u,"transfer", side_effect=AssertionError("transfer")):
            f = Path(d)/"fw.bin"
            f.write_bytes(data)
            with patch("sys.stdout", new=io.StringIO()):
                self.assertEqual(openlcr.main(["flash", str(f), "--dry-run"]), 0)

    def test_openlcr_image_validation_and_carrier(self):
        vector = u.APP_BASE + 0x101
        vectors = [u.MSP_TOP, vector] + [0] * 14 + [vector] * 32
        image_data = struct.pack("<48I", *vectors) + b"\x00" * 64
        image = u.Image("openlcr", "test.bin", image_data)
        carrier = u.build_carrier(image, b"\xff" * u.FW_LEN)
        self.assertTrue(carrier.final_page_erased)
        self.assertEqual(len(carrier.data), u.FW_LEN)
        self.assertEqual(carrier.data[len(image_data):],
                         b"\xff" * (u.FW_LEN - len(image_data)))
        self.assertEqual(carrier.blocks[-1],
                         b"\xff" * (u.BLOCK_SIZE - 4) + u.END)
        bad = bytearray(image_data)
        bad[0:4] = struct.pack("<I", 0x20000000)
        with self.assertRaisesRegex(u.UpdaterError, "vector"):
            u.validate_openlcr_image(bytes(bad))


class WindowsPortTests(unittest.TestCase):
    """Windows naming and selection rules; these run on every platform."""

    def test_names_and_instance_ids(self):
        for name in ("COM10", "com10", "COM10:", "\\\\.\\COM10"):
            self.assertEqual(win32serial.normalize_name(name), "COM10")
        self.assertEqual(win32serial.parse_instance_id(r"USB\VID_1A86&PID_7523\5&1&0&2"),
                         ("1a86", "7523"))
        self.assertEqual(win32serial.parse_instance_id(r"ACPI\PNP0501\1"), ("", ""))

    def test_port_selection(self):
        rows = [("COM1", "", "", "Serial", "Communications Port"),
                ("COM10", "1a86", "7523", "CH341SER_A64", "USB-SERIAL CH340")]
        with patch.object(u, "WINDOWS", True), patch.object(
            win32serial, "list_ports", return_value=rows
        ):
            self.assertEqual(str(u.choose_port(None).path), "COM10")
            self.assertEqual(str(u.choose_port("com10").path), "COM10")
            with self.assertRaisesRegex(u.UpdaterError, "not a detected"):
                u.choose_port("COM1")
            self.assertIsInstance(u.open_serial(Path("COM10")), win32serial.WindowsSerial)


@unittest.skipIf(sys.platform == "win32", "needs a POSIX pseudo-terminal")
class TransportTests(unittest.TestCase):
    def test_raw_serial_on_pty(self):
        # PTYs do not implement hardware modem line ioctls; skip ONLY that ioctl.
        master, slave = pty.openpty()
        real_ioctl = u.fcntl.ioctl
        def ioctl(fd, request, *args):
            if request == termios.TIOCMBIC:
                return 0
            return real_ioctl(fd, request, *args)
        try:
            with patch.object(u.fcntl, "ioctl", side_effect=ioctl):
                with u.LinuxSerial(Path(os.ttyname(slave))) as s:
                    attrs = termios.tcgetattr(s.fd)
                    self.assertEqual(attrs[4], termios.B115200)
                    self.assertEqual(attrs[5], termios.B115200)
                    s.write(b"\xac\x55\x02\x03\n\xff")
                    s.drain()
                    self.assertEqual(os.read(master, 6), b"\xac\x55\x02\x03\n\xff")
                    os.write(master, b"\xac\x55\x03")
                    self.assertEqual(u.wait_ack(s, .1), b"\xac\x55\x03")
        finally:
            os.close(slave)
            os.close(master)


if __name__ == "__main__":
    unittest.main()
