# RAM Map, Class Dispatch, Buzzer, and USART1 Diagnostics (Static Analysis)

All findings below are **static evidence** extracted from the stock image
`APP_LCR-P1-EN_V1.2.0_261111.bin`. None replace hardware verification.

---

## 1. Stock USART1 Diagnostic Path (`Check Pin`)

There is **only one** caller of `printf_wrapper` (`0x08008F98`) in the entire
stock v1.2.0 binary: `pin_check_diagnostics` (`0x08002454`).

- Call chain:
  `instrument_main` → `0x0800BC46..0x0800BC78` (6 permutations) →
  `component_scan_pair` (`0x08003730`) →
  `pin_check_diagnostics` (`0x08002454`) →
  `printf_wrapper` (`0x08008F98`) →
  `format_variadic` (`0x08009278`) →
  `usart1_putchar` (`0x0800B2D0`, `USART1` = `0x40013800`).
- No other callers of `0x08008F98`, `0x08009278`, or `0x0800B2D0` exist in the
  decoded listing.
- **OpenLCR default:** the whole stock `pin_check_diagnostics` UART path is
  compiled out via `OPENLCR_FEATURE_SERIAL_DIAG=0` (see
  `firmware/c/include/config.h`) so standalone measurements are not delayed by
  115200-baud writes and normal serial stays silent. The separate explicit
  PC Mode (`OPENLCR_FEATURE_PC_LINK`, default-on) initializes USART1, the
  PA9/PA10 AF4/pull-up mux and the 128-byte IRQ28 RX ring only on PC Mode
  entry and shuts them down on exit. The ring is not a pipeline queue and
  silently drops bytes when full; the PC-link host must keep one request in
  flight. If the stock diagnostic feature is explicitly
  enabled, exact strings emitted per permutation (at 115200 8N1) are:
  1. `0x080025F0`: `'===============Check Pin===============\n'`
  2. `0x08002620`: `'%d, %d, %d\n'` with args
     `(u8[0x20000043] + 1, u8[0x20000042] + 1, u8[0x20000041] + 1)`.
- Therefore, in stock v1.2.0, USART1 TX emits **6 banner + pin-triple pairs per
  measurement cycle** and does **not** emit classified measurement results.

---

## 2. `TIM8` Buzzer / Pulse Scheduler (`0x200008B0`)

`tim8_sample_service` (`0x08002858`, called inside `irq20_tim6_handler` every
5 ms) is a **pulse/beep scheduler**, not an ADC sampler:

- `0x0800277C` configures **`PB8`** (`GPIOB`, mask `0x0100`) as alternate
  function **AF5** (`TIM8_CH1`).
- `0x080027B0` calls `0x080027C4(0x0A8C)` (`2700`), which sets `TIM8`
  (`0x40013400`) to `PSC = 47`, `ARR = 369` (**2.7 kHz** at 48 MHz core clock)
  with channel 1 `OCMode = 0x60` (PWM1), `Pulse = 50` (~13.5% duty), initially
  disabled via `TIM8+0x20` (`CCEN`) bit 0.
  - This confirms why `backlight_pwm_init(0x0A8C)` (`0x08005384`) also uses
    `ARR = 369` on the same shared `TIM8` timer — `0x0A8C` is **2,700 Hz**!
    (The `min(level, 10) × 270` write to `TIM8_CH2` at `+0x38` still saturates
    above level 1–2; see [input-and-power.md](../hardware/input-and-power.md#5-backlight-pwm-0x08005384-0x08005414-0x08008434).)
- Scheduler `0x080028E8(on_ms, off_ms, mode, channel)` writes into `0x200008B0`:
  - `u8[+0x00]`: active channel bitmask
  - `u32[+0x04 + 4*ch]`: elapsed tick counter (multiplied by `5` in `0x08002858` to compare in ms)
  - `u16[+0x0C + 2*ch]`: on duration (ms, minimum clamped to `10`)
  - `u16[+0x10 + 2*ch]`: off duration (ms, max clamped to `5000`)
  - `u8[+0x14 + ch]`: mode (`2` = one-shot, `3` = repeating, `4` = always on)
- When pressing `TEST` (event `33`), `instrument_main` (`0x0800BA56`) calls
  `0x080028E8(50, 0, 2, 0)` — a **50 ms one-shot beep on `PB8`**.

---

## 3. Zener Path (`0x08004790`) & `PF6` Init (`0x080047FC`)

- `0x080047FC` enables `GPIOF` clock (RCC bit 7) and configures **`PF6`**
  (mask `0x40`) as push-pull output (boost enable).
- `zener_sample_and_scale` (`0x08004790`):
  - Exits immediately unless `(u8[0x200006D8] & 1) != 0` (Zener mode, toggled by `PF7` short press event `43`).
  - Sets `u8[0x20000032] = 15` (`0x0F`, Zener class).
  - Reads `adc_average_scaled(channel=2, sample_selector=12, count=u8[0x20000040])`.
  - Multiplies result by `10` (`uxth`, apparent mV units given `33000` upper bound), stores to `u16[0x200006DA]`.
  - Sets bit 1 (`0x02`) of `u8[0x200006D8]`:
    - If `101 <= val <= 999` (`(val - 101) < 0x383`): clears bit 1.
    - Else if `val > 33000` (`0x80E8`) or `val <= 100`: clears `u8[0x20000032] = 0`.
  - Waits `2,000 ms` (`125 << 4`).

---

## 4. Startup Calibration Flow (`0x08003E60`) & `PB3`

### 4.1 What the stock firmware actually does on boot

`instrument_main` (`0x0800B8A8`) initializes hardware, draws the startup
logo/version (`draw_startup`, `0x0800DE84`), waits **1 second**
(`sub_0800A1C8(1)`) and clears the screen black. Immediately afterwards it
calls `startup_calibration_path` (`0x08003E60`):

1. **`load_persistent_record` (`0x080035C0`)** masks interrupts, copies the
   4-byte magic at `0x0800FFD0` to RAM `0x200006E4`, and compares it with
   `0x4B6E4564` (little-endian bytes `64 45 6E 4B`).
   - **Magic valid:** copies the 16-byte payload from `0x0800FFD4` to RAM
     `0x20000894` and sets `u8[0x20000004] = 1`.
   - **Magic missing/invalid:** sets `u8[0x20000004] = 2`.
2. **Valid record path:** `startup_calibration_path` checks
   `u8[0x20000004] & 3 == 1` and returns **immediately** (`0x08003F42`). No
   calibration screen is drawn, no wait occurs, no probes are driven and no
   flash write happens. The whole "calibration load" is the 20-byte read into
   RAM (microseconds). Only payload bytes `+6/+7/+8` are later consumed, by the
   timed-probe capacitance correction (`0x08007FA4`, mirrored in our
   `measure.c`). Payload `+12` (doubled ADC0 value) is written by
   `calibrate_adc_scale` (`0x080041C4`) during calibration but the stock valid
   path does not reload it into the live ADC scale (`u16[0x2000003C]` keeps its
   scatter default `4940 = 0x134C`); payload `+14` is a session "calibration
   just ran" flag cleared at startup (`0x0800B8FA`) and checked after the
   IR-mode interactive path. OpenLCR deliberately restores payload `+12` to
   the live ADC scale so calibration survives power cycles.
3. **Missing/invalid record path** (interactive calibration wizard):
   - `draw_calibration(5/1/4)` (`0x0800CEF8`) shows `Calibration page` at
     `(15,8)`, `Calibration` at `(15,50)`, and
     `Please insert the` / `short connector` at `(15,65)` / `(15,79)`.
   - Loop every 200 ms (`systick_delay_ticks(200)`): call `sub_0800242E()`,
     which sums three `sub_08007E00(pair)` checks over probe pairs `(0,1)`,
     `(0,2)`, `(1,2)`. Each pair returns 1 only when both sampled probes sit
     within ±30 counts of half the ADC scale (shorted probes). `== 3` means
     all three probes are shorted. The loop requires **5** successful `3`
     readings (the counter accumulates; it is not reset by a miss), then sets
     the load status to `3`; otherwise stays at `2`.
   - Clears the prompt area, waits **3 s** (`sub_0800A1C8(3)`), shows
     `Please pull out` / `the short connector` at `(15,65)` / `(15,79)`, waits
     **1 s**, drives **`PB3`** (`GPIOB` mask `0x08`) **high**, and loops until
     `sub_0800242E() == 0` (short removed).
   - Clears the prompt, shows `Waiting` at `(15,50)`, waits **3 s**, calls
     `calibrate_adc_scale` and three `calibrate_timed_probe_path` calls (for
     role pairs `(2,1)`, `(2,0)`, `(1,0)` -> payload bytes `+8`, `+7`, `+6`),
     then `save_persistent_record` (`0x08007D38`) which calls
     `update_flash_page(0x0800FFD0, magic, 4)` and
     `update_flash_page(0x0800FFD4, payload, 16)`. That routine reads/copies the
     entire 512-byte page, merges the target halfwords, erases and rewrites the
     page. Waits **3 s**, drives **`PB3`** **low**, and returns to black idle.
   - The second caller of the wizard is the IR-mode interactive path
     (`0x08002C8C`, called from main event 33 at `0x0800BBB6` with `PB3` pulsed
     high around it); it runs the same flow directly (`draw_calibration(5/1)`,
     3 s, `(2)`, wait removed, `(3)`, 3 s, `(6)`, measure, save, 3 s, sets
     payload `+14 = 1`).
- Static evidence shows `PB3` brackets the active calibration window (and is
  configured as push-pull output in stock `init_power_control_gpio`, then
  driven high by `reset_all_result_state` and low after result dispatch at
  `0x0800BD2A`); OpenLCR matches that configuration and high/low bracketing.
  External circuit role (indicator, switch, or test rail) remains unverified
  without PCB access.

### 4.2 Current OpenLCR calibration implementation

- **Loading:** `calibration_load_read_only()` reads the calibration payload
  from the combined persistence record at `0x0800FE00` through
  `storage_read_calibration()`. A valid record exposes `g_cal_valid`/`g_cal_payload`, restores
  payload `+12` (ADC scale) to the live scale (a deliberate fix for the stock
  valid-path omission), and `measure.c` subtracts payload `+6/+7/+8` in the
  timed-probe path like stock. Records with an out-of-range scale or timing
  bytes outside `0` (default offsets) / `1..200` are rejected.
- **Open-socket calibration flow:** when no valid record exists, `main.c`
  keeps the boot splash on screen and updates only the status line below
  `OpenLCR vX.Y.Z` (`Keep sockets open`, `Calibrating...`, `Done`/`Failed`).
  It waits for three consecutive all-open checks, runs calibration with PB3
  bracketing, validates ADC scale (`3000..7000`) and timing bytes (`0` for
  defaults or `1..200`), and falls back to defaults (scale `4940`, zero
  timing) on failure. A calibration failure saves defaults so the prompt does
  not recur. The stock short-connector wizard is intentionally replaced
  because only the open-probe measurements enter the persisted payload.
- **Persistence:** the firmware writes one 48-byte CRC-8 protected record
  (calibration and settings) to the final page `0x0800FE00–0x08010000` using
  stock-equivalent flash unlock/erase/program/status checks, guarded by static
  assertions and the build-size limit. The rest of the page stays erased. The
  updater writes `0xFF` to the final page on every flash, so a newly flashed
  image runs calibration once.
- **Recalibration:** **Tools → Settings → Restore defaults → TEST** erases the entire
  persistence page, resets settings to defaults and re-enters first-boot
  calibration; reflashing also erases the page and reruns calibration.
  Standalone calibration is not otherwise triggered by TEST (component mode
  TEST starts a measurement as usual; on IR History short TEST resets IR
  info/history memory and the cached last waveform).

---

## 5. Key RAM Addresses & Result Structs

Initial RW words confirmed by `scatter.json`:
- `0x20000000 = 0x05000000`
- `0x2000003C = 0x0000134C` (`4940`, ADC scale halfword)
- `0x200006E0 = 0x40010C14` (`GPIOB` output latch pointer)
- `0x200006E8 = 0x02DC6C00` (`48,000,000` Hz core clock)

| Address / Base | Type / Span | Role (Static Evidence) |
| --- | --- | --- |
| `0x20000000` | `u8` | Main state machine byte (`1` = measuring, set on event `33`) |
| `0x20000004` | `u8` | Persistent record load status (`1` valid, `2` missing, `3` calibrating) |
| `0x20000010` | `u8` | Acquisition stage / status flag |
| `0x20000014` | `u16` | Battery-result value passed `+ 200` to `draw_battery_result` (class `9`) |
| `0x20000018` | struct | Capacitance / ESR / Vloss / timing struct: `+0x00` (`u8`) entry flags, `+0x01` (`u8`) Vloss (`0x20000019`; written by `0x08004408` and timing ratio by `0x08002928`), `+0x02` (`u16`) ESR (`0x2000001A`; written by `0x08002F5C`), `+0x04` saved r0/role, `+0x08` saved r1/role, `+0x0C` (`u8`/signed) exponent (reset to `0xF4` = `~11` = -12), `+0x10` (`u32`) candidate value (`0x20000028`; low16 read as `Cg` by MOSFET/IGBT renderers; **only** timing writers `0x08002928`/`0x08007FA4` write it and `0x08003760` clears it), `+0x14` (`u32`) timing count (updated by timing/ISR/calibration; `0x08004308` uses it as scratch), `+0x16` (`u16`) timeout/poll (incremented by `0x08002A58`/`0x08008240`) |
| `0x20000032` | `u8` | **Component class ID** (`0..15`, dispatched at `0x08007824`). `0x20000033` = previous class |
| `0x20000034` | `u16` | **Sub-kind / flags** (`0x20000036` = previous flags). Class `4`: `13`=`0x0D` NPN, `14`=`0x0E` PNP. Class `5`: `0x92` P-MOSFET, `0xA2` N-MOSFET, `0x14` P-IGBT, `0x24` N-IGBT, `0x68`/`0x62` N-JFET, `0x58`/`0x52` P-JFET. Class `6`/`7`: `13`/`0x0D`. Also gate selector values `13`/`32` and `14`/`16` in `0x08008524`. |
| `0x2000003A` | struct | `+0x00` (`u8`) busy/active flag (bit 0 pauses button debounce); `+0x02` (`u16` = `0x2000003C`) ADC scale (`4940`); `+0x06` (`u8` = `0x20000040`) ADC sample count; `+0x07..+0x09` (`u8[3]`) active role indices stored as `r2`/`r1`/`r0`; `+0x0A` (`u16` = `0x20000044`) scaled battery reading |
| `0x20000048` | struct | Stage accumulator: `+0x00` update flag byte, `+0x04` ratio for `754` block, `+0x08` ratio8, `+0x0C` ratio12 (`0x20000054`), `+0x10` max for `754`/ratio8 gate, `+0x14` max for `770`/ratio12 gate; cleared by `0x08003608` |
| `0x200006D4` | `u8[2]` | Raw button state (`+0x00`) and newly-pressed edge mask (`+0x01`) |
| `0x200006D8` | struct | `+0x00` (`u8`) mode flags (bit 0 = Zener mode, bit 1 = Zener range flag); `+0x02` (`u16`) Zener reading (`×10`); `+0x04` (`u16`) TIM6 short tick counter |
| `0x200006FC` | `u8` | Single/dual-diode renderer flag (nonzero = single-diode-style path; zero = draw `Two diode` then set `1`) |
| `0x200006E0` | `u32*` | Pointer to `GPIOB` output register (`0x40010C14`) |
| `0x200006E4` | `u32` | Persistent record magic buffer (`0x4B6E4564`) |
| `0x200006E8` | `u32` | Core clock Hz (`48,000,000`) |
| `0x200006EC` | struct | `+0x00` (`u8`) auto-power-off armed; `+0x01` (`u8`) timeout expired flag; `+0x04` (`u32`) idle ticks (threshold `0x2EE0` = 60 s); `+0x08` (`u32`) general ticks; `+0x0C` (`u32`) battery-check ticks (`200` = 1 s) |
| `0x200006FF` | `u8` | Display / dispatch status byte cleared on entry to `0x08007824` |
| `0x20000704` | `u32` | Format buffer/state pointer passed to `format_variadic` (`0x08009278`) |
| `0x2000070C` | struct | Diode/dual-diode result struct (`+0x00` count `1/2/3`, 6-entry halfword arrays at `+0x02` role+9, `+0x0E` role+8, `+0x1A` candidate values). Values are appended only by path B `0x08003818`; clears: `0x08003608` does **not** clear it, `0x08003760` clears count and all six entries; dispatch count-3 clears one selected slot (`+0x02/+0x0E/+0x1A`). |
| `0x20000734` | struct | Resistance/inductance result struct (`+0x00` `u16` count `1/3`, `+0x04..+0x0C` `u32[3]`, role bytes at `+0x10/+0x13/+0x16` transposed, `+0x19/+0x1A` pin masks); cleared by `0x08003760`, not by `0x08003608` |
| `0x20000754` | 28-byte struct | Result struct for NPN / N-JFET / N-MOSFET / N-IGBT / SCR / TRIAC / path-A first block: `+0x00/+0x04/+0x08/+0x0C/+0x10/+0x14` fields (renderers use `+0`, `+4`, `+8`, `+12`, `+20`), `+0x18/+0x19/+0x1A` role bytes (`+24=role+7`, `+25=role+9`, `+26=role+8` for every 754 producer), `+0x1B` counter; class-4 dispatch clamps `+0x08` by subtracting `10000` if `>10000` |
| `0x20000770` | 28-byte struct | Same field layout for PNP / P-JFET / P-MOSFET / P-IGBT / path-A second block. Role-byte layout is producer-dependent: `0x08004E5C` writes `+24=role+7,+25=role+9,+26=role+8`; `0x08008524` writes `+24=role+7,+25=role+8,+26=role+9`. |
| `0x2000078C` | scratch struct | u16 ratio/timing scratch fields at `+0x00/+0x04/+0x06/+0x08/+0x0A/+0x0E/+0x10/+0x14/+0x16/+0x1E/+0x20` used by `0x08008524`, path A, and path B; 34 bytes zeroed by `0x08003608` at measurement-block entry |
| `0x200007B0` | struct | Inductance timing result (`+0x04` `u32`, compared with `300` and `20000` at `0x08007878–0x080078A4`) |
| `0x200007C0` | struct | Active probe GPIO pin-mask table used by `0x08004174`, `0x08002454`, and `0x08006890` |
| `0x200007D4` | struct | Input queue & debounce counters (`+0x18..+0x20` five `u16` counters, `+0x27` debounced byte `0x200007FB`) |
| `0x20000802` | struct | IR EXTI11 / TIM4 capture state |
| `0x20000894` | `u8[16]` | Persistent calibration record payload mirrored from/to `0x0800FFD4` |
| `0x200008A4` | struct | Display geometry (`u16` w, `u16` h, `u8` rot, `u8[3]` cmds, `u8` xoff, `u8` yoff) |
| `0x200008B0` | struct | `TIM8_CH1` (`PB8`) buzzer/pulse scheduler state |

---

## 6. Component Class Dispatch Table (`u8[0x20000032]` at `0x08007844`)

Decoded directly from `0x08007848` (`count = 16`, formula `0x08007849 + 2 × table[class]` in `0x08008FE6`):

| Class ID | Branch | Renderer / Meaning |
| ---: | --- | --- |
| `0` | `0x08007866` | Unknown / none (`draw_identification_status(1, 0)`) |
| `1` | `0x0800785A` | Resistor / Inductor (`count==1` → `timed_inductance_candidate` → `0x0800DC18` or `0x0800E15C`; `count==3` → dual R `0x0800E5BC`) |
| `2` | `0x08007A36` | Identification status `(1, 1)` |
| `3` | `0x0800799A` | Diode (`count==1` → `0x0800D664`; `count==2/3` → dual diode `0x0800E3CC`) |
| `4` | `0x08007A34` → `0x08007A54` | BJT (`u16[0x20000034] == 13` → NPN `0x0800C448(0)`, `== 14` → PNP `0x0800C94C(1)`; else fallback). Each branch subtracts `10000` from its struct's `+8` word if `>10000` before drawing. |
| `5` | `0x08007A32` → `0x08007AA6` | FET / IGBT, decoded by flags in `u16[0x20000034]`: bit3 `0x08` set → bit5 `0x20` N-JFET `0x0800C628(0)`, else bit4 `0x10` P-JFET `0x0800CB3C(1)`, else fallback. Bit3 clear & bit1 `0x02` set: bit6 `0x40` set routes into the same JFET bit5/bit4 path; else bit7 `0x80` set is MOSFET (bit5 N `0x0800D838(0)` using `754`, bit4 P `0x0800D838(1)` using `770`, else fallback), with `discharge_and_check_probes` and `measurement_pair_timing(roles+26,roles+24,0)` + state `2` before rendering. Bit3 clear & bit1 clear: bit2 `0x04` set is IGBT (bit5 N `0x0800BEE4(Cg,0)` using `754`, bit4 P `0x0800BEE4(Cg,1)` using `770`, else fallback), with the same discharge/timing prefix; else fallback. Exact masks used: `0x92`/`0xA2` P/N MOSFET, `0x14`/`0x24` P/N IGBT, `0x68`/`0x62` N-JFET, `0x58`/`0x52` P-JFET. |
| `6` | `0x08007A30` → `0x08007BA2` | **SCR** (`Thyristor(one way)`, `0x0800D3E8(0)`, `Uf:` displays raw `u16[0x20000754+4]` as `mV`, no `/1000`) |
| `7` | `0x08007A2E` → `0x08007BB8` | **TRIAC** (`Thyristor(bothway)`, `0x0800D33C(0)`, `Uf:` raw `u16[0x20000754+4]` as `mV`) |
| `8` | `0x08007A2C` → `0x08007BCE` | Capacitance + ESR + Vloss (`acquire_esr`/`acquire_voltage_loss`, then `0x0800D034`, units `p/n/u/m` + `F`) |
| `9` | `0x08007A2A` → `0x08007CE8` | Battery (`0x0800CE60` with `u16[0x20000014] + 200`) |
| `10` | `0x08007A36` → `0x08007D06` | Identification status `draw_identification_status(1, 1)` — static mismatch with `0x08008524`, which can set class `10` flags `14` and `u32[0x20000770+4]` |
| `11..14` | `0x080079AA` → `0x08007D26` | Fallback (`draw_identification_status(1, 0)` + `0x0800DF10`) |
| `15` | `0x08007A28` → `0x08007D10` | `0x08005740`; `0x08007E70(0)` Zener (class set by `zener_sample_and_scale`) |

### Renderer dispatch details and static field mappings

The class table and full decode in
the static acquisition analysis
section 12 give the renderer field/unit maps. Dispatch details at
`0x08007824–0x08007D32`:

- Class 1 with count 1 calls `timed_inductance_candidate` with the role
  bytes at `0x20000734+0x10/+0x13`. It chooses inductance when
  `0x200007B0+4` is at least 300 and below 20,000 while
  `0x20000734+4` is below 250; it also chooses inductance when
  `0x200007B0+4 >= 20000`. Otherwise it draws resistance. Count 3 uses
  `draw_dual_resistance_result` after selecting two of three candidates
  and arranging their role bytes (`0x080078E2–0x08007994`).
- Class 3 count 1 retries `0x08003A8C` up to 20 times while it returns
  zero, calls `0x08007230`, narrows both returns with `uxtb`
  (`0x080079E2–0x080079E4`), and passes the two low bytes as `r0`/`r1`
  to `draw_diode_result` (`0x0800D664`; the renderer reads its `Vf`
  separately from `u16[0x2000070C+26]`). Neither helper writes
  `0x2000070C`, `754`, or `770`. Counts 2/3 call
  `draw_dual_diode_result` per candidate (`0x0800E3CC`); for count 3
  dispatch clears the selected largest candidate's `+2/+14/+26` slots
  (`0x080079F2–0x08007A14`), and also writes state `0x20000010 = 2`
  at `0x080079C4–0x080079C6` (using dispatch `r7=2`) before rendering.
- Class 4 accepts only sub-kind 13 (NPN) or 14 (PNP), passes polarity
  `0`/`1`, and reduces `+8` by `10000` if it exceeds `10000`.
- Class 5 routing is decoded in the table above. The `0x08008524`
  acquisition branches pair consistently with polarity: flags
  `0x92`/`0x14` write `0x20000770` (P-side) and flags `0xA2`/`0x24`
  write `0x20000754` (N-side); class-6/7 writes `0x20000754`.
  All MOSFET/IGBT branches call `discharge_and_check_probes` before
  timing. Timing role arguments are producer-layout dependent:
  N-MOS `0x08007AFA` and N-IGBT `0x08007B56` pass
  `(u8[754+24], u8[754+26], 0) = (role+7, role+8, 0)`; P-MOS
  `0x08007B26` and P-IGBT `0x08007B82` pass
  `(u8[770+24], u8[770+26], 0) = (role+7, role+9, 0)` because the
  `0x08008524` 770 layout stores `+26=role+9`. Only N-MOS
  (`0x08007B02`) and N-IGBT (`0x08007B5E`) overwrite acquisition state
  to `2` after timing; P-side paths do not. `measurement_pair_timing`
  itself can change class to `8` on a successful timing candidate while
  dispatch continues through its pre-selected class-5 renderer. IGBT
  passes `r0 = low16(u32[0x20000018+16])` (Cg) and polarity `0`/`1`.
- Class 8 calls `acquire_esr` and `acquire_voltage_loss` with low bytes
  of the role words at `0x20000018+4/+8`. It then scales
  `u32[0x20000018+16]` by 100, adds half of the selected unit divisor,
  divides, and passes the quotient plus the selected unit index to
  `draw_capacitance_esr_vloss`. The renderer itself reads Vloss at
  `0x20000018+1` (`f32 /10.0`, `%`) and ESR at `0x20000018+2`
  (`f32 /100.0`, ohm glyph); the signed exponent at `+12` still needs a
  separate physical trace.
- Class 9 passes `u16[0x20000014] + 200` (truncated to 16 bits) to
  `draw_battery_result`.

Renderer field/unit mappings established from the renderer listings:

| Renderer | Fields and units (static) |
| --- | --- |
| NPN `0x0800C448` / PNP `0x0800C94C` | `hFE` = integer quotient `struct[0]/100`; `Ie` = `struct+8`, threshold `1000` (`>1000` f32 `/1000.0` + `mA`, else raw + `uA`); `Ube` = `struct+4`, threshold `1000` (`>1000` `/1000.0` + `V`, else raw + `mV`). PNP displays from `0x20000770` (static quirk: its `Ube` branch test reads `0x20000754+4`). |
| JFET `0x0800C628` (N, `754`) / `0x0800CB3C` (P, `770`) | `Id` row1 = `+8` (threshold `1000`, `/1000.0` + `mA` vs raw + `uA`); `Vg` row1 = `+20` (threshold `1000`, `/1000.0` + `V` vs raw + `mV`); row2 literal `Id: 0 mA` and `Vg` = `+12` (`/1000.0` + `V` vs raw + `mV`); `Idss` = `+4` (threshold `1000`, `/10000.0` constant `0x461C4000` + `mA` vs raw + `uA`, static quirk). |
| MOSFET `0x0800D838` | arg `0`=`754`/`Tube(N-E-MOS)`, arg `1`=`770`/`Tube(P-E-MOS)`; `Vt`=`struct+20` (`/1000.0` `V` vs `mV`); `Cg`=low16 `u32[0x20000018+16]` (`/1000.0` `nF` vs `pF`); `Rds`=`struct+4` via `divmod 10` decimal + ohm glyph; `Uf`=`u16[0x2000070C+26]` (`/1000.0` `V` vs `mV`). Thresholds `1000` each. |
| IGBT `0x0800BEE4` | `r0`=Cg, `r1` polarity (`0`=`754`/`Tube-N-(IGBT)`, `1`=`770`/`Tube-P-(IGBT)`); `Vt`=`+20`; `Cg`=`r0` using `/1000.0` `nF`/`pF`; `Uf`=`u16[0x2000070C+26]` using `/1000.0` `V`/`mV`; thresholds `1000`. Static quirk: the scaled `Uf` branch loads the `Vt` value into `f32 /1000.0` while threshold/digit count use `Uf`. |
| Diode `0x0800D664` | `Vf`=`u16[0x2000070C+26]` (`>1000` `/1000.0` exact suffix `V:`, else raw `mV:`); `Ir`=arg0 f32 `/10.0` (`0x41200000`) + `nA`; `Cap`=arg1 `divmod 100` with fractional digit count `max(digits-2,1)` + `pF`. |
| Dual diode `0x0800E3CC` | flag `u8[0x200006FC] != 0`: single-diode-style layout from incoming `r1` (`V`/`mV`, `Vf1:`); flag zero: draws `Two diode`, sets flag `1`, selects candidate/role bytes from `+26/+28/+30` and `+2/+4/+6/+14/+16/+18`, draws `Vf1:`/`Vf2:` with `V`/`mV`. |
| Capacitor `0x0800D034` | `vloss:` = `u8[0x20000018+1]` f32 `/10.0` + `%`; `esr:` = `u16[0x20000018+2]` f32 `/100.0` + ohm glyph; `Cap:` scales rounded value `/1000`, rotates unit letters `p→n→u→m→blank` while `>=100000` (`0x186A0`), displays `/100` with up to two decimals and `F/nF/uF/mF/pF`. |
| Inductor `0x0800DC18` | `r0` formatted via `divmod 10` with `.`/`K`/`Ω:` value label; `r1` main value `>10009` (`0x2719`) f32 `/10000.0` (`0x461C4000`) + `mH`, else f32 `/10.0` (`0x41200000`) + `uH`; `r2` nonzero gates the `K`/`Ω:` label. |
| Resistance `0x0800E15C` / dual `0x0800E5BC` | Single: mode 0 & `>10000` u32→f64 `/10000.0`→f32→mode 1; mode 1 & `>10000` u32→f32 `/10000.0`→mode 2 (f32-vs-f64 asymmetry); scaled paths print f32 with `Ω`/`KΩ`/`MΩ`, unscaled use `divmod 10` one decimal. Dual: two values/modes, selectors 0/1 convert via u32→f64 `/10000.0`→f32 and advance mode 1/2; converted values use f32 `Ω`/`KΩ`/`MΩ`, unconverted multiply f64 `0.1`; title `Two Resistance`, labels `L_value:`/`R_value:`. |
| SCR `0x0800D3E8` / TRIAC `0x0800D33C` | `Thyristor(one way)` / `Thyristor(bothway)`; `Uf:` raw `u16[0x20000754+4]` as integer + `mV` (no `/1000` scaling). |

### Reset and field-lifetime summary

- `0x08003608` (only called at `0x0800BC3C`, at class-zero scan-block
  entry) zeroes `0x20000754` (28 B), `0x20000770` (28 B), `0x2000078C`
  (34 B), and accumulator `0x20000048` fields `+0x00` and
  `+0x04..+0x14` using `0x0800197A` (zero-fill bytes). It does **not**
  clear `0x2000070C`, `0x20000734`, `0x20000018`, `0x200007B0`,
  class/flags, or state.
- `0x08003760` (only called at `0x0800BC28`, after
  `draw_identification_status(0,4)`) clears both 28-byte structs
  (fields and role/counter bytes), all six `0x2000070C` entries and
  count, `0x20000734` words/count+pins, sets
  `0x20000018+12 = 0xF4` (`~11` = signed -12), clears
  `0x20000018+16/+1/+2`, clears `0x200007B0+4`, bits 0/1 of `+0`, and
  `+8`, zeroes class/previous class/flags/previous flags at
  `0x20000032..0x20000037`, and drives `PB3` high via
  `gpio_set_bits(GPIOB,8)`. It leaves `0x20000010`,
  `0x20000018+0/+20/+22`, and `0x200007B0+12` untouched.
- Role layouts: every `754` producer writes `+24=role+7,+26=role+8,
  +25=role+9`; `0x08004E5C` writes that same layout on both `754` and
  `770`; `0x08008524` writes `+24=role+7,+25=role+8,+26=role+9` on its
  `770` paths. Consequence: N-MOS/N-IGBT dispatch timing receives
  `(u8[754+24],u8[754+26],0)` = `(role+7,role+8,0)`, while P-MOS/P-IGBT
  timing receives `(u8[770+24],u8[770+26],0)` = `(role+7,role+9,0)`.
  Path A's 770 layout (`+26=role+8`) only serves P-JFET flags
  `0x58`/`0x52`, which skip timing.
- `Cg` field `0x20000018+16` is written only by
  `0x08002928` and `0x08007FA4` (when a candidate beats the existing
  value) and cleared by `0x08003760`. MOSFET renderer reads low16
  directly; IGBT dispatch passes low16 after timing.
- `Vf`/`Uf` field `0x2000070C+26` is appended only by path B
  `0x08003818` (`role+9` at `+2+2n`, `role+8` at `+14+2n`, `r4` at
  `+26+2n`; count++). Path B early-returns for state `5`/`6`, so
  class-5 Uf reads persisted candidate data; `0x08003608` does not clear
  it. Class-3 dispatch count 3 clears the selected candidate's
  `+2/+14/+26` slots, and both class-3 helper returns
  (`0x08003A8C`/`0x08007230`) are narrowed with `uxtb` before being
  passed as the `Ir`/`Cap` arguments to `draw_diode_result`; neither
  helper writes `0x2000070C`.
- `+27` counter is incremented only on `754` (class-6/7 block and
  `adc11_754` tail). `770+27` is cleared by `0x08003760` and never
  incremented. `0x08003730` (`component_scan_pair`) resets state
  `0x20000030=0` on entry.

This map describes the stock control flow and formatting. It does not
specify the electrical excitation, probe resistor values, or calibration
accuracy; those remain hardware-characterization questions.

---

### 4.3 Current firmware implementation

OpenLCR replaces the stock insert/pull short-connector prompts with an
open-socket calibration flow because only the open-probe ADC0 reference and
three open-probe timed paths enter the payload. On first boot the boot splash
stays visible and only its status line below `OpenLCR vX.Y.Z` changes
(`Keep sockets open`, `Calibrating...`, `Done`/`Failed`). It waits for three
consecutive all-open checks, runs calibration with PB3 bracketing, validates
ADC scale (`3000..7000`) and timing bytes (`0` for defaults or `1..200`), and
falls back to defaults (`scale 4940`, zero timing) on failure. Standard builds
persist calibration and settings together in one CRC-8 protected record on the
final page `0x0800FE00–0x08010000`.

Raw ADC helpers expose stock conversion start/wait/data reads with bounded
timeouts. `acquire_esr`/`acquire_voltage_loss` and `zener_sample_and_scale`
follow decoded stock pin/delay/arithmetic semantics, except OpenLCR keeps the
Zener class for every reading so the `Zener Diode`/`Vz:` screen always renders
the measured voltage (idle shows `Vz: --` + `TEST: Measure`). Automatic scans
use the fast probe discharge without the stock 500-sample external-voltage
window; calibration keeps the full probe check to reject voltage on open
sockets. External battery voltage reading and class-9 rendering are not
compiled; only internal low-battery ADC supervision remains. The 5 ms input
event FSM lives in `inputs.c` and the state machine consuming those events
lives in `main.c`.
