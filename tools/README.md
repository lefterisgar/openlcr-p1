# Tooling

All OpenLCR-P1 tooling goes through one command-line entry point:
`tools/openlcr.py`. It builds the firmware, inspects images, packages USB
carriers, lists serial ports and transfers firmware.

The internal modules are kept separate by responsibility:

| Path | Role |
| --- | --- |
| `tools/openlcr.py` | User-facing CLI (`build`, `inspect`, `package`, `ports`, `flash`). |
| `tools/builder.py` | Clang + LLD firmware builder backend. |
| `tools/flasher.py` | Image validation, FNIRSI update framing, carrier packaging, serial transport and ACK handling. |
| `tools/win32serial.py` | Windows COM port discovery (SetupAPI) and serial transport, via `ctypes`. |
| `tools/pc_mode_hw_test.py` | Optional hardware regression for the PC-link v1 protocol (requires the tester in PC Mode). |
| `Makefile` | Shortcuts for `build`, `package`, `test` and `clean`. |
| `firmware/` | C firmware sources, linker script and firmware developer guide. |
| `tests/` | Host logic, PC-link handler/serialization tests, build reproducibility, updater protocol and packaging tests. |

## Requirements

- Linux or Windows host. Linux uses sysfs and `termios`; Windows uses
  SetupAPI and Win32 serial calls. See
  [Windows notes](../README.md#windows).
- Python 3.11+
- Clang (16 is the reference; 23 also builds) and `ld.lld` targeting `thumbv6m-none-eabi` for `build`
  (Xilinx Vivado 2025.2 is auto-detected, or set `OPENLCR_CLANG` and
  `OPENLCR_LLD`); other commands do not need the compiler toolchain

## First-time flashing walkthrough

If you just want to run the firmware on a tester, follow this order:

1. **Build or obtain an image.** `make build` produces
   `artifacts/openlcr.bin` (or use an existing OpenLCR `.bin`). To build you
   need Clang/LLD; to flash you only need Python and the serial port.
2. **Enter upgrade mode.** Power the tester off, disconnect USB, hold
   **ZENER/MODE**, press **TEST**, then connect USB. Confirm the device with
   `python3 tools/openlcr.py ports` and read
   [the recovery guide](../docs/recovery.md) before transferring anything.
3. **Check the plan without sending data.**
   `python3 tools/openlcr.py flash artifacts/openlcr.bin --dry-run`
4. **Flash explicitly.** Pick the exact port shown by `ports` and confirm it
   is your test unit:

   ```bash
   python3 tools/openlcr.py flash artifacts/openlcr.bin \
       --port /dev/ttyUSB0 --confirm-test-device
   ```

   Wait for 116 blocks and the bootloader acknowledgement. Do not unplug
   during the transfer.
5. **Calibrate on first boot.** With all sockets empty, let the open-socket
   calibration finish, or short-press **ZENER/MODE** to skip and save defaults.
   Every flash erases the calibration/settings page.
6. **After first boot**, standalone mode is ready. For USB control, use
   **Tools -> PC Mode** on the tester and the protocol in
   [docs/protocols/usb-companion.md](../docs/protocols/usb-companion.md).

If flashing fails, stop and follow the troubleshooting steps below and the
[recovery guide](../docs/recovery.md); do not retry in an uncontrolled loop.

## Commands

### Build

```bash
make build
# or
python3 tools/openlcr.py build
```

The default output directory is `artifacts/`, producing `openlcr.bin`,
`openlcr.elf` and `openlcr.map`. Pass a directory to write elsewhere, and
`--build-date "Dec 21 2026"` to pin the build date for reproducible releases.

### Inspect

```bash
python3 tools/openlcr.py inspect artifacts/openlcr.bin
python3 tools/openlcr.py inspect APP_LCR-P1-EN_V1.2.0_261111.bin
```

`inspect` auto-detects the exact stock v1.2.0 image versus an OpenLCR raw
image, validates the vector table and layout, prints size/hash/vectors and the
carrier plan, and never opens a serial port.

### Package

```bash
make package
# or
python3 tools/openlcr.py package artifacts/openlcr.bin \
    --output artifacts/openlcr-usb.bin
```

`--stock` overrides the default bundled `APP_LCR-P1-EN_V1.2.0_261111.bin`
baseline. The output file is replaced atomically; the command refuses to use
the input image path as the output path.

- A stock v1.2.0 image is packaged unchanged for recovery; its final page is
  preserved.
- An OpenLCR image is padded to the 59,324-byte stock carrier size with the
  final persistence page erased (`0xFF`). The carrier contains 116 packets.
  First boot after flashing therefore runs open-socket calibration once.

### Ports

```bash
python3 tools/openlcr.py ports
```

Lists `/dev/ttyUSB*` devices (`COM` ports on Windows) without opening them and marks CH341-family
candidates. A CH341 bridge is generic and does not identify the attached
device model.

### Flash

```bash
python3 tools/openlcr.py flash artifacts/openlcr.bin --dry-run
python3 tools/openlcr.py flash artifacts/openlcr.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

`--dry-run` validates the image, builds the carrier in memory and prints the
plan without touching a serial port. A real transfer requires both an explicit
`--port` and `--confirm-test-device`, verifies the CH341 bridge
(`1a86:7523`) and shows block progress while sending.

Before running the real transfer, make sure the tester is in upgrade mode
(power off, hold ZENER/MODE, press TEST, connect USB), confirm the port with
`python3 tools/openlcr.py ports`, and have read
[the recovery guide](../docs/recovery.md). The flash erases calibration and
settings; first boot runs open-socket calibration once.

The bootloader ACK rule only checks reply bytes at indices 1–2 (`55 03`). There
is no host read-back or verified CRC exchange, so an ACK does not prove flash
contents. If a transfer is interrupted, inspect the tester before retrying; do
not immediately power-cycle or retransmit.

OpenLCR images are accepted structurally without a firmware hash allowlist.
The stock v1.2.0 image remains pinned by length and SHA-256 for the carrier
baseline and stock recovery. Flashing an OpenLCR image erases the persistence
page, so calibration does not survive a reflash.

## Makefile shortcuts

```bash
make build      # build artifacts/openlcr.bin
make package    # build and package artifacts/openlcr-usb.bin
make test       # run the full host test suite
make clean      # remove artifacts and __pycache__ directories
```

Flashing is intentionally not a Makefile target; it stays an explicit
`tools/openlcr.py flash` command with port selection and confirmation.

## PC Mode hardware regression

With the tester in **Tools -> PC Mode** and all sockets open, run the tracked
protocol check against the explicit serial port:

```bash
python3 tools/pc_mode_hw_test.py --port /dev/ttyUSB0
```

The script exercises the 216-check v1 regression (handshake, diagnostics,
calibration read, settings write/restore, raw chunks, component/Zener
acquisitions, manual/DHT/Pot getters, IR getters, error cases and
`SESSION_END`) and restores the original settings. It exits PC Mode at the end
and is intentionally separate from `make test`.

## Troubleshooting

- `No /dev/ttyUSB* devices detected`: connect only the tester in upgrade mode
  with a data-capable USB cable and check that the CH341 driver is loaded.
- `Permission denied` opening the port: make sure the user can access the
  serial device (for example `dialout` group membership on common Linux
  distributions, then log out and back in) or adjust the udev rules.
- Port busy or not a CH341 candidate: close serial monitors or other flashing
  tools, then select the port explicitly with `--port`.
- `Found N CH341 candidates`: pass `--port`; the bridge is generic and cannot
  identify the attached device.
- `package --output` errors: the output must not be the input image or a
  directory. Valid output files are replaced atomically.
- Interrupted flash: do not retry automatically or power-cycle immediately.
  Inspect the tester and follow the [recovery guide](../docs/recovery.md).

## Tests

`make test` runs `python3 -B -m unittest discover -s tests -v`, covering C host
logic, PC-link handler/compact-result serialization tests, reproducible
firmware builds, framing across all remainders, ACK matching, dry-run behavior,
carrier packaging, CLI validation, Markdown link checks and the documentation
index.
