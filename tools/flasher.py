"""FNIRSI LCR-P1 update protocol, image validation, carrier packaging and USB transfer.

The stock v1.2.0 image is pinned by length and SHA-256 for the update carrier
baseline and recovery. OpenLCR application images are accepted structurally
without a firmware hash allowlist and are padded to the stock carrier size with
the final persistence page erased (0xFF).
"""

from __future__ import annotations

import array
from dataclasses import dataclass
import hashlib
import logging
import os
from pathlib import Path
import select
import stat
import struct
import sys
import time
import zipfile
from typing import Callable, Iterator

from tools import win32serial

WINDOWS = sys.platform == "win32"
if not WINDOWS:
    import fcntl
    import termios

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_STOCK = ROOT / "APP_LCR-P1-EN_V1.2.0_261111.bin"

START = bytes.fromhex("ac 55 02 03")
END = bytes.fromhex("78 56 34 12")
BLOCK_SIZE = 512
BAUD = 115200
ACK_TIMEOUT = 20.0

APP_BASE = 0x08001800  # inferred from vector table, not a wire address
APP_LIMIT = 0x0800FE00
MSP_TOP = 0x200018C8
VECTOR_WORDS = 48

FW_NAME = "APP_LCR-P1-EN_V1.2.0_261111.bin"
FW_LEN = 59324
FW_SHA = "84efc69d3cf84687c3fcbd38972e70fff08b5520bcab25283a3c492099205024"
LOG = logging.getLogger("openlcr")


class UpdaterError(Exception):
    pass


@dataclass(frozen=True)
class Firmware:
    name: str
    data: bytes

    @property
    def sha256(self) -> str:
        return hashlib.sha256(self.data).hexdigest()


@dataclass(frozen=True)
class Image:
    kind: str  # "stock" or "openlcr"
    name: str
    data: bytes

    @property
    def sha256(self) -> str:
        return hashlib.sha256(self.data).hexdigest()


@dataclass(frozen=True)
class Carrier:
    image: Image
    data: bytes
    blocks: tuple[bytes, ...]
    final_page_erased: bool

    @property
    def sha256(self) -> str:
        return hashlib.sha256(self.data).hexdigest()


def read_stock_firmware(path: Path) -> Firmware:
    """Read the exact stock v1.2.0 firmware from BIN or official ZIP."""
    path = Path(path)
    if path.suffix.lower() == ".zip":
        with zipfile.ZipFile(path) as archive:
            members = [x for x in archive.infolist()
                       if not x.is_dir() and Path(x.filename).suffix.lower() == ".bin"]
            if len(members) != 1:
                raise UpdaterError("ZIP must contain exactly one .bin firmware file.")
            member = members[0]
            if member.file_size != FW_LEN:
                raise UpdaterError(f"Unexpected firmware length: {member.file_size} bytes.")
            with archive.open(member) as stream:
                data = stream.read(FW_LEN + 1)
            name = Path(member.filename).name
    elif path.suffix.lower() == ".bin":
        with path.open("rb") as stream:
            data = stream.read(FW_LEN + 1)
        name = path.name
    else:
        raise UpdaterError("Select the original firmware .zip or extracted .bin.")
    fw = Firmware(name, data)
    if len(data) != FW_LEN or fw.sha256 != FW_SHA:
        raise UpdaterError("Firmware refused: not the exact analyzed English LCR-P1 v1.2.0 image "
                           f"(read {len(data)} bytes, SHA-256 {fw.sha256}).")
    sp, reset = struct.unpack_from("<II", data)
    if not (0x20000000 <= sp < 0x20010000 and sp % 4 == 0
            and reset & 1 and APP_BASE <= reset - 1 < APP_BASE + len(data)):
        raise UpdaterError("Invalid Cortex-M vector table.")
    return fw


def validate_openlcr_image(image: bytes) -> None:
    """Validate an OpenLCR raw image's vector table and application placement."""
    if len(image) < VECTOR_WORDS * 4:
        raise UpdaterError("firmware image is too small for the vector table")
    if APP_BASE + len(image) > APP_LIMIT:
        raise UpdaterError("firmware image overlaps or exceeds the application window")
    vectors = list(struct.unpack_from(f"<{VECTOR_WORDS}I", image, 0))
    if vectors[0] != MSP_TOP or (vectors[1] & 1) == 0:
        raise UpdaterError("invalid vector table")
    for slot, vector in enumerate(vectors):
        if slot == 0:
            continue
        if vector == 0:
            if slot < 16:
                continue
            raise UpdaterError(f"external vector slot {slot} is zero")
        if (vector & 1) == 0 or not (APP_BASE + VECTOR_WORDS * 4
                                     <= (vector & ~1) < APP_BASE + len(image)):
            raise UpdaterError(f"invalid vector in slot {slot}")


def load_image(path: Path) -> Image:
    """Load a stock ZIP/BIN or OpenLCR raw BIN and identify its type."""
    path = Path(path)
    if path.suffix.lower() == ".zip":
        fw = read_stock_firmware(path)
        return Image("stock", fw.name, fw.data)
    if path.suffix.lower() != ".bin":
        raise UpdaterError("Select a .bin firmware image or the stock .zip.")
    data = path.read_bytes()
    if len(data) == FW_LEN:
        fw = read_stock_firmware(path)
        return Image("stock", fw.name, fw.data)
    validate_openlcr_image(data)
    return Image("openlcr", path.name, data)


def frames(data: bytes) -> Iterator[bytes]:
    """Vendor algorithm: put END at final 4 bytes BEFORE copying firmware."""
    if not data:
        raise ValueError("Empty firmware.")
    for i in range(0, len(data), BLOCK_SIZE):
        chunk = data[i:i + BLOCK_SIZE]
        block = bytearray(b"\xff" * BLOCK_SIZE)
        block[-4:] = END
        block[:len(chunk)] = chunk
        yield bytes(block)
    if len(data) % BLOCK_SIZE in (0, 509, 510, 511):
        yield b"\xff" * (BLOCK_SIZE - 4) + END


def wire_plan(data: bytes) -> tuple[bytes, ...]:
    blocks = tuple(frames(data))
    if any(b.endswith(END) for b in blocks[:-1]):
        raise UpdaterError("Early end-marker collision; refusing transfer.")
    if not blocks[-1].endswith(END):
        raise UpdaterError("Internal error: missing end marker.")
    return blocks


def build_carrier(image: Image, stock_data: bytes | None = None) -> Carrier:
    """Build the USB carrier for a stock recovery or OpenLCR image."""
    if image.kind == "stock":
        return Carrier(image, image.data, wire_plan(image.data), False)
    if stock_data is None:
        raise UpdaterError("stock firmware baseline is required to package OpenLCR images")
    if len(image.data) > len(stock_data):
        raise UpdaterError("firmware image is larger than the stock update carrier")
    packaged = image.data + b"\xff" * (len(stock_data) - len(image.data))
    blocks = wire_plan(packaged)
    stock_blocks = wire_plan(stock_data)
    erased_final = b"\xff" * (BLOCK_SIZE - len(END)) + END
    if len(blocks) != len(stock_blocks) or blocks[-1] != erased_final:
        raise UpdaterError("final persistence packet is not erased")
    return Carrier(image, packaged, blocks, True)


def load_carrier(image: Image, stock_path: Path | None = None) -> Carrier:
    """Build a carrier, loading the pinned stock baseline when needed."""
    if image.kind == "stock":
        return build_carrier(image)
    stock = read_stock_firmware(Path(stock_path) if stock_path else DEFAULT_STOCK)
    return build_carrier(image, stock.data)


def ack_matches(response: bytes) -> bool:
    # The Windows tool decodes ASCII and tests zero-based indices 1 and 2 only.
    # Byte 0 and all trailing bytes are not checked by that implementation.
    return len(response) >= 3 and response[1:3] == b"\x55\x03"


@dataclass(frozen=True)
class Port:
    path: Path
    vendor: str
    product: str
    driver: str
    description: str

    @property
    def candidate(self) -> bool:
        if self.vendor.lower() != "1a86":
            return False
        # Windows service names are CH341SER, CH341SER_A64 and similar.
        return (self.driver in ("ch341", "ch341-uart")
                or self.driver.lower().startswith("ch341ser"))


def read_text(path: Path) -> str:
    try:
        return path.read_text(errors="replace").strip()
    except OSError:
        return ""


def discover_ports() -> list[Port]:
    if WINDOWS:
        return [Port(Path(name), *details) for name, *details in win32serial.list_ports()]
    result = []
    for entry in sorted(Path("/sys/class/tty").glob("ttyUSB*")):
        dev = (entry / "device").resolve()
        vendor = product = driver = desc = ""
        for parent in (dev, *dev.parents):
            link = parent / "driver"
            if link.is_symlink() and link.resolve().name in ("ch341", "ch341-uart"):
                driver = link.resolve().name
            if (parent / "idVendor").is_file() and (parent / "idProduct").is_file():
                vendor = read_text(parent / "idVendor")
                product = read_text(parent / "idProduct")
                desc = read_text(parent / "product")
                break
        node = Path("/dev") / entry.name
        if node.exists():
            result.append(Port(node, vendor, product, driver, desc))
    return result


def choose_port(requested: str | None) -> Port:
    ports = [p for p in discover_ports() if p.candidate]
    if requested:
        if WINDOWS:
            # COM names are not filesystem paths; compare them case-insensitively.
            name = win32serial.normalize_name(requested)
            matches = [p for p in ports if str(p.path).upper() == name]
        else:
            path = Path(requested).resolve()
            matches = [p for p in ports if p.path.resolve() == path]
        if len(matches) != 1:
            raise UpdaterError(f"{requested} is not a detected WCH CH341-family USB serial port. "
                               "Run 'ports' and check the cable/driver.")
        return matches[0]
    if len(ports) != 1:
        raise UpdaterError(f"Found {len(ports)} CH341 candidates; use --port to select one.")
    return ports[0]


class LinuxSerial:
    """Minimal blocking-style serial transport using Linux termios/select."""

    def __init__(self, path: Path):
        self.path = path
        self.fd: int | None = None

    def __enter__(self) -> LinuxSerial:
        self.fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK | os.O_CLOEXEC)
        try:
            if not stat.S_ISCHR(os.fstat(self.fd).st_mode):
                raise UpdaterError("Port is not a character device.")
            fcntl.ioctl(self.fd, termios.TIOCEXCL)
            attrs = termios.tcgetattr(self.fd)
            # Raw 8N1; no software/hardware flow control and no HUPCL.
            attrs[0] = 0
            attrs[1] = 0
            attrs[2] = termios.CLOCAL | termios.CREAD | termios.CS8 | termios.B115200
            attrs[3] = 0
            attrs[4] = attrs[5] = termios.B115200
            attrs[6][termios.VMIN] = 0
            attrs[6][termios.VTIME] = 0
            termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
            # .NET SerialPort defaults DTR/RTS to disabled.
            fcntl.ioctl(self.fd, termios.TIOCMBIC,
                        array.array("i", [termios.TIOCM_DTR | termios.TIOCM_RTS]))
            termios.tcflush(self.fd, termios.TCIOFLUSH)
            return self
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.fd is not None:
            fd, self.fd = self.fd, None
            try:
                fcntl.ioctl(fd, termios.TIOCNXCL)
            except OSError:
                pass
            finally:
                os.close(fd)

    def __exit__(self, typ, val, tb):
        self.close()

    def write(self, data: bytes, timeout: float = 10.0):
        deadline = time.monotonic() + timeout
        view = memoryview(data)
        while view:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([], [self.fd], [], remaining)[1]:
                raise UpdaterError("Serial write timed out.")
            try:
                n = os.write(self.fd, view)
            except BlockingIOError:
                continue
            if n <= 0:
                raise UpdaterError("Serial port closed during write.")
            view = view[n:]

    def drain(self):
        termios.tcdrain(self.fd)

    def read(self, size: int, timeout: float) -> bytes:
        if not select.select([self.fd], [], [], max(0, timeout))[0]:
            return b""
        try:
            data = os.read(self.fd, size)
        except BlockingIOError:
            return b""
        if not data:
            # With VMIN=0, an empty read may also mean no bytes arrived.
            time.sleep(0.01)
        return data


def open_serial(path: Path):
    """Return the serial transport for this platform (a context manager)."""
    return win32serial.WindowsSerial(path) if WINDOWS else LinuxSerial(path)


def permission_hint() -> str:
    if WINDOWS:
        return "Close serial monitors or other programs that may be using the COM port."
    return "Check serial-port permissions (for example, dialout group membership)."


def wait_ack(serial, timeout: float = ACK_TIMEOUT) -> bytes:
    """Accumulate potentially fragmented replies; never scan arbitrarily for ACK."""
    deadline = time.monotonic() + timeout
    result = bytearray()
    while len(result) < 3:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        result.extend(serial.read(64, min(remaining, 0.25)))
    if not ack_matches(result):
        detail = bytes(result).hex(" ") or "no bytes"
        raise UpdaterError(f"No valid final acknowledgement ({detail}). "
                           "Firmware may have been written; verify on device before retrying.")
    return bytes(result)


def transfer(path: Path, blocks: tuple[bytes, ...],
             serial_factory: Callable = open_serial,
             delay: Callable[[float], None] = time.sleep,
             progress: Callable[[int, int], None] | None = None,
             ack_timeout: float = ACK_TIMEOUT) -> bytes:
    """Send exactly the observed start/close/10 ms/reopen/block protocol."""
    LOG.debug("Opening serial for start command: %s", path)
    with serial_factory(path) as serial:
        serial.write(START)
        serial.drain()
        # Allow the 4 bytes to leave the USB bridge before closing the port.
        delay(0.002)
    delay(0.010)
    LOG.debug("Reopening serial for %s data blocks", len(blocks))
    with serial_factory(path) as serial:
        for i, block in enumerate(blocks, 1):
            serial.write(block)
            if progress:
                progress(i, len(blocks))
        serial.drain()
        LOG.debug("Output drained; waiting for final ACK")
        return wait_ack(serial, ack_timeout)
