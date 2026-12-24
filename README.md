# OpenLCR-P1

Open-source replacement firmware and tooling for the **FNIRSI LCR-P1** component
tester (NSING N32G032, Cortex-M0, 128×128 LCD).

OpenLCR is a standalone C11 firmware that replaces the stock application with
stock-style measurements and adds a Tools menu, Continuity / Live R /
Potentiometer / DHT manual modes, Zener Diode mode, multi-protocol IR decoding,
and an optional **PC Mode** with a compact binary USB serial protocol. The
included Python tooling runs on Linux and Windows.

> **Independent community project.** OpenLCR is not affiliated with, sponsored
> by, or endorsed by FNIRSI. The project is provided under the [MIT License](LICENSE).
> Flashing modifies your tester and is done entirely at your own risk.

## Read this before flashing

**Please read these risks first.** OpenLCR is a community firmware replacement,
not an official FNIRSI update. By flashing, you accept the following:

- **Flashing can brick your tester.** If a transfer is interrupted, power is
  lost, the wrong port or device is selected, or an error occurs, the tester
  may not boot normally. Recovery depends on the stock bootloader and a
  known-good stock image, and recovery is **not guaranteed**. Only flash a
  tester you are prepared to recover or replace.
- **Every flash erases calibration and settings.** The final flash page holds
  both the calibration data and saved settings. After flashing, the first boot
  runs open-socket calibration again. Keep **all three sockets empty** during
  calibration, or short-press **ZENER/MODE** to skip it and save safe defaults.
- **There is no firmware read-back or verified checksum in the stock updater
  protocol.** The bootloader acknowledgement only confirms its narrow vendor
  reply rule; it does **not** prove that the firmware was written correctly.
- **Do not disconnect USB during a transfer.** If a transfer fails or stalls,
  do not repeatedly retry or power-cycle in a loop. Inspect the tester and
  follow the [recovery guide](docs/recovery.md).
- **The CH341 USB bridge is generic.** It cannot identify the tester model.
  Verify the exact serial port yourself and use `--port` and
  `--confirm-test-device`; never flash an unrelated device.
- **Measurements are not a certified instrument reference.** Calibration,
  component classification, manual modes, DHT/Potentiometer support, IR
  decoding, and PC Mode behavior can contain limitations or inaccuracies. Test
  against known components before relying on results. Do not use OpenLCR for
  safety-critical, medical, or other high-risk decisions.
- **No warranty.** The firmware and tooling are provided “as is” under the MIT
  License, without warranty of any kind. Flash and use them at your own risk.

Before flashing, keep a known-good copy of the bundled stock image
`APP_LCR-P1-EN_V1.2.0_261111.bin` somewhere safe and read
[docs/recovery.md](docs/recovery.md).

## Quick start

### Option A — Flash a prebuilt release (no compiler needed)

Ready-to-flash builds are available on the
[GitHub Releases page](https://github.com/lefterisgar/openlcr-p1/releases/latest).
Download the raw firmware image `openlcr.bin` from the latest release. You
only need:

- a Linux or Windows PC with Python 3.11+
- a **data-capable** USB cable
- the repository’s flashing tool (`tools/openlcr.py`)
- the download file, for example `~/Downloads/openlcr.bin`

The commands below use Linux paths; Windows users should read the
[Windows notes](#windows) for `py`, `COM` port, and PowerShell equivalents.

If you do not already have the repository, clone it (no compiler is needed
just to flash):

```bash
git clone https://github.com/lefterisgar/openlcr-p1.git
cd openlcr-p1
```

Check the downloaded image before touching the tester:

```bash
python3 tools/openlcr.py inspect ~/Downloads/openlcr.bin
python3 tools/openlcr.py flash ~/Downloads/openlcr.bin --dry-run
```

#### Put the tester into upgrade mode

1. Disconnect USB and power the tester off.
2. Hold the **ZENER/MODE** button.
3. Press **TEST** while holding **ZENER/MODE**.
4. Connect USB, then release the buttons.
5. Check which serial port appeared:

```bash
python3 tools/openlcr.py ports
```

The CH341 bridge normally appears as `/dev/ttyUSB0`. If permission is denied,
ensure your user is in the `dialout` group and log out and back in:

```bash
sudo usermod -aG dialout "$USER"
```

#### Flash the firmware

Replace `/dev/ttyUSB0` with the exact port found above:

```bash
python3 tools/openlcr.py flash ~/Downloads/openlcr.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

Wait for all **116 blocks** and the bootloader acknowledgement. **Do not
unplug the tester during the transfer.** When the transfer finishes, the
tester restarts into its first-boot calibration flow.

#### First boot: open-socket calibration

Keep **all three sockets empty** and let the tester settle:

- The LCD shows `Calibration page` / `Remove all parts` / `Keep sockets open`.
- Let the open-socket check finish to save a fresh calibration, **or**
  short-press **ZENER/MODE** to skip it and save safe defaults for now.
- You can recalibrate later from **Tools → Calibration → TEST**.
- Settings and calibration live in the same flash record; every reflash erases
  them again.

### Option B — Build from source

Building requires Linux or Windows, Python 3.11+, Clang and `ld.lld` for
`thumbv6m-none-eabi` (Clang 16 is the reference; Xilinx Vivado 2025.2 is
auto-detected, or set `OPENLCR_CLANG` / `OPENLCR_LLD`). Flashing a prebuilt
image does not need the compiler. See the [Windows notes](#windows) for
Windows-specific setup.

```bash
git clone https://github.com/lefterisgar/openlcr-p1.git
cd openlcr-p1
make test          # host logic, PC-link, build and packaging tests
make build         # produces artifacts/openlcr.bin
make package       # optional: builds artifacts/openlcr-usb.bin
```

Then inspect and flash `artifacts/openlcr.bin` using the same tester steps
above:

```bash
python3 tools/openlcr.py inspect artifacts/openlcr.bin
python3 tools/openlcr.py flash artifacts/openlcr.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

For all commands, troubleshooting, and exit codes, see
[tools/README.md](tools/README.md).

## Windows

The main quick-start commands are written for Linux. On Windows:

- Use `py` in place of `python3`, and backslashes in paths. For example:

  ```powershell
  py tools\openlcr.py ports
  py tools\openlcr.py inspect "$HOME\Downloads\openlcr.bin"
  py tools\openlcr.py flash "$HOME\Downloads\openlcr.bin" --dry-run
  py tools\openlcr.py flash "$HOME\Downloads\openlcr.bin" ^
      --port COM3 --confirm-test-device
  ```

- The tester appears as a `COM` port such as `COM3` (or `COM10` and higher).
  If `ports` finds nothing, install the WCH **CH341SER** driver.
- `make` is usually unavailable. Use:

  ```powershell
  py tools\openlcr.py build
  py -B -m unittest discover -s tests -v
  ```

- To build on Windows, install LLVM (tested upstream with 16 and 23). The
  builder checks `PATH` and `C:\Program Files\LLVM\bin`, or set
  `OPENLCR_CLANG` and `OPENLCR_LLD` to the full `clang.exe` and `ld.lld.exe`
  paths.
- Different LLVM versions can produce different images. Published release
  sizes/hashes and hardware verification apply to the reference Clang 16
  build; an LLVM 23 build has not been validated on a physical tester.

## Using the tester

The two main buttons are **TEST** and **MODE/ZENER**. The side switch selects
component mode (low) or IR mode (high).

| Task | What to do |
| --- | --- |
| Measure a component | Insert it in a socket and short-press **TEST**. |
| Zener Diode mode | In idle, short-press **MODE/ZENER** to toggle Zener mode, then press **TEST** to measure `Vz`. |
| Open Tools | Hold **MODE/ZENER** for about 1 second while idle. |
| Move in menus | **ZENER/MODE** selects the next item; hold it to scroll. **TEST** = OK / open / toggle. |
| Back / exit | **Long TEST** backs out one level; on the Tools list it returns home; at home it powers off. |
| Manual modes | **Tools → Measurements** opens Continuity, Live R, DHT, or Potentiometer. **TEST** toggles Hold/Resume; **long MODE/ZENER** opens Tools and stops the function. |
| IR mode | Flip the side switch to IR. Short **MODE/ZENER** cycles waveform → IR Info → IR History. Short **TEST** on IR History clears history. |

Tools includes **Measurements**, Threshold, Buzzer, Auto-off, **Calibration**,
**Diagnostics**, **PC Mode**, **Restore defaults**, and **About**.

## PC Mode (optional USB companion link)

PC Mode is an explicit mode entered from **Tools → PC Mode**. It is never
automatic, and standalone serial is silent. Normal standalone use does not
need PC Mode.

1. On the tester, open **Tools** (hold **ZENER/MODE**), move to **PC Mode**, and
   press **TEST**. The LCD shows the framed `PC Mode` screen.
2. On Linux, open the CH341 serial port at **115200 8N1** and use the compact
   binary v1 protocol in
   [docs/protocols/usb-companion.md](docs/protocols/usb-companion.md). Start
   with `HELLO` and verify the `OLCR` magic.
3. The host can request component/Zener acquisitions, manual/DHT/Pot values,
   IR snapshots/history, diagnostics, calibration read, settings read/write,
   and bounded raw engine chunks.
4. Leave PC Mode with `SESSION_END`, or hold **TEST** for about 1.5 seconds.
   Long TEST returns to standalone idle instead of powering off.

While PC Mode is active, buttons other than long TEST are ignored; normal
button-press feedback still follows the Buzzer setting. LCD updates and
result/IR/manual beeps are suppressed, auto-off is paused, and low-battery
supervision is disabled because the tester is USB-powered. USART1, its RX
ring, and the PA9/PA10 pin mux are enabled only in PC Mode and shut down on
exit.

A separate PC-side GUI/CLI companion application is **not included** in this
repository. The protocol contract and firmware side are implemented and
hardware-tested; see the [protocol guide](docs/protocols/usb-companion.md).

## Recover or restore stock firmware

The bundled `APP_LCR-P1-EN_V1.2.0_261111.bin` is the unmodified FNIRSI v1.2.0
update image, kept as the stock recovery image. Put the tester into upgrade
mode as described above, then run:

```bash
python3 tools/openlcr.py flash APP_LCR-P1-EN_V1.2.0_261111.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

Read [docs/recovery.md](docs/recovery.md) first for the full recovery
walkthrough, permission help, calibration behavior, and recovery limitations.

## Repository layout

| Path | Contents |
| --- | --- |
| `firmware/c/` | C11 firmware sources: `include/` and `src/` for `board/`, `measure/`, `storage/`, `ui/`, `ir/`, `pc/` and `system/`, plus the linker script. English UI strings are centralized in `include/ui/ui_strings.h`. |
| `firmware/README.md` | Firmware developer guide: layout, configuration, runtime and safety rules. |
| `tools/openlcr.py` | Unified CLI: `build`, `inspect`, `package`, `ports`, `flash`. |
| `tools/builder.py` | Clang + LLD firmware builder backend. |
| `tools/flasher.py` | Image validation, FNIRSI updater framing, carrier packaging and USB transfer. |
| `tools/win32serial.py` | Windows COM-port discovery and serial transport (standard-library `ctypes`). |
| `tools/pc_mode_hw_test.py` | Optional hardware regression script for PC Mode. |
| `tools/README.md` | Tooling guide and flashing walkthrough. |
| `Makefile` | Shortcuts: `build`, `package`, `test`, `clean`. |
| `docs/` | Firmware, hardware, protocol and project documentation. |
| `docs/README.md` | Documentation index by topic. |
| `tests/` | Host logic, PC-link, build reproducibility, updater, packaging and docs tests. |
| `artifacts/` | Generated build output (git-ignored). |
| `APP_LCR-P1-EN_V1.2.0_261111.bin` | Official FNIRSI stock v1.2.0 image used as carrier baseline and recovery image. |

## Development and documentation

See [docs/development.md](docs/development.md) for the change loop, build
constraints, release steps, and commit guidelines.

- [Documentation index](docs/README.md) — all guides by topic
- [Recovery and calibration safety](docs/recovery.md) — flashing, first boot, stock restore
- [Firmware developer guide](firmware/README.md) — architecture, configuration and runtime
- [Tooling guide](tools/README.md) — CLI reference and troubleshooting
- [PC-link companion protocol](docs/protocols/usb-companion.md) — binary wire contract

## Stock firmware sample and license

`APP_LCR-P1-EN_V1.2.0_261111.bin` is the official FNIRSI LCR-P1 v1.2.0 update
image, included unchanged as the carrier baseline and recovery image. It
remains vendor firmware. OpenLCR-P1 itself is available under the
[MIT License](LICENSE).
