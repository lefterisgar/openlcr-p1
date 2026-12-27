# Flashing, Recovery and Calibration Safety

This guide is for someone flashing an OpenLCR image (or restoring the stock
FNIRSI firmware) for the first time. It explains the safe sequence, what the
tester does after flashing, and what to do if something goes wrong.

> **Before you start:** keep the bundled stock image
> `APP_LCR-P1-EN_V1.2.0_261111.bin` (or your own known-good backup) somewhere
> safe. Only flash a tester you are prepared to recover. The updater protocol
> has no host read-back and no verified firmware CRC exchange, so an accepted
> acknowledgement does not prove the flash contents independently.

## 1. What you need

- The FNIRSI LCR-P1 tester and a **data-capable** USB cable (not a charge-only
  cable).
- Linux or Windows with Python 3.11+. On Windows, read the
  [Windows notes](../README.md#windows): the port is `COMn` and the Linux
  permission steps below do not apply.
- Permission to open the USB serial port. On common Linux distributions add
  your user to the `dialout` group, then log out and back in:

  ```bash
  sudo usermod -aG dialout "$USER"
  ```

- Build the firmware first if you are not using an existing image:

  ```bash
  make build
  # output: artifacts/openlcr.bin
  ```

## 2. Put the tester into upgrade mode

The stock bootloader is entered before the application starts:

1. Power the tester off and disconnect USB.
2. Hold the **ZENER/MODE** button.
3. Press **TEST** while holding **ZENER/MODE**, then connect USB.
4. Release the buttons once the device is connected. The CH341 USB bridge
   should enumerate as `/dev/ttyUSB0` (or another `/dev/ttyUSB*`).

Check what Linux sees:

```bash
python3 tools/openlcr.py ports
lsusb | grep -i 1a86
```

The bridge is a generic CH341 (`1a86:7523`). It cannot tell us the attached
model, so **confirm the port and the connected tester yourself** before
flashing. If you have several USB serial devices, always pass the explicit
port with `--port`.

## 3. Flash OpenLCR

Always inspect and dry-run first. Neither command opens the serial port or
changes the tester. The optional GUI (`python3 tools/flasher_gui.py` or
`tools/openlcr.py gui`) performs the same validation and requires the same
explicit port selection and confirmation; the manual steps below remain the
reference sequence.

```bash
python3 tools/openlcr.py inspect artifacts/openlcr.bin
python3 tools/openlcr.py flash artifacts/openlcr.bin --dry-run
```

Then perform the real transfer only on a confirmed test device:

```bash
python3 tools/openlcr.py flash artifacts/openlcr.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

What happens:

- The tool checks the image layout/vectors, builds the stock-format update
  carrier in memory and erases the final persistence page in that carrier.
- It sends the stock start command, waits, reopens the port and sends all 116
  blocks of 512 bytes with progress output.
- It waits for the bootloader acknowledgement. The stock updater's ACK rule is
  deliberately narrow (`55 03` in reply bytes 1–2); it is not a firmware
  checksum.
- **Do not disconnect USB once the transfer starts.** Wait for the completion
  message and the tester restart.

## 4. First boot: open-socket calibration

Every flash erases the final persistence page (`0x0800FE00–0x08010000`), which
holds both calibration and settings. On first boot OpenLCR runs its
open-socket calibration flow:

1. Keep **all sockets empty** and press nothing for a few seconds. The screen
   shows `Calibration page`, `Remove all parts`, `Keep sockets open`.
2. The device checks for three consecutive open-socket readings, then runs the
   open-socket calibration and shows `Calibrated` / `Saved` on success.
3. If you want to defer calibration, short-press **ZENER/MODE** while the
   prompt is showing (`MODE: Skip`). On a fresh device this saves safe default
   calibration values so the prompt does not return on every boot.
4. To recalibrate later, open **Tools -> Calibration** and press **TEST** to
   recalculate. Recalibrating with a previously valid record keeps the old
   calibration if the new measurement fails.

Calibration and settings are stored together in one 48-byte CRC-8 protected
record on the final flash page. The stock record at `0x0800FFD0` is not read
by OpenLCR; stock shows its own calibration prompt after a whole-image update
because the final page is erased.

## 5. Restore stock firmware

The bundled `APP_LCR-P1-EN_V1.2.0_261111.bin` is the unmodified FNIRSI v1.2.0
update image. Put the tester back into upgrade mode (section 2), then flash it
with the same explicit-port confirmation:

```bash
python3 tools/openlcr.py flash APP_LCR-P1-EN_V1.2.0_261111.bin \
    --port /dev/ttyUSB0 --confirm-test-device
```

The stock image is hash/length pinned for recovery. Stock will show its own
first-boot setup/calibration wizard after the final page is erased. Verify
stock startup and a known component before assuming recovery is complete.

## 6. If something goes wrong

- **No `/dev/ttyUSB*` device:** check the cable is a data cable, the tester is
  in upgrade mode, the CH341 driver is loaded, and try another USB port/hub.
- **Permission denied:** check `dialout` group membership (`id`) and log out
  and in again; close other serial programs.
- **Several CH341 candidates:** pass the exact `/dev/ttyUSB*` path with
  `--port`; do not guess.
- **Port busy:** close serial monitors, IDE terminals and any other flashing
  tool.
- **Transfer interrupted or failed:** stop, keep the tester connected and
  note the exact message/block. Do **not** automatically retry in a loop or
  repeatedly power-cycle. Inspect the tester, verify the port, and retry only
  when you have confirmed the device is still in upgrade mode and you have a
  known-good image available.

## 7. Known recovery limitations

- The stock updater has no host read-back or verified CRC exchange; an ACK
  confirms only the vendor reply rule.
- Interrupted-transfer recovery is not automated.
- The stock bootloader lives in `0x08000000–0x08001800`, outside this
  application image; its integrity checks and recovery behavior are not fully
  known.
- Read-protection/option-byte changes and SWD recovery are not part of this
  workflow.
- Calibration does not survive a reflash; the final persistence page is
  intentionally erased by every carrier.

For the low-level updater frame format and static analysis, see
[bootloader protocol](protocols/bootloader.md). For tool command details, see
[the tooling guide](../tools/README.md). For general usage and PC Mode, see
the [project README](../README.md).
