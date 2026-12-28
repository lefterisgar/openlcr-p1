# Firmware architecture

OpenLCR-P1 is a C11 replacement for the FNIRSI LCR-P1 stock
application. The active firmware lives in `firmware/c/` and is built as a
freestanding Cortex-M0 image linked at `0x08001800` with no libc/libgcc.

## Memory layout

Single standard profile (`lcrp1.ld`):

| Range | Size | Use |
| --- | ---: | --- |
| `0x08000000–0x08001800` | 6 KiB | Bootloader / pre-application space (not part of the update image). |
| `0x08001800–0x0800FE00` | 58,880 B | Application code, vectors, strings and assets. |
| `0x0800FE00–0x08010000` | 512 B | OpenLCR persistence page: one 48-byte calibration/settings record at `+0x00`, rest erased (`0xFF`). |

Writable statics must be zero-initialized (`.bss` only); the linker asserts
that `.data` is empty because the raw binary has no separate RAM load segment.
`tools/builder.py` enforces `BASE + len(image) <= 0x0800FE00`.

## Module layout

| Path | Responsibility |
| --- | --- |
| `include/config.h` | Version components and derived version string, `__DATE__`-based build date, compile-time feature switches (`PC_LINK`, `SERIAL_DIAG`) and factory defaults. |
| `include/board/`, `src/board/` | N32G032 register map/board clocks, power, inputs, ADC, probe, timing and ST7735 LCD. |
| `include/measure/`, `src/measure/` | Stock-order measurement/classification, calibration, inductance tables, manual modes, DHT11/DHT22 and Dallas 1-Wire. |
| `include/storage/`, `src/storage/` | Settings validation and final-page flash persistence. |
| `include/ui/`, `src/ui/` | Centralized English `STR_*` macros (`ui_strings.h`), ASCII text helpers, UI assets/fonts, renderers and Tools menu. |
| `include/ir/`, `src/ir/` | PC14 IR switch, IR capture, multi-protocol decode, NEC decoder and IR Info screens. |
| `include/pc/`, `src/pc/` | Bounded PC-link frame codec/parser and PC Mode v2 command handlers. |
| `include/system/`, `src/system/` | Vector table/reset startup, freestanding ABI helpers and integer math. |
| `src/main.c` | Boot sequence, calibration gate, 5 ms tick loop, battery/auto-off, state machine and routing. |

Headers are included by basename across the domain folders;
`tools/builder.py` adds every include directory and discovers sources
recursively sorted by basename to keep link order deterministic. See
[firmware/README.md](../../firmware/README.md) for firmware details and
[tools/README.md](../../tools/README.md) for the build/flash workflow.

## Boot and main loop

1. Reset initializes MSP (`0x200018C8`), clocks and board peripherals, then
   loads settings and the calibration record read-only.
2. If no valid calibration record exists, the open-socket calibration wizard
   runs (PB3 bracketed, validation with defaults fallback).
3. The main loop runs on a 5 ms TIM6 tick with 20 ms debounced inputs,
   battery supervision (two consecutive low samples, then the 5 s low-battery
   countdown), configurable auto-off (30s / 60s / 120s / 300s / Off, applied
   in every mode and reset while TEST or MODE is held) and a state machine
   for idle, measurement, Zener measurement and dispatch.
4. Manual modes and the Tools menu are serviced cooperatively so TEST and
   MODE remain responsive; TEST is ignored while a measurement is busy and
   stages complete normally (stock has no mid-measurement cancellation path).
   Automatic scans use the fast probe discharge; calibration keeps the full
   500-sample external-voltage probe check to reject voltage on open sockets.
   External battery voltage reading is not implemented.
5. **PC Mode** is entered explicitly from Tools and runs a dedicated branch of
   the 5 ms loop instead of the standalone state machine. It stops manual/IR/
   Zener activity, draws the framed `PC Mode` screen, configures USART1,
   PA9/PA10 and the IRQ28 RX ring, services PC-link frames, suppresses LCD
   drawing and result/IR/manual beeps, ignores buttons except long TEST while
   normal press feedback follows the Buzzer setting, pauses auto-off and
   completely skips low-battery supervision. `SESSION_END` or long TEST returns
   to the Tools menu (PC Mode row selected) and shuts USART1/RX IRQ down again.

## Measurement dispatch

Classification and result presentation are separate steps:

- `measure_dispatch_acquire()` runs the remaining acquisition and
  post-processing (single-pair inductance timing, diode Ir/capacitance,
  MOSFET/IGBT gate timing, capacitor ESR/Vloss, BJT compensation) and stores a
  compact `dispatch_kind` plus the small diode `dispatch_arg0/1` results in
  `g_measure`.
- `measure_dispatch_render()` switches only on `dispatch_kind` and draws the
  matching LCD screen. It performs no acquisition and can be skipped entirely.
- `state_dispatch()` calls acquire then render for standalone operation. PC
  Mode calls only `measure_dispatch_acquire()` and latches the same state into
  a compact wire packet, so PC and LCD results cannot diverge. PC-link calls
  direct application hooks (`pc_link_app_function_start/stop/get_function`)
  with synchronous acquisition rather than a callback table. Blocking
  component/Zener acquisition has no cancel or progress state, and the
  latched result persists across function changes and PC Mode re-entry until a
  new acquisition starts or reboot. The PC-link contract is in
  [usb-companion.md](../protocols/usb-companion.md).

The split keeps the shared acquisition decision in one place for both the
standalone renderer and the compact PC-link result serializer.

## Persistence

The final page `0x0800FE00` is erased as a unit and one 48-byte record is
rewritten and verified:

- **Header** at `0x00`: magic `0x4F4C4350`, version `4`, payload length `32`.
- **Calibration** at `0x0C`: 16-byte payload (ADC scale at `+12` and three
  timed-path bytes). Validation rejects implausible values; first-boot
  failure falls back to defaults.
- **Settings** at `0x1C`: 8-byte payload `{buzzer_on, auto_off_code,
  continuity_code, 0, 0, 0, 0, 0}`. Manual functions are transient and not
  stored.
- **Reserved** at `0x24`: eight zero bytes.
- **CRC-8** at `0x2C`: computed over the first 44 bytes; bytes `0x2D..0x2F`
  reserved zero.

The USB updater carrier writes `0xFF` to the final page, so it is erased on
each reflash and calibration runs once on first boot.

## Input and UI model

- **PC13 TEST**, **PF7 MODE/ZENER**, **PC14** transistor/IR switch.
- In component mode (PC14 low), short MODE toggles Zener mode; in IR mode
  (PC14 high), short MODE cycles waveform/IR Info/IR History and Zener is never
  enabled. Short TEST on IR History resets IR info/history memory and the last
  decoded frame.
- Long MODE in idle or during a manual function opens Tools. Tools,
  Measurements and Settings use TEST short = OK/edit/open, ZENER short = next,
  long ZENER = continuous next while held; long TEST goes up one level
  (submenus/detail pages to Tools, Confirm reset to Settings, Tools list to
  home). The top-level Tools list fits on one screen: Measurements (transient manual
  functions Continuity, Live R, Potentiometer, DHT, 1-Wire), PC Mode, Diagnostics,
  Settings (Threshold, Buzzer, Auto-off, Restore defaults) and About. Restore
  defaults erases the persistence page, resets settings and re-enters
  first-boot calibration. Short MODE/ZENER toggles the Info page only for
  Potentiometer, DHT and 1-Wire; Continuity/Live R ignore it. Short MODE/ZENER never
  enters Zener mode while a manual function is active. Long TEST on any
  manual function (main or Info page) stops it and reopens Tools ->
  Measurements with that function selected; long TEST in IR Info/History
  returns to the waveform. Long TEST powers off only on top-level screens:
  component home, Zener and IR waveform. Selecting a manual-function entry
  while PC14 is high exits straight to IR rather than flashing it first.
  Leaving Tools returns to normal Auto measurement without any persisted
  On/Off state.
- In PC Mode all buttons except long TEST are ignored, while normal
  button-press feedback still follows the Buzzer setting; long TEST exits back
  to the Tools menu (PC Mode selected) instead of powering off. The physical
  PC14 switch is not used to choose functions in PC Mode and is only reported
  by diagnostics.
- Result, manual and menu screens use the shared centered title + divider
  header. Normal-screen clears skip the divider row so it stays untouched
  across transitions; only splash, PC Mode and low-power screens fully clear
  and reset the divider state. Result titles use
  component nouns (`Capacitor`, `Resistor`, `Dual Resistors`, `N-channel
  MOSFET`); quantity labels remain Capacitance/Resistance/Inductance.

## Build-time configuration

`firmware/c/include/config.h` centralizes `OPENLCR_VERSION_MAJOR`,
`OPENLCR_VERSION_MINOR`, `OPENLCR_VERSION_PATCH` (the version string and
`HELLO` bytes derive from them), `OPENLCR_BUILD_DATE`, compile-time switches
(`OPENLCR_FEATURE_PC_LINK` default-on and
`OPENLCR_FEATURE_SERIAL_DIAG` off), measurement compile-time
parameters (`OPENLCR_ZENER_SAMPLES`, `OPENLCR_MANUAL_AVG_CYCLES`) and factory
defaults including `OPENLCR_DEFAULT_BUZZER_ON`. The UI is English-only:
translatable UI labels are `STR_*` literal macros centralized in
`firmware/c/include/ui/ui_strings.h` (unit symbols remain near formatting
code), measured/drawn as single-byte characters by `ui_text.c`/`lcd.c` with a
compact 76-glyph font subset (75 ASCII glyphs plus the internal Ω resistance
unit) and 95-byte ASCII index map. There is no runtime string table, UTF-8
decoder or language-selection build switch.

## USART1 and PC-link transport

USART1 (PA9 TX, PA10 RX at 115200 8N1 through the CH341 bridge) is normally
inactive: boot leaves PA9/PA10 as inputs, keeps the USART1 APB2 clock off and
does not enable the USART unless `OPENLCR_FEATURE_SERIAL_DIAG` is explicitly
compiled in. Entering PC Mode enables the USART1 clock, re-applies the
AF4/pull-up pin mux, configures USART1 with `UE | TE | RE | RXNEIE`, enables
the IRQ28 RX interrupt (`USART1/2`) and resets a 128-byte RX ring buffer; this
absorbs normal 115200-baud bursts while the 5 ms main loop is busy. The ring is
not a pipeline queue: overflow silently drops bytes, and hosts must keep one
request in flight. Exiting PC Mode waits for TX complete, disables USART1 and
IRQ28, restores PA9/PA10 to inputs and gates the USART1 APB2 clock off again.
The bounded frame codec, CRC-8/ATM parser and v2 command handlers live under
`src/pc/`; the wire contract is
[usb-companion.md](../protocols/usb-companion.md). The reference host
implementation is
[OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion).

See [firmware/README.md](../../firmware/README.md) for build commands, runtime
details and safety boundaries, and [roadmap.md](../project/roadmap.md) for deferred work.
