<h1 align="center">OpenLCR-P1</h1>

<p align="center">
  <strong>Open-source C firmware implementation and tooling for the FNIRSI LCR-P1 component tester</strong>
</p>

<p align="center">
  <img src="docs/images/boot.webp" alt="FNIRSI LCR-P1 booting OpenLCR v1.0.0" width="560">
</p>

<p align="center"><sub><em>FNIRSI LCR-P1 booting OpenLCR v1.0.0.</em></sub></p>

<p align="center">
  <a href="#read-this-before-flashing"><strong>Read before flashing</strong></a> ·
  <a href="#quick-start"><strong>Quick start</strong></a> ·
  <a href="docs/gallery.md"><strong>Photo gallery</strong></a>
</p>

> **Disclaimer:** OpenLCR is not affiliated with, sponsored
> by, or endorsed by FNIRSI. The project is provided as-is under the [MIT License](LICENSE).
> Flashing modifies your tester and is done entirely at your own risk.

## What is OpenLCR?

OpenLCR replaces the original firmware, keeps the familiar component testing
experience while adding new measurement modes, USB connectivity and more
control over your device.

This project started with a simple question: what else could this little tester
do with its own open-source firmware?

After reverse-engineering the hardware and firmware update protocol, OpenLCR
was born.

## What OpenLCR improves

### New features

- **Continuity testing** with audible feedback and adjustable threshold
- **Live resistance measurements** with real-time readings
- **Potentiometer testing** and diagnostics
- **DHT11/DHT22 and Dallas 1-Wire (DS18B20 family) sensor support** with automatic pinout detection and sensor serial readout
- **Tools menu** with persistent settings
- **USB PC Mode** with [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) support

### Improvements

- Faster automatic component detection and probe discharge
- Redesigned Zener diode measurement screen
- Extended IR protocol support (Samsung, Sony SIRC, RC5 and RC6 mode 0)
- IR repeat handling and duplicate frame suppression
- Optimized LCD rendering with partial screen updates
- Revised calibration workflow with result validation
- Adjustable auto-off timeout and buzzer control
- More reliable low-battery detection

### Firmware and tooling

- Open-source firmware written in C11
- Documented USB communication protocol
- Cross-platform command-line tools for Linux and Windows
- Firmware flasher with Python Tkinter GUI
- Firmware validation and dry-run support
- Automated testing and reproducible builds

**Note:** External battery voltage measurement has been intentionally removed for
safety reasons. Internal battery monitoring remains available.

Scope boundaries and deferred hardware work are tracked in the
[roadmap](docs/project/roadmap.md).

## OpenLCR in action

Real photographs of OpenLCR running on the original FNIRSI LCR-P1. The displays
show actual firmware output, not simulated screenshots.

| Component identification | DHT22 sensor |
| :---: | :---: |
| <img src="docs/images/mosfet.webp" alt="P-channel MOSFET identification on OpenLCR" width="360"> | <img src="docs/images/dht22-sensor.webp" alt="DHT22 sensor module connected to the tester" width="360"> |
| P-channel MOSFET measurement | DHT22 module in the tester socket |
| <img src="docs/images/measurements-menu.webp" alt="Measurements menu" width="360"> | <img src="docs/images/dht22-reading.webp" alt="DHT22 display showing humidity and temperature" width="360"> |
| Manual measurement modes | Live temperature and humidity |

[More device photos, diagnostics and the first custom firmware milestone →](docs/gallery.md)

## Read this before flashing

**OpenLCR is a community firmware replacement, not an official FNIRSI update. By
flashing, you accept these risks:**

- **Flashing can brick your tester.** An interrupted transfer, power loss, wrong
  port, or error may prevent normal boot. Recovery depends on the stock bootloader
  and a known-good stock image, and is **not guaranteed**. Only flash a tester you
  are prepared to recover or replace.
- **Flashing overwrites the stock calibration region.** Due to the limited flash on
  the device and the different calibration scheme OpenLCR uses, the stock calibration
  region is overwritten. The effects of doing so remain unknown. **Proceed at your own risk.**
- **There is no firmware read-back or verified checksum in the stock updater
  protocol.** The bootloader acknowledgement only confirms its narrow vendor reply
  rule; it does **not** prove the firmware was written correctly.
- **Do not disconnect USB during a transfer.** If a transfer fails or stalls, do
  not retry in a loop or immediately power-cycle the tester; inspect it and follow
  the [recovery guide](docs/recovery.md).
- **The CH341 USB bridge is generic.** It cannot identify the tester model. Verify
  the exact serial port yourself and use `--port` and `--confirm-test-device`;
  never flash an unrelated device.
- **Measurements are not a certified instrument reference.** Calibration,
  component classification, manual modes, DHT/1-Wire/Potentiometer support, IR decoding
  and PC Mode can contain limitations or inaccuracies. Test against known
  components before relying on results, and do not use OpenLCR for
  safety-critical, medical, or other high-risk decisions.
- **No warranty.** The firmware and tooling are provided “as is” under the
  [MIT License](LICENSE), without warranty of any kind. Flash and use them at your
  own risk.

If you lack the technical knowledge to understand any of the above, then do **NOT**
proceed with modifying your tester. Doing so may void your warranty and even render
your tester useless! By proceeding, you acknowledge the risks associated with flashing
a custom firmware and accept you are 100% on your own. **You have been warned!**

Before flashing, keep a known-good copy of the bundled stock image
`APP_LCR-P1-EN_V1.2.0_261111.bin` somewhere safe and read
[docs/recovery.md](docs/recovery.md).

## Quick start

Prefer a graphical flasher? The repository includes a small Tkinter utility:
`python3 tools/flasher_gui.py` on Linux, or `py tools\flasher_gui.py` on
Windows (also available as `tools/openlcr.py gui`). See the
[Flasher GUI](tools/README.md#flasher-gui) section for details. Standalone
Linux and Windows flasher executables are also published with tagged releases.

<p align="center">
  <img src="docs/images/flasher-gui.png" alt="OpenLCR Flasher GUI showing validated firmware, selected CH341 port and confirmed flashing" width="520">
</p>
<p align="center"><sub><em>OpenLCR Flasher: local image validation, CH341 port selection and confirmed flashing.</em></sub></p>

### Option A — Flash a prebuilt release (no compiler needed)

Ready-to-flash builds are available on the
[GitHub Releases page](https://github.com/lefterisgar/openlcr-p1/releases/latest).
Download the raw firmware image `openlcr.bin` from the latest release. You
only need:

- a Linux or Windows PC with Python 3.11+
- a **data-capable** USB cable
- the repository’s flashing tool (`tools/openlcr.py`), or the packaged
  `openlcr-tools-vX.Y.Z.zip` when included in the release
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

- Below `OpenLCR vX.Y.Z` on the boot splash, the status line shows
  `Keep sockets open`, then `Calibrating...`, then `Done` or `Failed`.
- Let the open-socket check finish to save a fresh calibration.
- Reflashing erases the persistence page and reruns calibration on first boot.
- To recalibrate later, use **Tools → Settings → Restore defaults** and confirm; this
  erases the persistence page, resets settings and restarts calibration.
- Settings and calibration live in the same flash record; every reflash erases
  them again.

### Option B — Build from source

Building requires Linux or Windows, Python 3.11+, Clang and `ld.lld` for
`thumbv6m-none-eabi` (LLVM 23 is the CI baseline; newer releases also build,
or set `OPENLCR_CLANG` / `OPENLCR_LLD`). Flashing a prebuilt image does not
need the compiler. See the [Windows notes](#windows) for Windows-specific
setup.

```bash
git clone https://github.com/lefterisgar/openlcr-p1.git
cd openlcr-p1
make test          # host logic, PC-link, build and carrier tests
make build         # produces artifacts/openlcr.bin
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
- The GUI is also available on Windows as `py tools\flasher_gui.py` (or the
  standalone release executable when attached to a release).
- `make` is usually unavailable. Use:

  ```powershell
  py tools\openlcr.py build
  py -B -m unittest discover -s tests -v
  ```

- To build on Windows, install LLVM. The builder checks `PATH` and
  `C:\Program Files\LLVM\bin`, or set `OPENLCR_CLANG` and `OPENLCR_LLD` to the
  full `clang.exe` and `ld.lld.exe` paths.
- Different LLVM versions can produce different images. Use the same toolchain
  and pinned build date as a release when byte-identical output is required.

## Using the tester

The two main buttons are **TEST** and **MODE/ZENER**. The side switch selects
component mode (low) or IR mode (high).

| Task | What to do |
| --- | --- |
| Measure a component | Insert it in a socket and short-press **TEST**. |
| Zener Diode mode | In idle, short-press **MODE/ZENER** to toggle Zener mode, then press **TEST** to measure `Vz`. |
| Open Tools | Hold **MODE/ZENER** for about 1 second while idle. |
| Move in menus | **ZENER/MODE** selects the next item; hold it to scroll. **TEST** = OK / open / toggle. |
| Back / exit | **Long TEST** goes up one level: manual functions reopen **Tools → Measurements** with the function selected, IR Info/History return to the waveform, and menus move to their parent page; the Tools list returns home. On component home, Zener, or the IR waveform it powers off. |
| Manual modes | **Tools → Measurements** opens Continuity, Live R, Potentiometer, DHT, or 1-Wire. **TEST** toggles Hold/Resume; **long TEST** stops the function and returns to Measurements with it selected; **long MODE/ZENER** opens Tools and stops it. |
| IR mode | Flip the side switch to IR. Short **MODE/ZENER** cycles waveform → IR Info → IR History. Short **TEST** on IR History clears history. |

Tools includes **Measurements**, **PC Mode**, **Diagnostics**, **Settings**
(`Threshold`, `Buzzer`, `Auto-off`, `Restore defaults`), and **About**. Restore defaults erases
the persistence page (settings and calibration) and restarts first-boot
calibration.

## PC Mode (optional USB companion link)

PC Mode is never automatic and standalone serial is silent. Enter it from
**Tools → PC Mode** on the tester:

1. Open **Tools** (hold **ZENER/MODE**), move to **PC Mode**, and press **TEST**.
   The LCD shows the framed `PC Mode` screen.
2. Connect with [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion)
   or another host implementing [PC-link v2](docs/protocols/usb-companion.md) at
   **115200 8N1**, start with `HELLO`, and verify the `OLCR` magic.
3. The host can request component/Zener acquisitions, manual/DHT/Pot/1-Wire
   values, IR snapshots/history, diagnostics (including read-only calibration state),
   settings read/write and bounded raw diagnostic engine chunks.
4. Leave PC Mode with `SESSION_END`, or hold **TEST** for about 1.5 seconds.
   Either path returns to the Tools menu with **PC Mode** selected instead of
   powering off.

While PC Mode is active, normal standalone button handling, LCD updates, beeps,
auto-off and low-battery supervision are paused, and USART1 is enabled only for
the session. Hosts use one request in flight; component/Zener acquisition
commands are synchronous and can take seconds, so follow the timeout and
no-blind-retry rules in the [protocol guide](docs/protocols/usb-companion.md).
The desktop host lives in the separate
[OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion)
repository.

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
| `firmware/c/` | C11 firmware sources (`board/`, `measure/`, `storage/`, `ui/`, `ir/`, `pc/`, `system/`) and linker script. |
| `firmware/README.md` | Firmware developer guide: layout, configuration, runtime and safety rules. |
| `tools/` | Unified CLI, flasher GUI, build helper, validation/transfer modules, optional PC Mode hardware test and release-note renderer; see [tools/README.md](tools/README.md). |
| `docs/` | Firmware, hardware, protocol, recovery and release documentation; see the [documentation index](docs/README.md). |
| `tests/` | Host logic, PC-link, build reproducibility, updater, carrier, GUI, release-note rendering and docs tests. |
| `Makefile` | Shortcuts: `build`, `test`, `clean`. |
| `artifacts/` | Generated build output (git-ignored). |
| `APP_LCR-P1-EN_V1.2.0_261111.bin` | Official FNIRSI stock v1.2.0 image used as carrier baseline and recovery image. |

## Development and documentation

See [docs/development.md](docs/development.md) for the change loop, build
constraints, release steps, and commit guidelines.

- [Documentation index](docs/README.md) — all guides by topic
- [Recovery and calibration safety](docs/recovery.md) — flashing, first boot, stock restore
- [Firmware developer guide](firmware/README.md) — architecture, configuration and runtime
- [Tooling guide](tools/README.md) — CLI reference and troubleshooting
- [PC-link protocol](docs/protocols/usb-companion.md) — binary wire contract
- [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) — reference desktop host for PC-link v2

## Stock firmware sample and license

`APP_LCR-P1-EN_V1.2.0_261111.bin` is the official FNIRSI LCR-P1 v1.2.0 update
image, included unchanged as the carrier baseline and recovery image. It
remains vendor firmware; OpenLCR-P1 itself is available under the
[MIT License](LICENSE).
