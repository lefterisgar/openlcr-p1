# Input, Power, Backlight, and Display Orientation (Static Analysis)

All findings below are **static evidence** extracted from the stock image
`APP_LCR-P1-EN_V1.2.0_261111.bin`. None replace physical hardware verification
on the actual board.

---

## 1. Periodic Tick & Auto-Power-Off (`TIM6`)

- `instrument_main` (`0x0800B8B2–0x0800B8B4`) calls `tim6_periodic_init(0x1388)` (`5000`).
- `tim6_periodic_init` (`0x08002634`) configures `TIM6` (`0x40001000`) with `PSC = 47` (1 MHz at 48 MHz core clock) and `ARR = 5000` (effectively **~5 ms** tick).
- `irq20_tim6_handler` (`0x0800610C–0x08006148`) runs every tick:
  - `u32[0x200006F4]` (`+0x08` from `0x200006EC`): general tick counter (`+1`).
  - `u16[0x200006DC]` (`+0x04` from `0x200006D8`): short tick counter (`+1`).
  - `u32[0x200006F8]` (`+0x0C` from `0x200006EC`): battery-check / low-battery countdown timer (`+1`). Main compares it against `200` (`200 × 5 ms = 1.0 s`) at `0x0800B966` and `0x0800B9AA`.
  - If `(u8[0x2000003A] & 1) == 0` (idle, not busy measuring): calls button debounce `0x08004124`.
  - Calls `0x08002858` (annotated `tim8_sample_service`; still to trace in detail).
  - If `u8[0x200006EC] != 0` (auto-power-off armed): increments `u32[0x200006F0]` (`+0x04` from `0x200006EC`). When it reaches **`0x00002EE0` (12,000 ticks ≈ 60 s)** at `0x0800613A`, sets `u8[0x200006ED] = 1`.

## 2. Button Sampling, Debounce, and Event Codes

- **Raw sample (`0x08004100`)**:
  - Bit 0 (mask `1`): active-low **PC13** (`GPIOC->PID` bit 13).
  - Bit 1 (mask `2`): active-low **PF7** (`GPIOF->PID` bit 7).
- **Debounce (`0x08004124`)**:
  - Increments 5 halfword counters at `0x200007EC–0x200007F4`.
  - Requires `>= 4` consecutive identical samples (`4 × 5 ms = 20 ms`) at `0x0800415A` to update the debounced byte `u8[0x200007FB]`.
- **Event state machine (`0x080052B8`)**:
  - Loops `r4 = 0..3`, computing `mask = 1 << r4`.
  - Uses long-press threshold `>= 200` ticks (`200 × 5 ms = 1.0 s`) at `0x0800532A` / `0x08005338`.
  - Event formula (`0x08005360–0x08005368`): **`event = 10 × (mask + 2) + code`** (masked to `u8`).

| Mask | Pin | Short release (`code=3`) | Combo (`code=5`) | Long press ≥1 s (`code=7`) | Long release (`code=8`) |
| ---: | --- | ---: | ---: | ---: | ---: |
| 1 | `PC13` (TEST) | **33** (`0x21`) | 35 | **37** (`0x25`) | **38** (`0x26`) |
| 2 | `PF7` (Zener/mode) | **43** (`0x2B`) | 45 | **47** (`0x2F`) | **48** (`0x30`) |

> **Observed static quirk**: `0x0800530C` checks `newly_pressed == 6` (`0b110`, bits 1 and 2) and `0x08005350–0x08005354` tests `(debounced & 6) == 0`, even though `0x08004100` only ever populates bits 0 and 1 (`mask = 1` and `2`). This looks like leftover code from a 3-button layout; confirm only if another input writer is found.

### Transistor/IR mode switch (`PC14`) — static discovery after v4

`configure_board_inputs` (`0x08005234`) configures **PC14** (`GPIOC`, mask
`0x4000`) with the same input/pull-up configuration as PC13 and PF7
(`0x08005250–0x08005290`). Main reads PC14 via `gpio_read_mask(GPIOC, 0x4000)`:

- At startup (`0x0800B8FE–0x0800B93E`): PC14 high sets EXTI mask bit 11
  (`0x40010400+0`, for PA11/IR capture) and sets bit 2 of
  `u8[0x20000802]` (`|= 4`); PC14 low clears EXTI mask bit 11 and
  clears bit 2 (`&= ~4`).
- In the main loop (`0x0800BABC–0x0800BB30`) the same read gates the mode:
  with `u8[0x20000802] & 4` set, the IR substate is initialized/drawn via
  `draw_identification_status` (`Infrared Decoding` at `0x0800C1CC` status 3)
  and `decode_ir_pulses` (`0x08004848`) runs; with PC14 low, the normal
  component/transistor measurement flow remains active.
- `0x0800B8E4–0x0800B8F2` also arms auto-power-off at startup; PC14 reads
  are part of the same main state loop as the PF7/Zener-mode toggle.

OpenLCR configures PC14 as a pull-up input, displays the selected
transistor/IR mode and routes input handling accordingly. Stock waveform
rendering (`0x0800D494` bitmap graphics), IR Info/history pages and the
multi-protocol decoder are implemented in the IR modules.

### IR capture/decode port (`0x08004978`, `0x08003C4C`, `0x08008280`, `0x08004848`)

- **Init:** `0x08004978` enables AFIO+GPIOA APB2 clocks and TIM4 APB1 clock,
  configures PA11 input with pull-up, selects port A for EXTI11 via SYSCFG
  EXTICR, enables EXTI11 rising+falling edges, configures TIM4 at a 1 MHz tick
  (`PSC=47` at 48 MHz, `ARR=15000` -> 15 ms timeout), enables NVIC IRQ8
  priority 2 and IRQ17 priority 3, and arms `u8[0x20000802]` bit0/count=0.
  OpenLCR keeps equivalent private flags/count/intervals state and only
  enables EXTI11 IMR while PC14 selects IR mode.
- **EXTI11 IRQ8 (`0x08003C4C`):** checks EXTI pending, clears line 11, stops
  TIM4, loads TIM4 CNT into `intervals[count]`, increments count, clears CNT,
  and restarts TIM4; at count==68 it leaves TIM4 stopped and clears active
  bit0.
- **TIM4 IRQ17 (`0x08008280`):** on update flag while UIE is set, clears SR
  bit0, stops TIM4 and clears active bit0 for a >15 ms gap timeout.
- **Decoder (`0x08004848`):** after count>=68, marks busy, validates lead
  `i1` in `[4000,5000]` or `i1>=8000` with `i2` in `[4000,5000]`, validates
  each burst in `[410,710]` and data space `[410,710]` (0) or `[1530,1830]`
  (1), and decodes 4 bytes LSB-first from intervals[3..66] (interval67 is the
  trailing stop burst). On failure it clears count and re-arms; on success it
  stores four bytes at `+128+14..17`, re-arms, updates AOT timer bytes and
  calls `0x0800D494`.
- **Current status:** PC14 switch polarity, mode switching, waveform/Info
  screens and multi-protocol IR decoding (including NEC and RC6) are
  implemented in the IR firmware modules.

## 3. Main Loop Event Handling (`0x0800B958–0x0800BAA0`)

- **Event `33` (`0x21`, PC13 short release)**: at `0x0800BA36`, starts a measurement cycle (sets `u8[0x2000003A] = 1`, resets idle counter `u32[0x200006F0] = 0`, clears `u8[0x200006ED] = 0`, sets state `u8[0x20000000] = 1`).
- **Event `43` (`0x2B`, PF7 short release)**: at `0x0800BA68`, toggles bit 0 of `u8[0x200006D8]` and drives **`PF6` (`GPIOF` mask `0x40`)** low/high (Zener boost enable path).
- **Event `37` (`0x25`, PC13 long press)**: at `0x0800B9E2`, runs power-off:
  1. Calls `0x08005444(0)` (`lcd_fill_screen(0x0000)` over 16-bit SPI1 — clears screen black).
  2. Calls `backlight_pwm_set(0)` (`0x08005414`) to set `TIM8` compare to `0`.
  3. Resets **`PF6`** (`GPIOF`, mask `0x40`) low.
  4. Loops calling `pop_input_event` (`0x080051E0`) waiting for **event `38`** (PC13 long release).
  5. On `38`, calls `gpio_reset_bits(GPIOA, 0x0100)` (`PA8` low) and waits **500 ms** (`255 + 245`), repeating until power drops.

The power-off path blanks the display, drives backlight and Zener boost off,
waits for the power-off event and releases the `PA8` latch. Early bring-up
images validated the latch and backlight polarity.

## 4. Power Control GPIO Init (`0x080081E4`)

`init_power_control_gpio` configures:
- **`PA8`** (`GPIOA`, mask `0x0100`): push-pull output, immediately driven **high** (`gpio_set_bits`).
- **`PB3`** (`GPIOB`, mask `0x0008`): push-pull output (same config struct values: mode `1`, speed/type `0`, pupd `0`, output rate `1`). Not driven high or low inside `0x080081E4`. External circuit role remains unknown.

## 5. Backlight PWM (`0x08005384`, `0x08005414`, `0x08008434`)

- `init_lcd` (`0x080057EE`) calls `backlight_pwm_init(0x0A8C)` (`2700`).
- `backlight_pwm_init` enables `TIM8` (`0x40013400`, RCC bit 13):
  - `PSC = (sysclk / 1_000_000) - 1 = 47` (1 MHz timer tick at 48 MHz core clock).
  - `ARR = (1_000_000 / 2700) - 1 = 369` (stored at `[sp+4]` -> `TIM8+0x2C` in `0x0800846A–0x0800846C`).
  - `OCMode = 0x60` (PWM1), output enabled on channel 2 (`TIM8+0x38` = `CCDAT2`).
- `backlight_pwm_set(level)` clamps `level <= 10` and writes **`min(level, 10) × 270`** to `TIM8+0x38`.
- **Static quirk**: With `ARR = 369` (period `370` counts) and step `270`:
  - `level = 0` → `0 / 370` = **0%**
  - `level = 1` → `270 / 370` ≈ **73%**
  - `level = 2..10` → `540..2700 ≥ 370` = **100% (saturated)**
  Needs hardware/oscilloscope confirmation on a spare unit before relying on multi-step brightness.

## 6. LCD Orientation & Offset Table (`0x08005574`)

All four orientations configure `128 × 128` logical dimensions, column cmd `0x2A`, row cmd `0x2B`, write cmd `0x2C`, and send `0x36` (`MADCTL`) = `r1 >> 8`:

| Orientation | Width × Height | X offset (`[0x200008AC]`) | Y offset (`[0x200008AD]`) | `MADCTL` (`0x36`) |
| ---: | --- | ---: | ---: | --- |
| 0 | 128 × 128 | 2 | 1 | `0x08` |
| 1 | 128 × 128 | 1 | 2 | `0x68` |
| 2 | 128 × 128 | 2 | 3 | `0xC8` |
| 3 | 128 × 128 | 3 | 2 | `0xA8` |

`init_lcd` (`0x08005A20`) selects orientation **`1`** with `MADCTL = 0x68` and `clear_window = {1, 128, 2, 129}`, matching stock orientation 1 byte-for-byte.


## 7. Stock LCD Init Timing & Boot Backlight Flicker

Static evidence from stock `init_lcd` (`0x080057E0-0x08005A44`):

1. `setup_display_spi_pins` + `init_display_spi1` configure the LCD bus.
2. `init_display_control_pins` (`0x080054E8`) configures PB5/PB6/PB4 as GPIO
   outputs and PB9 as AF5 (`TIM8_CH2`), then leaves PB9 under timer control.
3. `backlight_pwm_init` (`0x08005384`) immediately calls `backlight_pwm_set(0)`
   (`0x08005414`), so the backlight is **off during all reset, register setup
   and GRAM clearing**.
4. Reset timing: RST high 1 ms, low 10 ms, high 120 ms, then another 120 ms;
   `SLEEPOUT (0x11)` and 120 ms wait.
5. Register sequence includes `MADCTL 0x08` (`0x36 0x08`), gamma, `0x3A 0x05`,
   `DISPON (0x29)`, then `lcd_set_orientation(1)` (`0x08005574`) writes
   `MADCTL 0x68` and sets the X+1/Y+2 window offsets.
6. Full-screen black clear via `sub_08005740` (`fill_rect(0,0,128,128,0)`),
   then a **200 ms settle delay**, and only then `backlight_pwm_set(10)` turns
   the backlight on (`0x08005A40`).

OpenLCR explicitly blanks PB9 before LCD setup and keeps it off through reset,
display initialization and GRAM clearing. This avoids leaving the backlight lit
on a warm boot after flashing, when residual GRAM contents and reset/clear
transients could otherwise be visible as a boot flicker.

OpenLCR handles this in clean C:

- `lcr_init` enables the GPIOB clock and calls `lcr_lcd_backlight(false)` as its
  very first action (after setting the pad latch low before switching mode to
  output), so PB9 is dark throughout board and display init.
- `lcr_lcd_init` matches stock reset/init timing (1/10/120+120 ms, 120 ms
  sleep-out, same setup order with `MADCTL 0x08` then `0x29` then `MADCTL
  0x68`), clears GRAM black and waits 200 ms with the backlight still off.
- `lcr_lcd_backlight` writes the BSRR/BRR latch before changing MODER to avoid
  a mode-switch glitch.
- `main` draws the startup logo/version into cleared black GRAM while the
  backlight is off, then turns PB9 on once the splash is complete and holds it
  for the 1 s stock startup delay; the subsequent idle clear goes to black as
  before.

---


## 8. OpenLCR runtime behavior

- **PB3 / relay:** PB3 is the likely measurement relay/frontend control. It is
  driven low/config-output at the top of `lcr_init()` before timers/LCD, raised
  for active measurement cycles and released on Hold/menu/mode change,
  low-battery and power-off. Manual modes raise it once while active so the
  coil does not click on every scan.
- **Relay/boot click:** a bootloader click before the application may still
  occur; the firmware releases PB3 as early as possible.
- **Measurement input:** TEST is ignored while an automatic or Zener
  measurement is busy; stages complete and release the frontend normally,
  matching stock (there is no mid-measurement cancellation path). Every
  debounced button press beeps when the Buzzer setting is on, as does each
  continuous menu-scroll repeat. In manual modes TEST toggles Hold/Resume;
  short ZENER never activates Zener mode (Potentiometer, DHT and 1-Wire
  use it to toggle their Info page; Continuity/Live R ignore it), and leaving
  via long MODE/Tools or the IR switch stops the function. Long TEST is the
  Back button: manual functions reopen Tools -> Measurements with the
  function selected, IR Info/History return to the waveform, menus move up
  one level, and the Tools list returns home. It powers off only on top-level
  screens: component home, Zener and IR waveform. In PC Mode it exits back to
  Tools with PC Mode selected instead of powering off.
- **PC Mode input:** all buttons except long TEST are ignored; normal
  debounced button-press feedback still follows the Buzzer setting. Long TEST
  exits to the Tools menu with PC Mode selected rather than powering off. The
  physical PC14 IR switch is not used to select functions in PC Mode and is
  only reported by `DIAG_GET` (alongside internal battery estimate, calibration
  record validity, live ADC scale and raw timing bytes).
  Auto-off is paused and low-battery supervision (sampling, countdown and
  power-off) is completely skipped while PC Mode is active.
- **Auto-off protection:** the idle timer resets while TEST or MODE is held,
  including MODE continuous scrolling in the Tools, Measurements and Settings
  lists, so holding buttons in menus never expires auto-off.
- **Menu consistency:** Tools, Measurements and Settings share one style:
  centered title + divider header (shared with result and manual screens),
  row start/spacing (y=22, step 15), selected-row inversion and
  `TEST:OK ZENER:Next` hint; holding MODE/ZENER
  scrolls continuously (short advances one, long TEST moves up one level; all
  levels fit on one screen). Tools ↔ submenus repaint only the title/list
  rows, keeping the divider and footer intact; detail and confirm screens
  clear only title/body rows, leave the divider untouched, and patch just the
  4-cell `Next`/`Back` footer suffix.
  Selecting a manual-function
  entry (Continuity, Live R, Potentiometer, DHT, 1-Wire) while the
  PC14 switch is in IR position exits straight back to IR instead of briefly
  starting it first.
- **Zener Diode UI:** short MODE toggles Zener mode; the dedicated
  `Zener Diode`/`Vz:` screens fully clear and redraw, idle intentionally
  shows the `Vz: --` placeholder + `TEST: Measure` until TEST so active
  PF6/Zener hardware is clear, result replaces it with the measured voltage,
  and reverse-insertion warnings are retained. Normal idle/unknown/measuring
  screens keep the original stock ZIF/pinout layout under the shared header.
- **Manual modes / DHT / 1-Wire:** Continuity, Live-R and Potentiometer run
  one bounded resistance pair per main-loop tick without TEST cancellation.
  Potentiometer, DHT and 1-Wire have a short-MODE Info page; Continuity/Live-R
  ignore MODE short because their main screen already shows
  value/threshold/status. DHT11/DHT22 probes all six 3-pin permutations; an
  external 4.7k–10k DATA pull-up is recommended and frontend current/voltage
  limits remain unverified. Dallas 1-Wire (DS18B20 family) reuses the DHT
  frontend, identifies one device with READ ROM + CRC-8, retains its 48-bit
  serial for LCD/PC reporting, revalidates the ROM each cycle, and runs
  800 ms CONVERT T / READ SCRATCHPAD cycles; 1-Wire uses direct open-drain
  GPIO with core-clock-timed slots and an external 4.7k pull-up is recommended
  for long leads.
- **IR History:** short TEST on the IR History page resets IR info/history
  memory and the cached last waveform; it is not a calibration trigger
  (calibration runs at first boot or after **Restore defaults** erases the
  persistence page).
- **Display:** the bit-banged ST7735 driver asserts PB6 (CS) once during init
  and leaves it low (the display is the only device on those GPIO lines),
  clocks bytes with an unrolled loop and uses single-window writes for lines.
- **Persistence:** standard builds write only the final persistence page
  `0x0800FE00–0x08010000`, holding one 48-byte CRC-8 protected record for
  calibration and settings; the rest of the page stays erased. See
  [recovery.md](../recovery.md).

## 9. USART1 link

- **Pins:** PA9 TX and PA10 RX, both AF4. OpenLCR configures PA10 as an
  alternate-function input with pull-up so an unplugged or idle line does not
  float. USART1 runs at **115200 8N1** with `UE | TE | RE`.
- **Path:** the MCU USART1 pins reach the CH341 USB bridge
  (`1a86:7523`). The bridge is generic, so it cannot identify the tester by
  VID/PID; hosts must select an explicit port and perform the protocol
  handshake.
- **Transport:** the CH341 port can re-enumerate between host runs. Hosts must
  reopen the port and re-handshake rather than assume one open lasts; active
  PC Mode state is preserved on the device.
- **PC Mode transport:** USART1 and its APB2 clock are enabled only when
  entering Tools -> PC Mode. `lcr_uart_init()` enables the clock, re-applies the
  PA9/PA10 AF4/pull-up mux, enables `UE | TE | RE | RXNEIE`, configures IRQ28
  (`USART1/2`, preserving the shared priority word) and clears a 128-byte RX
  ring. RX is interrupt-driven into that ring: the 5 ms main loop is much
  slower than a 115200-baud byte, and a polling loop could lose multi-byte
  frames while manual scans held the loop. Overflow silently drops bytes, so
  the ring is not a pipeline queue; the PC-link host must keep one request in
  flight. On exit the firmware waits for TX
  complete, disables USART1 and IRQ28, clears the ring, restores PA9/PA10 to
  reset inputs and gates the USART1 APB2 clock off. Outside PC Mode incoming
  bytes are therefore ignored with no output.
- **OpenLCR firmware:** `OPENLCR_FEATURE_PC_LINK` is default-on for explicit
  PC Mode; `OPENLCR_FEATURE_SERIAL_DIAG` remains off, so standalone serial is
  silent and boot does not touch PA9/PA10. The reference host is
  [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion);
  [`tools/pc_mode_hw_test.py`](../../tools/pc_mode_hw_test.py) provides an
  optional protocol regression script. Full host rules live in
  [usb-companion.md](../protocols/usb-companion.md).
