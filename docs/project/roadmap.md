# Roadmap

## Implemented baseline

- **Single standard profile:** one OpenLCR firmware image with stock-style
  automatic measurement, Zener Diode mode, transient manual Continuity/Live-R/
  Potentiometer/DHT/1-Wire modes, multi-protocol IR decoding, Tools menu, runtime
  Buzzer/Auto-off/continuity threshold settings and internal low-battery
  supervision (external battery voltage reading is not supported).
- **Persistence:** calibration and settings share one CRC-8-protected record
  on the final flash page `0x0800FE00–0x08010000`; the application window is
  `0x08001800–0x0800FE00`. Every reflash erases the persistence page, so first
  boot runs open-socket calibration.
- **Tooling:** `tools/openlcr.py` unifies building, inspection, carrier
  packaging, port discovery and explicit-port transfers with confirmation. It
  validates OpenLCR image layout/vectors, erases the final persistence page in
  the carrier and does not pin OpenLCR firmware hashes; the stock recovery
  image remains pinned by length and SHA-256.
- **Tests:** host logic, PC-link handler and compact-result serialization,
  build reproducibility, updater framing, packaging, frame codec/parser,
  flasher GUI, release-note rendering and documentation checks run through
  `make test`. The optional PC-mode regression script is
  `tools/pc_mode_hw_test.py`.
- **PC Mode:** explicit **Tools -> PC Mode** screen and dedicated main-loop
  branch. It suppresses LCD and result/IR/manual beeps, ignores buttons except
  long TEST while normal press feedback follows the Buzzer setting, pauses
  auto-off, skips low-battery supervision, reuses component/Zener acquisition
  without rendering, services manual/DHT/Pot/1-Wire and IR state without display
  output, and exits to the Tools menu (PC Mode selected) on `SESSION_END` or
  long TEST. USART1, its PA9/PA10 pin mux and the IRQ28 RX ring are opened
  only while PC Mode is active and shut down on exit.
- **PC-link v2 protocol:** framing remains compact little-endian CRC-8/ATM
  with a 64-byte payload bound, v1-compatible measurement/result/IR behavior
  and bounded raw diagnostic `g_measure` chunks. The v2 major removes
  duplicated metadata: `STATUS_GET` is 7 bytes, `DIAG_GET` is 9 bytes with
  read-only calibration state folded in (separate `CAL_GET` removed; opcode
  `0x05` reserved), settings use three named fields and `SETTINGS_SET` returns
  only `status, stored`, manual function-echo/threshold fields are dropped,
  and `DUAL_DIODE` count matches emitted entries. Baseline capability bits are
  `0..10` and `15` (`0x000087FF`) with `ENGINE_RAW` on bit 10 and additive
  `ONEWIRE` function `8` on bit 15 (with full validated ROM/serial in its
  response). Out-of-range host
  request opcodes `0x70..0xFF` are silently discarded. Blocking
  component/Zener acquisition has no cancel/BUSY path; raw chunks are
  diagnostic and coherent only when no function is mutating engine state. The
  contract is documented in [usb-companion.md](../protocols/usb-companion.md).
- **Companion application:** the host side is implemented separately as
  [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion), a
  desktop application covering Bench, History, Analysis, Live tools, IR lab,
  Device, Wire console and Demo Mode. It is not part of this repository and
  must target the final v2 contract (protocol major 2, capability mask
  `0x000087FF`, 9-byte `DIAG_GET`).
- **Manual-mode performance:** Continuity/Live R use an active-pair fast path
  with periodic full-pair rescans and skip the unused B probe sample on the
  low-resistance branch. UI, logic, board, ADC and LCD modules use `-Oz`;
  timing-sensitive capture drivers stay `-Os`.

## Deferred standalone features

- Forced component-class Test modes (Auto/Resistor/Capacitor/Transistor/Diode
  etc.).
- Semiconductor curve tracer and capacitor discharge graphs.
- Potentiometer linear/log taper auto-recognition (needs mechanical angle or
  controlled-rotation reference).
- Further IR protocols/RC6 modes, 433 MHz support.
- Auto-scan multi-pass averaging.
- Bench accuracy verification with known components, DHT/1-Wire sensors, IR remotes
  and potentiometer fixtures.
- External battery voltage reading is intentionally unsupported (removed after
  safety audit).

## PC companion host application

The PC-side desktop implementation lives in
[OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) and
targets the PC-link v2 contract in
[usb-companion.md](../protocols/usb-companion.md). The firmware remains usable
standalone; PC Mode is optional and explicit.

Reserved protocol growth points stay opt-in/append-only: `RAW_IR`/
`RAW_CAPTURE` chunk regions, device event subscriptions (`0xF0..0xFF`) and any
new capabilities/result kinds. Normal standalone serial carries no protocol and
remains silent.

## Flasher GUI

The lightweight cross-platform flasher GUI is implemented as
`tools/flasher_gui.py` using Tkinter and the shared `tools/flasher.py` /
`tools/openlcr.py` validation, CH341 port and transfer code. It is included in
the tooling bundle and built as standalone Linux/Windows executables on each
project release using the same version and tag; see
[the tooling guide](../../tools/README.md#flasher-gui).

## Recovery and hardware verification gates

- Automated flash read-back, a formal known-reference stock baseline and
  interrupted-transfer behavior remain open verification items.
- Recovery relies on the stock updater workflow; see
  [recovery.md](../recovery.md).
- MCU package/revision, probe resistor values and board-level pin continuity
  require a matching spare or manufacturer evidence.
- Absolute analog measurement accuracy/calibration reference units remain
  hardware-characterization questions.
