# Tooling

All OpenLCR-P1 command-line tooling goes through one entry point:
`tools/openlcr.py`. It builds the firmware, inspects images, lists serial ports,
launches the flasher GUI and transfers firmware.

The desktop host implementation for the optional PC-link protocol lives in the
separate [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion)
repository.

GitHub Releases also provide `openlcr-tools-vX.Y.Z.zip`, a standalone bundle
containing this `tools/` directory, the firmware sources, tests, the bundled
stock recovery image and documentation for use without cloning the repository.

The internal modules are kept separate by responsibility:

| Path | Role |
| --- | --- |
| `tools/openlcr.py` | User-facing CLI (`build`, `inspect`, `ports`, `gui`, `flash`). |
| `tools/flasher_gui.py` | Lightweight Tkinter GUI for validation, port selection, confirmation, progress and flashing. |
| `tools/build_flasher_gui.py` | PyInstaller build helper for standalone Linux/Windows GUI executables. |
| `tools/builder.py` | Clang + LLD firmware builder backend. |
| `tools/flasher.py` | Image validation, FNIRSI update framing, carrier packaging, serial transport and ACK handling. |
| `tools/win32serial.py` | Windows COM port discovery (SetupAPI) and serial transport, via `ctypes`. |
| `tools/pc_mode_hw_test.py` | Optional hardware regression for the PC-link v2 protocol (requires the tester in PC Mode). |
| `tools/release_notes.py` | Release note renderer that appends artifact sizes/SHA-256 values and writes `SHA256SUMS` for the release workflows. |
| `Makefile` | Shortcuts for `build`, `test` and `clean`. |
| `firmware/` | C firmware sources, linker script and firmware developer guide. |
| `tests/` | Host logic, PC-link handler/serialization tests, build reproducibility, updater protocol and packaging tests. |

## Requirements

- Linux or Windows host. Linux uses sysfs and `termios`; Windows uses
  SetupAPI and Win32 serial calls. See
  [Windows notes](../README.md#windows).
- Python 3.11+
- Clang (LLVM 23 is the CI baseline; newer releases also build) and
  `ld.lld` targeting `thumbv6m-none-eabi` for `build` (install the LLVM/Clang
  package, or set `OPENLCR_CLANG` and `OPENLCR_LLD`); other commands do not
  need the compiler toolchain.
- Tkinter for the flasher GUI (`python3-tk` on Debian/Ubuntu,
  `python3-tkinter` on Fedora; the official Windows Python installer includes
  Tk). PyInstaller is optional and only needed to build standalone executables.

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
5. **Calibrate on first boot.** With all sockets empty, wait for the
   open-socket calibration flow (`Keep sockets open` → `Calibrating...` →
   `Done`/`Failed`) to finish. Current firmware does not offer a skip action;
   every flash erases the calibration/settings page, and **Restore defaults**
   erases it again and reruns calibration.
6. **After first boot**, standalone mode is ready. For USB control, use
   **Tools -> PC Mode** on the tester with
   [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) or
   another host implementing
   [docs/protocols/usb-companion.md](../docs/protocols/usb-companion.md).

If flashing fails, stop and follow the troubleshooting steps below and the
[recovery guide](../docs/recovery.md); do not retry in an uncontrolled loop.

## Flasher GUI

`tools/flasher_gui.py` is a small cross-platform Tkinter front-end over the
same validation, carrier packaging, CH341 discovery and confirmed transfer
code used by the CLI. Launch it from Linux or Windows:

```bash
python3 tools/flasher_gui.py          # Linux
python3 tools/openlcr.py gui          # Linux
py tools\flasher_gui.py               # Windows
```

Optional arguments: pass an image path to preload it, or use `--version` and
`--self-test` (useful for packaged executables).

<p align="center">
  <img src="../docs/images/flasher-gui.png" alt="OpenLCR Flasher GUI showing validated firmware, selected CH341 port and confirmed flashing" width="520">
</p>

Workflow:

1. **Browse** for an OpenLCR raw `.bin`, the stock recovery `.bin`, or the
   stock `.zip`. The image is validated locally and the GUI displays its type,
   size, SHA-256, vector table, carrier size/packets/hash and whether the
   persistence page will be erased. No serial port is opened during validation.
2. Put the tester in upgrade mode, click **Refresh**, and select the detected
   CH341 port. Only `1a86:7523` ports are accepted for flashing.
3. Tick the explicit device-confirmation box, click **Flash firmware**, and
   approve the final confirmation dialog. The transfer runs on a worker thread
   with block progress; the window cannot be closed while flashing is active.
4. On success the GUI displays the bootloader acknowledgement, the no-read-back
   limitation and the first-boot calibration reminder. Errors show the failure
   detail, including the Linux permission hint when relevant.

Standalone executables are built from tagged releases with PyInstaller and
published as `openlcr-flasher-linux-x86_64.tar.gz` and
`openlcr-flasher-windows-x86_64.exe`. To build locally:

```bash
python -m pip install pyinstaller
python tools/build_flasher_gui.py --self-test
# output: dist/flasher/openlcr-flasher (Linux) or openlcr-flasher.exe (Windows)
```

The flasher GUI shares the project/tooling version (`tools/__init__.py`) and
release cadence; there is no separate GUI version or release stream. The
standalone executables are unsigned; Windows may show a SmartScreen prompt and
some antivirus tools may inspect the PyInstaller wrapper before first launch.

## Commands

### Build

```bash
make build
# or
python3 tools/openlcr.py build
```

The default output directory is `artifacts/`, producing `openlcr.bin`,
`openlcr.elf` and `openlcr.map`. Pass a directory to write elsewhere, and
`--build-date` (using the `__DATE__` format) to pin the build date for
reproducible releases.

### Inspect

```bash
python3 tools/openlcr.py inspect artifacts/openlcr.bin
python3 tools/openlcr.py inspect APP_LCR-P1-EN_V1.2.0_261111.bin
```

`inspect` auto-detects the exact stock v1.2.0 image versus an OpenLCR raw
image, validates the vector table and layout, prints size/hash/vectors and the
carrier plan, and never opens a serial port.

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

The script exercises the v2 protocol regression (handshake, combined
diagnostics/calibration and settings payloads, raw chunks, component/Zener
acquisitions, manual/DHT/Pot getters, IR getters, error cases and
`SESSION_END`). It uses a 30 s timeout for blocking component/Zener
acquisitions, attempts to restore the original settings and exit PC Mode to
the Tools menu (PC Mode selected) on both success and failure, and is
intentionally separate from `make test`. If cleanup cannot complete (for
example, the port is disconnected or cleanup is interrupted), hold **TEST** to
leave PC Mode and verify/re-enter settings; the device has no cancel or
status-retry deduplication for a timed-out blocking request.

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
- Interrupted flash: do not retry automatically or power-cycle immediately.
  Inspect the tester and follow the [recovery guide](../docs/recovery.md).

## Tests

`make test` runs `python3 -B -m unittest discover -s tests -v`, covering C host
logic, PC-link handler/compact-result serialization tests, reproducible
firmware builds, framing across all remainders, ACK matching, dry-run behavior,
carrier building, CLI validation, Markdown link checks, the documentation
index, release-note checksum rendering, flasher GUI validation/state/worker
tests (Tk tests run when a display is available; Linux CI uses Xvfb) and
PyInstaller build self-tests in CI.
