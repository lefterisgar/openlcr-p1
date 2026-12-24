#!/usr/bin/env python3
"""OpenLCR-P1 unified firmware tooling.

Build the firmware, inspect or package update images, list serial ports and
transfer a carrier with explicit port and confirmation.
"""

from __future__ import annotations

import argparse
import logging
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools import __version__, builder, flasher
from tools.flasher import APP_BASE, APP_LIMIT


def write_atomic(path: Path, data: bytes) -> None:
    """Publish data at path atomically, replacing an existing file."""
    path = Path(path)
    if path.exists() and path.is_dir():
        raise flasher.UpdaterError(f"output path is a directory: {path}")
    path.parent.mkdir(parents=True, exist_ok=True)
    staged_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=f".{path.name}.",
                                         delete=False) as staged:
            staged_path = Path(staged.name)
            staged.write(data)
            staged.flush()
            os.fsync(staged.fileno())
        os.replace(staged_path, path)
        staged_path = None
    finally:
        if staged_path is not None:
            try:
                staged_path.unlink(missing_ok=True)
            except OSError:
                pass


def print_image_info(image: flasher.Image) -> None:
    if image.kind == "stock":
        kind = "Stock FNIRSI LCR-P1 v1.2.0 (exact hash verified)"
    else:
        kind = "OpenLCR-P1 raw firmware"
    sp, reset = struct.unpack_from("<II", image.data, 0)
    print(f"Type     : {kind}")
    print(f"File     : {image.name}")
    print(f"Size     : {len(image.data):,} bytes")
    print(f"SHA-256  : {image.sha256}")
    print(f"Vectors  : SP=0x{sp:08x}, reset=0x{reset:08x}")
    if image.kind == "openlcr":
        total = APP_LIMIT - APP_BASE
        used = len(image.data)
        print(f"Window   : {used:,} / {total:,} bytes used, {total - used:,} free below 0x{APP_LIMIT:08X}")


def print_carrier_info(carrier: flasher.Carrier) -> None:
    print(f"Carrier  : {len(carrier.data):,} bytes, {len(carrier.blocks)} packets, "
          f"SHA-256 {carrier.sha256}")
    if carrier.final_page_erased:
        print("Final page: erased (0xFF); first boot runs calibration once")
    else:
        print("Final page: stock final page preserved")


def print_package_result(carrier: flasher.Carrier, output: Path | None = None) -> None:
    image = carrier.image
    if image.kind == "stock":
        print(f"Stock recovery image {len(image.data)} bytes SHA-256 {image.sha256}", flush=True)
    else:
        print(f"OpenLCR raw image {len(image.data)} bytes SHA-256 {image.sha256}", flush=True)
    print(f"USB carrier {len(carrier.data)} bytes SHA-256 {carrier.sha256}", flush=True)
    if carrier.final_page_erased:
        print(f"{len(carrier.blocks)} packets. Final persistence page erased (0xFF).", flush=True)
    else:
        print(f"{len(carrier.blocks)} packets. Stock final page preserved.", flush=True)
    if output is not None:
        print(f"Wrote {output}", flush=True)


def cmd_build(args) -> int:
    directory = args.directory if args.directory is not None else Path("artifacts")
    try:
        raw, elf = builder.build(directory, verbose=args.verbose, build_date=args.build_date)
    except (OSError, RuntimeError, subprocess.CalledProcessError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"Raw image: {directory / 'openlcr.bin'} ({len(raw):,} bytes)")
    print(f"ELF      : {elf}")
    return 0


def cmd_inspect(args) -> int:
    image = flasher.load_image(args.image)
    print_image_info(image)
    if image.kind == "stock":
        print_carrier_info(flasher.build_carrier(image))
        return 0
    try:
        carrier = flasher.load_carrier(image, args.stock)
    except (flasher.UpdaterError, OSError) as exc:
        if args.stock is not None:
            raise
        print(f"Carrier  : unavailable ({exc})")
        return 0
    print_carrier_info(carrier)
    return 0


def cmd_package(args) -> int:
    if args.output.resolve() == args.image.resolve():
        raise flasher.UpdaterError("output path must differ from the input image")
    image = flasher.load_image(args.image)
    carrier = flasher.load_carrier(image, args.stock)
    write_atomic(args.output, carrier.data)
    print_package_result(carrier, args.output)
    return 0


def cmd_ports(args) -> int:
    ports = flasher.discover_ports()
    if not ports:
        kind = "COM" if flasher.WINDOWS else "/dev/ttyUSB*"
        print(f"No {kind} devices detected. Connect the tester in upgrade mode.")
        return 0
    for port in ports:
        tag = "  [CH341 candidate; not model identification]" if port.candidate else ""
        print(f"{port.path}  {port.vendor or '????'}:{port.product or '????'}  "
              f"{port.driver or 'other'}  {port.description}{tag}")
    return 0


def cmd_flash(args) -> int:
    if not args.dry_run:
        if not args.port:
            raise flasher.UpdaterError("--port is required for flashing; use --dry-run to validate only")
        if not args.confirm_test_device:
            raise flasher.UpdaterError("--confirm-test-device is required for flashing")

    image = flasher.load_image(args.image)
    carrier = flasher.load_carrier(image, args.stock)
    print_image_info(image)
    print_carrier_info(carrier)

    if args.dry_run:
        print("DRY RUN: no serial port opened, no bytes sent.")
        return 0

    port = flasher.choose_port(args.port)
    if (port.vendor, port.product) != ("1a86", "7523"):
        raise flasher.UpdaterError(
            f"selected port {port.path} is {port.vendor}:{port.product}; expected 1a86:7523")
    print(f"Target   : {port.path} ({port.vendor}:{port.product}, {port.driver})")
    print("WARNING: CH341 is a generic bridge and cannot identify the tester model.")
    print("Confirm only the LCR-P1 is connected in upgrade mode, battery charged and USB stable.")
    if carrier.final_page_erased:
        print("The final persistence page will be erased; calibration runs once on first boot.")
    print("Do not disconnect once the transfer starts.")

    def progress(i, n):
        print(f"\rSending firmware: {i:3}/{n} blocks ({i * 100 / n:5.1f}%)",
              end="", flush=True)

    try:
        response = flasher.transfer(port.path, carrier.blocks, progress=progress)
    except KeyboardInterrupt:
        print("\nInterrupted. Flash state unknown; inspect the tester before retrying.",
              file=sys.stderr)
        return 130
    except (OSError, flasher.UpdaterError) as exc:
        print(f"\nERROR: transfer interrupted: {exc}", file=sys.stderr)
        if isinstance(exc, PermissionError):
            print(flasher.permission_hint(), file=sys.stderr)
        print("The tester may have been written; inspect it before retrying.", file=sys.stderr)
        return 2

    print()
    print(f"Bootloader acknowledgement: {response.hex(' ')}")
    print("Accepted by bootloader according to vendor ACK rule; "
          "no independent flash read-back is available.")
    if carrier.final_page_erased:
        print("Wait for restart; first boot will ask for open-socket calibration.")
    else:
        print("Wait for restart and check the tester.")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="openlcr", description=__doc__)
    parser.add_argument("--version", action="version",
                        version=f"OpenLCR tooling {__version__}")
    sub = parser.add_subparsers(dest="command", required=True)

    build_parser_ = sub.add_parser("build", help="build the OpenLCR-P1 firmware")
    build_parser_.add_argument("directory", nargs="?", type=Path, default=None,
                               help="output directory (default: artifacts)")
    build_parser_.add_argument("--build-date",
                               help='override OPENLCR_BUILD_DATE (for example "Dec 21 2026")')
    build_parser_.add_argument("-v", "--verbose", action="store_true")
    build_parser_.set_defaults(func=cmd_build)

    inspect_parser = sub.add_parser("inspect", help="validate and describe a firmware image")
    inspect_parser.add_argument("image", type=Path,
                                help="OpenLCR .bin or stock v1.2.0 .bin/.zip")
    inspect_parser.add_argument("--stock", type=Path, default=None,
                                help="stock v1.2.0 BIN or ZIP baseline (default: bundled sample)")
    inspect_parser.set_defaults(func=cmd_inspect)

    package_parser = sub.add_parser("package", help="build a USB update carrier")
    package_parser.add_argument("image", type=Path,
                                help="OpenLCR .bin or stock v1.2.0 .bin/.zip")
    package_parser.add_argument("--output", type=Path, required=True,
                                help="write the packaged USB carrier here (atomically replaced)")
    package_parser.add_argument("--stock", type=Path, default=None,
                                help="stock v1.2.0 BIN or ZIP baseline (default: bundled sample)")
    package_parser.set_defaults(func=cmd_package)

    ports_parser = sub.add_parser("ports", help="list detected CH341 serial ports")
    ports_parser.set_defaults(func=cmd_ports)

    flash_parser = sub.add_parser("flash", help="package and transfer a firmware image")
    flash_parser.add_argument("image", type=Path,
                              help="OpenLCR .bin or stock v1.2.0 .bin/.zip")
    flash_parser.add_argument("--port", help="explicit serial port, for example /dev/ttyUSB0 or COM3")
    flash_parser.add_argument("--confirm-test-device", action="store_true",
                              help="confirm the attached tester may be flashed")
    flash_parser.add_argument("--stock", type=Path, default=None,
                              help="stock v1.2.0 BIN or ZIP baseline (default: bundled sample)")
    flash_parser.add_argument("--dry-run", action="store_true",
                              help="validate and print the plan without opening a port")
    flash_parser.add_argument("-v", "--verbose", action="store_true")
    flash_parser.set_defaults(func=cmd_flash)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if getattr(args, "verbose", False):
        logging.basicConfig(level=logging.DEBUG, format="%(levelname)s: %(message)s")
    try:
        return args.func(args)
    except (flasher.UpdaterError, OSError, ValueError, zipfile.BadZipFile) as exc:
        print(f"error: {exc}", file=sys.stderr)
        if isinstance(exc, PermissionError):
            print(flasher.permission_hint(), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
