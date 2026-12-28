# Measurement algorithms

The reachable stock code provides quantitative acquisition and display
anchors. Full formulas and analog behavior remain open where a recovered
result field cannot yet be tied to a validated stimulus or resistor value.
The stock byte and control flow were recovered from the annotated disassembly;
the original reverse-engineering notes are not part of this repository.
[Provisional pin map](../hardware/pinout.md)

## Common measurement flow

At the class-zero scan block (`0x0800BC3C`) main calls `0x08003608`
(clearing `0x20000754`, `0x20000770`, `0x2000078C`, and the
`0x20000048` accumulator, but not `0x2000070C`/`0x20000734`/`0x20000018`)
and then `0x08003730` in orders 2-0-1, 0-2-1, 1-0-2, 0-1-2, 2-1-0 and
1-2-0. The wrapper sets probe roles, prints diagnostic order, runs the
classification stages at `0x08004E5C`, `0x08008524`, `0x08003818`, and
`0x08006E24`, and updates the result/state bytes around `0x20000032`.
If the class is still zero at `0x0800BC7C`, three timing probes follow
via `0x08002D24` with raw role arguments `(r0,r1,r2) = (2,1,0)`,
`(2,0,1)`, and `(1,0,2)`. A separate main branch calls `0x08003760` at
`0x0800BC28`, clearing all result/candidate state and `0x20000018+16`
and driving `PB3` high. The class byte enters the 16-entry dispatch at
`0x08007844` (jump table `0x08007848`), which also handles shared or
secondary paths. A connected component can produce multiple candidate
measurements before display.

`0x08006604` maps sense masks 2/8/64 to ADC channels 1/3/6. It configures
the regular sequence, discards the first conversion and uses ten samples by
default (initial RW byte `0x20000040`). The related
`0x080022D0` helper lets callers choose channel, sample-time selector and
count. Both trigger with a `0x00500000` OR into ADC+0x08, poll status bit
1, clear it and read ADC+0x50. Both divide the sum by sample count and then
apply a fixed-point scale using the RAM halfword at `0x2000003C`.
Its default value is 4940 (`0x134C`), and calibration code computes a
replacement. The sampling loops poll without a local timeout. The
board reference and source impedances determine the real transfer function.

## Evidence by result

| Functionality | Recovered path, constants or stored results | Still to determine |
| --- | --- | --- |
| Automatic identification | All six role orders through `0x08003730`, shared probe setup/drive/sense helpers, then result byte and dispatch at `0x08007824`. Failure/unknown paths are rendered at `0x0800C1CC`. | Assign each predicate, threshold, acquisition window and tie-break to a physical state. |
| Resistance | Dispatch reaches `0x0800E15C` or dual-result `0x0800E5BC`. Single/dual rendering includes decimal scaling. The same dispatch sector compares results from a TIM3/RTC path before the resistance/inductance choice. | Divider equation, resistor values, calibration coefficient per range and low-resistance behavior. |
| Capacitance | The capacitance dispatch uses the timed probe result and also calls ESR and loss acquisition before formatting at `0x0800D034`. Rendering uses a `100000` decimal divisor and branches among pF/nF/uF/mF/F. | Primary sample/charge timing, range conversion and precision across display boundaries. |
| Inductance | `0x08004A30` accesses TIM3, TIM6 and RTC and performs software numerical transforms. Callsites `0x0800786E–0x080078AA` inspect stored values before selecting `0x0800DC18` or resistance. | Timing formula, oscillator/comparator assumptions, stimulus and valid range. |
| ESR | `0x0800D120` loads label for the halfword at `0x2000001A`. Formatting divides by floating-point 100.0. Producer at `0x08002F5C` runs a 100-round accumulation, ratio and two-region correction with breakpoint 193. See the arithmetic below. | Physical sample labels and calibration of the transfer to ohms. |
| Capacitor voltage loss | `0x0800D0AC` labels byte at `0x20000019`, converted for formatting with factor 10.0 as divisor. `0x08004408` writes the ratio of baseline-adjusted ADC differences multiplied by 250. | Map the charge/hold timestamps and determine the physical reason for factor 250. |
| Diode forward voltage | The pin permutation classifier and result dispatch reach `0x0800D664` or dual diode `0x0800E3CC`. Renderer fields are mapped (`Vf` = `u16[0x2000070C+26]`, `Ir` = arg0 f32 `/10.0` + `nA`, `Cap` = arg1 `divmod 100` + `pF`). | Identify the particular forward sample, GPIO stimulus and current used for Vf. |
| BJT and hFE | NPN result at `0x0800C448` displays integer division of `u32[0x20000754]` by 100; `Ie` reads `754+8` and `Ube` reads `754+4` with threshold `1000` and `/1000.0` scaling (`mA`/`V` vs raw `uA`/`mV`). PNP has a mirrored formatter at `0x0800C94C` using `770`, except its Ube branch test reads `754+4` (static mismatch). Path A writes class 5 fields and `0x08008524` contains class 4 candidate writers; exact base/emitter current estimation still needs reference-fixture validation. | Compare gain math with calibrated device fixtures, especially division/rounding at low values and physical probe routing. |
| MOSFET and gate threshold | Gate-related dispatch paths call `0x08002D24` with varied probe order and choose `0x0800D838`. Renderer fields are mapped: `Vt` = selected struct `+20`, `Cg` = low16 `u32[0x20000018+16]`, `Rds` = selected struct `+4` (`divmod 10` + ohm glyph), `Uf` = `u16[0x2000070C+26]`; threshold `1000` with `/1000.0` scaling. GPIO and ADC helpers are shared with BJT/JFET/IGBT paths. | Identify the exact upstream candidate/stimulus that fills `+20` and `+4`, the physical Vth cutoff and gate-charge state, and validate threshold/charge/Rds accuracy. |
| Zener voltage | `0x08004790` samples ADC channel 2 with selector 12 and multiplies the scaled value by 10. It stores a halfword and gates flags using 100, a band beginning at 101, and upper bound 33000. PF6 is toggled by the associated main state. | Actual divider and converter voltage, overrange behavior and safe discharge sequence. |
| Pinout | Role table `0x0800EE50–0x0800EE8B`, six explicit permutations, and a one-based Check Pin diagnostic print. Device result drawers render the chosen assignment. | Confirm socket labels and verify ambiguous pair/tie cases. |
| Infrared | EXTI11 stores TIM4 intervals until 68. Decoder at `0x08004848` evaluates lead windows 8,000–10,000 and 4,000–5,000 ticks, a 410–710 short window and a 1,530–1,830 long window. It assembles four bytes LSB-first and calls `0x0800D494`. | Timer frequency on hardware, extended address/complement handling and repeat-frame behavior. Advertised NEC support agrees with the recovered timing structure. [FNIRSI product page](https://www.fnirsi.com/products/lcr-p1) |
| Self-test and calibration | Startup at `0x08003E60` loads the magic record and may prompt for the short connector. `0x080041C4` derives a scale from ADC0, and `0x080042EC` uses TIM3/RTC probe timing. Interactive `0x08002C8C` also calls the write path. | Reconstruct remaining fields and validate against passive fixtures. Preserve calibration and avoid initiating live calibration before backups and recovery are available. |

## Capacitor result arithmetic

ESR's four ADC accumulators are combined into two sums at
`0x080034EC–0x080034F6`. The two correction regions use double constants
`0.5347/128.0` and `2.26/360.0`, then clear values at or above 500
hundredths. The unsigned conversion helper drops the sign bit. The report
keeps ADC input names nominal until the exact drive phases are bound.
ESR and loss pseudocode

The loss producer reads ADC samples on both sides of its timing loop at
`0x08004598` and `0x080046DC` and clips each baseline subtraction at
zero. A return value of zero can represent a measurement outside the
renderer’s positive display branch. The trace establishes the arithmetic
and result fields. It leaves physical accuracy open.

## Acquisition and classification stages

Static analysis decoded the control flow and arithmetic of the shared
probe-role setup (`0x08004174`), the two
timing-candidate stages (`0x08002928`, `0x08007FA4`), the R/L candidate
writer (`0x08006E24`), the ratio/quality stage (`0x08008524`), path A
(`0x08004E5C`), path B (`0x08003818`), class dispatch (`0x08007824`), and
the main renderer field/unit mappings. Exact predicates, constants, store
offsets, pseudocode, and renderer tables are in
the static acquisition analysis. Highlights:

- `0x08004174` stores three role indices at `0x2000003A+7..9` and fills
  the nine-entry probe selector table `0x200007C0` from the three 12-byte
  tables at `0x0800EE50`.
- `0x08002928` requires acquisition state `0x20000010 == 1`, ramps until
  the sampled difference exceeds `300` (fails with state `3` on the
  `>=125`/`<75` and `delta>200` guards), scales
  `count * 0x08004740(diff+delta)` down to `<= 100000` with a decimal
  exponent starting at `-8`, and stores a larger candidate in
  `0x20000018` before setting class `8` and state `4`. Its early
  `iter==0 && diff>1300` branch sets state `2`; that is the only path on
  which the following timed stage runs.
- `0x08007FA4` requires state `2`; it scales the raw timing count with
  `4293943`, `680`, `4800`, piecewise corrections
  (`1000/4000/180/68/3970/4970/70200`), and optional calibration-byte
  subtraction from `0x20000894+6/+7/+8` selected by the role pair. The
  resulting value is stored in `0x20000018` if larger, then class `8`
  and state `4` are set. Timeout on `u16[0x2000002E] > 9521` sets
  state `3`.
- `0x08006E24` is the class `1` result writer at `0x20000734`. It uses
  two 30-step ADC stabilization loops, thresholds (`300`, `55`, `4000`,
  `97`, `4850`, `169`, `38`, `80000`), the formulas
  `q1 = 47000*A/(scale-A)`, `q2 = 47000*(scale-B)/B`, and a `>=80000`
  double correction with `0x3fd530be0ded288d`,
  `0x3ed0c6f7a0b5ed8d`, and `0x40e63ac000000000`. The alternate
  `r4>=169` branch uses `7120` and saturating subtraction helpers
  `0x0800EBE8`/`0x0800EBF8`. Results and transposed role/flag bytes fill
  `0x20000738`, `0x20000744`, `0x20000747`, and `0x2000074A`.
- `0x08008524` requires acquisition state `0x20000030 == 2`. It computes
  ratio12 into `u32[0x20000048+12]` with `66011`/`100` branches and
  ratio8 into `+8` with `66011`/`100` branches, gates each against
  maxima at `+16`/`+20` (restoring previous flags/class and setting
  state `6` on rejection), and routes to class `5` (first branch flags
  `0x92`/`0x14` writing `0x20000770+4`, or fallback flags `0xA2`/`0x24`
  writing `0x20000754+4`), class `10`/class `4` flags `14` (class-4
  update uses `0x20000770`), class `6` flags `13` (writes `0x20000754`),
  or class `7` after the 244/977/733 ADC checks. Its two 11-sample ADC
  tails store results into `0x20000770+20` (first class-5 path) and
  `0x20000754+20` (fallback class-5 path) with role bytes; the `754`
  tail also increments `u8[0x20000754+27]`. The class-6/7 block itself
  writes and increments `0x20000754` fields before its 244/977/733
  checks; all successful/terminal paths end in state `6` except the
  early `0x08008E44` return that configures `0x200` without a state write.
- The stock divide helper has no zero-divisor shortcut:
  `udivmod32(x, 0, &rem)` returns `0xFFFFFFFF` and sets `rem = x` (so
  `udiv32(x, 0)` returns `0xFFFFFFFF`). The ratio stage inherits this, so
  a zero sample denominator sets `ratio12`/`ratio8` to the maximum and
  continues instead of taking the prior-class rejection branch; the NPN
  fallback depends on this behavior.
- Path A (`0x08004E5C`) requires state `1`. The first block writes
  `0x20000754` with class `5`, flags `0x68`/`0x62`, and divisor `7120`
  (`0x1BD0`); the second block writes `0x20000770` with flags `0x58`/
  `0x52`, guards `[78C+6] > [78C+8]+650` and `[78C+6] > [78C+10]+100`,
  and the same `7120` divisor. Bit-3-set branches call `0x0800A690`,
  then resample and call it again with `(10000*x)/183`; bit-3-clear
  branches write `7120 * EBE8(sample, comparison) / denominator` directly.
  Rejection/zero returns set `0x20000754/770+4 = 0` and state `6`;
  second-block guard failure sets state `3`.
- Path B (`0x08003818`) returns immediately for state `5`/`6`; otherwise
  it sets state `3`, checks baseline `[78C+4] >= 455` (else state `4`),
  runs a 200-step discharge loop, and captures timing candidates. Its
  gate requires `151 <= r4 <= 4639`, `r6 < r4`, `r7 + (r7>>3)` (adjusted
  by `-200` if `>200`) `< r4`, and `r7 > (r4<1000 ? r4/100 : r4>>4)`.
  Success raises class to at least `3` and appends role+9/role+8/`r4`
  to `0x2000070C` without an explicit state write.
- **Semantics correction:** `0x0800EBE8(a,b)` is unsigned saturating
  subtraction `max(a-b,0)` and `0x0800EBF8(x)` is
  `max(u16[0x2000003A+2]-x,0)`.
- Class dispatch (`0x08007824–0x08007D32`) routes classes to the
  renderers listed in [ram-and-diagnostics.md](ram-and-diagnostics.md),
  including class-5 bit masks (`0x92` P-MOSFET, `0xA2` N-MOSFET,
  `0x14` P-IGBT, `0x24` N-IGBT, `0x68`/`0x62` N-JFET, `0x58`/`0x52`
  P-JFET) and the JFET/MOSFET/IGBT `0x08002D24` re-timing calls before
  drawing.
- Renderer static mappings include NPN/PNP `hFE` = `[struct]/100`, `Ie`/
  `Ube` thresholds `1000` with `/1000.0` and `mA`/`V` (raw `uA`/`mV`
  below), JFET `Id`/`Vg` thresholds and the `Idss` `/10000.0` static
  quirk, MOSFET/IGBT `Vt`/`Cg`/`Uf` threshold `1000` fields, diode
  `Vf`/`Ir`/`Cap`, capacitor vloss `/10.0` and ESR `/100.0`, inductor
  `10009` boundary, resistor range scaling, and SCR/TRIAC raw
  `u16[0x20000754+4]` in `mV`.
- Known static anomalies are preserved in the documentation: class `10`
  acquisition/dispatch mismatch; first class-5 flags `0x14` versus
  fallback `0x24`; the class-4/ratio-8 inline `(a > b ? a-b : a)`
  subtraction; PNP `Ube` threshold-from-`754`/display-from-`770`;
  JFET `Idss` `/10000.0`; IGBT scaled `Uf` using `Vt`; and resistor
  mode-1 f32-vs-f64 divide asymmetry.

All statements in this section remain **static evidence** from
`APP_LCR-P1-EN_V1.2.0_261111.bin` until checked against hardware or known
reference components; electrical excitation, probe-resistor values,
calibration accuracy, and the physical role of `0x0800A690` remain open.

## Result-field producers and timing call order (static follow-up)

The field-lifetime and call-order audit is in
the static acquisition analysis
section 13. Key static results:

- `0x08003608` (main `0x0800BC3C`) zeroes `0x20000754` (28 B),
  `0x20000770` (28 B), `0x2000078C` (34 B), and accumulator
  `0x20000048` fields; it does **not** clear `0x2000070C`,
  `0x20000734`, `0x20000018`, or `0x200007B0`.
- `0x08003760` (main `0x0800BC28` only) clears all six u32 fields and
  role bytes of `754`/`770`, all six `0x2000070C` candidate entries and
  count, `0x20000734`, sets `0x20000018+12 = 0xF4` (`~11`, signed -12),
  clears `0x20000018+16/+1/+2`, clears `0x200007B0` fields, zeroes
  class/previous class/flags/previous flags, and drives `PB3` high.
- `Cg` (`u32[0x20000018+16]`) is written **only** by `0x08002928` and
  `0x08007FA4` (and cleared by `0x08003760`). Both timing stages only
  replace `+16` when a new candidate beats the existing value;
  `0x08002928` starts its exponent byte at `~7` (-8) and `0x08007FA4`
  uses the calibrated timing transform/calibration bytes
  `0x20000894+6/+7/+8`. `0x08004308` uses `+20` as scratch and does not
  write `+16`.
- `Vf`/`Uf` (`u16[0x2000070C+26]`) is appended **only** by path B
  `0x08003818` (along with role+9 at `+2+2n`, role+8 at `+14+2n`, and
  value `r4` at `+26+2n`, then count++). Path B returns immediately for
  state `5`/`6`, so class-5 Uf reads a persisted candidate from an
  earlier scan pair; `0x08003608` does not clear `0x2000070C`. The
  class-3 single-diode helpers `0x08003A8C` and `0x08007230` produce
  the Ir/Cap arguments but do not write `0x2000070C`; dispatch narrows
  both returns with `uxtb` (`0x080079E2–0x080079E4`) before
  `draw_diode_result`, and renderer `Vf` still comes from
  `u16[0x2000070C+26]`.
- Role-byte layout is producer-dependent. All `754` producers write
  `+24=role+7`, `+26=role+8`, `+25=role+9`. `0x08004E5C` on `770`
  uses the same layout, while `0x08008524` on `770` writes
  `+24=role+7`, `+25=role+8`, `+26=role+9`. Consequently dispatch
  timing calls pass:
  - N-MOS/N-IGBT: `(u8[754+24], u8[754+26], 0)` = `(role+7, role+8, 0)`
  - P-MOS/P-IGBT: `(u8[770+24], u8[770+26], 0)` = `(role+7, role+9, 0)`
  Only the `0x08008524` 770 layout reaches MOSFET/IGBT timing; path A's
  770 layout produces only P-JFET flags `0x58`/`0x52`, which render
  directly without timing.
- Dispatch call sites: N-MOS `0x08007AFA`, P-MOS `0x08007B26`, N-IGBT
  `0x08007B56`, P-IGBT `0x08007B82`; all call
  `discharge_and_check_probes` first. Only N-MOS (`0x08007B02`) and
  N-IGBT (`0x08007B5E`) overwrite acquisition state to `2` after timing
  (using dispatch-entry `r7=2`); P-side paths leave the timing state
  unchanged. `measurement_pair_timing` itself can change class to `8`
  on a successful timing candidate while dispatch continues through the
  class-5 renderer selected before the call.
- `0x08002D24` sets state `1`, calls `0x08004174(r0,r1,r2)` with all
  three role arguments, then `0x08002928(r0,r1)` and
  `0x08007FA4(r0,r1)` (the latter two ignore `r2`; `0x08007FA4` runs
  only if state is `2` after `0x08002928`). `0x08003730` resets state
  `0x20000030 = 0` at every scan-pair entry. Main timing call order is
  `(2,1,0)`, `(2,0,1)`, `(1,0,2)`.

## Precision and regression targets

Integer division before scale loses fractional ADC precision, and several
formatters truncate or switch units at boundaries. Check count handling,
settling after probe-role changes, and whether formatting clamps or wraps a
measurement near upper limits. ADC polling can stall if conversion-complete
never asserts. Check this with a simulator or an offline trace before
considering any change to the live code. In the static analysis, a candidate
numerical edge is a test target rather than a demonstrated measurement defect.

The vendor release notes identify earlier capacitor decimal, transistor
pin detection and zero NPN hFE display issues as v1.2.0 fixes. Preserve a stock
baseline on measured components before touching display or acquisition
arithmetic. Capture both raw fields and rendered values across unit changes,
capacitor leakage/ESR, polarity swaps, transistor orientations and low-battery
cutoff. [FNIRSI firmware release notes](https://www.fnirsi.com.cn/firmware/)

---


## Current OpenLCR implementation

- **PC Mode:** uses the same component scan and `measure_dispatch_acquire()`
  path as standalone mode, skips `measure_dispatch_render()`, and latches a
  compact fixed-point result packet for the host. Manual/DHT/1-Wire/Potentiometer and
  IR acquisition state is serviced without LCD updates or result beeps;
  low-battery supervision is suppressed while connected. The host can also read
  the raw `g_measure` structure in bounded diagnostic chunks, but that raw
  layout is versioned independently, is not a stable protocol ABI, and is
  coherent only when no function is actively changing engine state. The
  latched compact result persists until the next component/Zener start or
  reboot. See [usb-companion.md](../protocols/usb-companion.md).
- **Automatic scan:** six role permutations with pre-scan discharge/settle and
  a capacitor confirmation pass; classification, R/L/C, ESR, Vloss and timing
  stages follow the recovered stock order. Scan and timing paths use the fast
  `discharge_probes()` release (stops immediately when all sense nodes are
  already low; no 500-sample external-voltage window), while calibration uses
  `discharge_and_check_probes()` to reject external voltage on open sockets.
  External battery voltage reading is removed entirely; there is no menu
  battery test and class-9 rendering is not compiled. TEST is ignored while a
  measurement is busy: automatic scans, dispatch acquisitions and Zener
  sampling complete and release the frontend normally, matching stock, which
  has no mid-measurement cancellation path.
- **Calibration:** open-socket flow (boot-splash status line), PB3
  bracketing, validation of ADC scale (`3000..7000`) and timing bytes (`0` for
  defaults or `1..200`) on save and record load, with defaults fallback on
  first boot. Diagnostics holds the numeric calibration values. Standard
  builds persist calibration and settings
  together in one CRC-8 protected record on the final flash page
  `0x0800FE00–0x08010000`.
- **Manual functions (transient, opened from Tools → Measurements; no
  persisted On/Off state):** Continuity, Live-R and Potentiometer use
  `measure_manual_resistance(r0, r1, r2)` with stock settling/sampling
  selectors, direct scaled ADC averages, one pair per main-loop tick.
  Continuity/Live R use an active-pair fast path after their initial
  three-pair scan (full rescan every ~2 s or on active-pair failure), and the
  low-resistance branch skips the unused B probe sample. Short
  MODE/ZENER toggles the Info page for DHT, 1-Wire
  and Potentiometer only; Continuity/Live-R ignore it because their main
  screen already shows value, threshold (Continuity) and status. Potentiometer Info/main value patches clear and redraw only
  the changed glyph prefix when the field length is unchanged, preserving
  trailing Ω and `%` glyphs; the Pot Info `Mis:` and main `Err:` fields are
  shifted one character left so two-digit values fit on the 128 px panel.
  The `OPEN` / `Turn wiper` prompt uses one shared `pot_prompt()` helper and
  y=84 on both main and Pot Info screens; identical prompt text is skipped by
  the patch helper, avoiding redundant redraws.
  `OPENLCR_MANUAL_AVG_CYCLES` controls averaging of Continuity/Live R blocks
  (default 1). Potentiometer keeps
  the three pair readings, smooths updates, and only locks the end/wiper
  mapping from fresh raw values after three consecutive consistent detections
  with the wiper away from the endpoints (largest pair clearly above both
  legs). After locking, the mapping cannot flip; transient pair misses are
  held, endpoint leg loss clamps to 0/100%, and sustained wiper/total path
  loss reports `WIPER`/`OPEN` with a fault count. Wear scoring is suspended
  while position readings are moving and leg-sum mismatch above 20% reports
  `WEAR` only after readings settle. Labels are drawn once per backdrop and
  only changed value fields repaint. The main screen shows total resistance,
  wiper pin,
  position %, a live position bar and colored status; `Pot Info` shows L/R
  legs, sweep span, mismatch % and fault count. Taper recognition is
  deferred.
- **Zener Diode mode:** PF6 boost enabled, ADC channel 2 sampled/scaled with
  saturation using `OPENLCR_ZENER_SAMPLES` samples (stock default 10). The
  dedicated `Zener Diode` screens fully clear and redraw: idle displays
  `Vz: --` (an intentional placeholder before any measurement) and
  `TEST: Measure` to make active Zener/PF6 hardware obvious, measuring shows
  `Measuring...`, and result replaces the placeholder with the measured `Vz:`
  voltage (including readings outside the stock valid band) with the
  reverse-insertion warning driven by the range flag. Non-Zener idle/unknown/
  measuring screens retain the original stock ZIF/pinout layout under the
  shared header/divider.
- **DHT11/DHT22:** six 3-pin permutations, 20 ms start and the nominal
  ~60 us bit threshold; the screen uses a proportional sensor
  icon with static `%`/`C` units and number-only value refreshes. DHT Info
  draws its labels once and patches only changed values (type, pinout, raw
  bytes, checksum, frames/errors, last status). An external 4.7k–10k DATA
  pull-up is recommended; wrong candidates briefly bias the sensor through
  the frontend resistors and pin current/voltage remain unverified.
- **Dallas 1-Wire:** shares the DHT pinout/power frontend and supports
  DS18B20/DS1822/DS18S20/DS1825 on a single-device bus. READ ROM + Dallas
  CRC-8 validates the full 8-byte ROM (family, 6-byte unique serial, CRC);
  the detected model name is used as the screen title and the unique serial
  is shown as 12 hex digits on the Info page. The loop re-reads and compares
  the ROM each cycle, runs 800 ms CONVERT T / READ SCRATCHPAD cycles with
  direct open-drain GPIO and core-clock-timed microsecond slots, and restarts
  conversion when a different sensor appears. DS18B20/DS1822/DS1825
  temperature is 1/16 °C units and DS18S20/DS1820 is 0.5 °C units. Multi-drop
  ROM search is not implemented.
- **Persistence:** one 48-byte CRC-8 protected record on the final flash
  page holds the 16-byte calibration payload and the 8-byte settings payload.
  Calibration and settings are rewritten together because the page erases as
  a unit; the updater leaves the page erased, so first boot calibrates once.

Absolute analog accuracy, probe resistor values and calibration reference
units remain hardware-characterization questions.
