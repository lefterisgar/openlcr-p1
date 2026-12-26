# PC-link protocol

> **Status:** PC-link v1 is implemented in the firmware and supported by
> [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion), the
> PC-side desktop application. This document defines the compact binary
> protocol for the explicit **PC Mode**, implemented behind
> `OPENLCR_FEATURE_PC_LINK` (default-on) and inactive in normal standalone
> operation.

## Transport notes

PC Mode uses USART1 on PA9 (TX) and PA10 (RX) at **115200 8N1**, exposed
through the CH341 USB bridge. PA10 is configured as AF4 input with pull-up
(details in [input-and-power.md](../hardware/input-and-power.md)). The CH341
bridge is generic and cannot identify the attached tester, so the host must
open an explicit port, send `HELLO`, and verify the `OLCR` magic.

The CH341 port can re-enumerate between host runs. A host must reopen the port
and re-handshake rather than assume one open lasts; active PC Mode function and
result state are preserved on the device.

The tracked protocol regression script is
[`tools/pc_mode_hw_test.py`](../../tools/pc_mode_hw_test.py). RX uses USART1
IRQ28 with a 128-byte ring so frames are not lost during the 5 ms main-loop
work. Entering PC Mode re-applies the PA9/PA10 pin mux and initializes
USART1/IRQ28; exit waits for TX complete, disables USART1 and IRQ28 and
restores PA9/PA10 to inputs.

Normal-mode serial carries **no** upgrade protocol. Firmware update remains on
the separate stock bootloader path documented in
[bootloader.md](bootloader.md).

## Design goals and invariant boundaries

- **One stable wire generation.** Frame format, command/status numbers,
  result kinds, region IDs, units and existing field order/widths are frozen
  as v1. Existing fields are never removed, reordered or re-scaled. Responses
  may grow only by appending new fields at the end behind a capability bit,
  which older hosts ignore using `LEN`; new features otherwise get new
  command/result/region IDs and capability bits. The goal is that a host
  written against this document does not need a protocol-version rewrite when
  new firmware adds data.
- **Tiny by construction.** One frame buffer is bounded to **70 bytes**, with a
  64-byte payload limit. No JSON, floating point, `printf`, dynamic
  allocation or string tables are needed on the MCU. Results are fixed-point
  integers in a few small class-specific layouts; detailed internals are
  pulled on demand in chunks.
- **Device owns timing; PC owns presentation.** The device performs
  acquisition, classification, filtering and hardware safety. The PC owns
  formatting, history, statistics, graphs, export and derived calculations.
- **Reuse the measurement split.** Component acquisition uses
  `measure_dispatch_acquire()` and never calls `measure_dispatch_render()`.
  Manual/DHT/Potentiometer and IR code are reused through their acquisition
  state; PC mode must suppress LCD drawing and result beeps. Standalone
  behavior remains unchanged.
- **Explicit mode, explicit port.** PC mode is entered only from
  Tools → PC Mode, never by automatic UART activity. Outside PC mode the
  device does not act on protocol frames. The host must verify the `OLCR`
  handshake behind the user-selected serial port.
- **Safety boundaries stay in firmware.** No arbitrary memory read/write and
  no bootloader commands are exposed. Raw chunk regions are whitelisted and
  bounded. Measurement cancellation is not added: there is no abort command,
  and component/Zener acquisition runs synchronously before its response is
  sent. External battery voltage reading does not exist; diagnostics show only
  the internal battery estimate.
- **Raw waveforms are not in the baseline budget.** IR frames are exposed as
  decoded fields plus timing marks; optional raw waveform/interval capture is
  reserved behind capability bits and chunk regions, not part of the required
  v1 runtime.

## PC mode lifecycle

1. The user selects **Tools → PC Mode** on the tester.
2. Firmware stops any manual/IR/Zener activity, releases the frontend/relays
   (`PB3` low, `PF6` low), clears transient display state and shows only
   **PC Mode** on the LCD. Buttons other than **long TEST exit** are ignored,
   while normal button-press feedback still follows the Buzzer setting. The
   physical PC14 IR switch is not used to choose functions in PC mode; it is
   merely reported in diagnostics.
3. USART1 is initialized **only now** at **115200 8N1**: its PA9/PA10 AF4 mux
   is applied, the IRQ28 RX ring (128 bytes) is enabled, and the host may send
   `HELLO` and issue commands. Outside PC mode the pins remain inputs and the
   USART/IRQ are disabled, so incoming bytes are ignored and there is no
   automatic baud/port detection and no unsolicited banner.
4. The host drives functions explicitly: component/Zener one-shot acquisition,
   manual functions, DHT, IR, settings, diagnostics and raw snapshots.
5. Leaving PC mode happens when the host sends `SESSION_END` (the device sends
   the OK response first) or the user holds the TEST button long enough to
   exit. Long TEST here exits to standalone idle rather than powering off.
   Cleanup sends the OK response, waits for UART TX complete, disables USART1
   and IRQ28, restores PA9/PA10 inputs, stops manual/IR/Zener output, releases
   probes/frontend and restores standalone idle behavior.
6. A UART disconnect or CH341 re-enumeration does **not** leave PC mode. The
   host reopens the port and sends `HELLO` again; active function and result
   state are preserved. Long TEST always remains the local escape.
7. Idle auto-off is paused while PC mode is active so a live host session is
   not powered down mid-run. Low-battery supervision (sampling, countdown and
   automatic power-off) is completely suppressed for the whole session while
   connected in PC mode: `STATUS_GET` reports `low_battery = 0` and `DIAG_GET`
   reports `low_seconds = 0` with its low-battery-active flag clear. Standalone
   auto-off timing and low-battery supervision resume on exit.

Component/Zener acquisition is synchronous on the cooperative main loop:
`FUNCTION_START` blocks in the handler until acquisition finishes, latches the
result and only then sends its response. Frames received from the host during
that interval wait in the 128-byte RX ring and are serviced afterward; they do
not produce `BUSY` responses. There is no cancellation path and TEST never
aborts it. Hosts should keep one request in flight and wait for the response;
long TEST still exits PC mode once the loop services buttons.

## Transport and frame format

All multi-byte integers are **little-endian**. Signed values are two's
complement. Requests and responses use one bounded frame:

| Offset | Size | Field | Meaning |
| ---: | ---: | --- | --- |
| 0 | 1 | `SYNC0` | `0xA5` |
| 1 | 1 | `SYNC1` | `0x5A` |
| 2 | 1 | `LEN` | Payload length, `0..64` |
| 3 | 1 | `SEQ` | Host request sequence; response echoes it |
| 4 | 1 | `CMD` | Opcode plus direction/message class |
| 5 | `LEN` | `payload` | Command/response bytes |
| 5 + `LEN` | 1 | `CRC8` | CRC over `LEN`, `SEQ`, `CMD` and `payload` |

- **CRC:** CRC-8, polynomial `0x07` (x^8 + x^2 + x + 1), initial value
  `0x00`, no reflection, xor-out `0x00`, computed over the bytes starting at
  `LEN` (the sync bytes are not included). The standard check string
  `"123456789"` yields `0xF4`.
- **Maximum sizes:** `MAX_PAYLOAD = 64`; maximum frame = 70 bytes
  (`7 + 64`). Payloads never carry NUL-terminated text or locale text.
- **Command classes (`CMD`):**
  - `0x00..0x6F`: host request opcodes (valid request range).
  - `0x80..0xEF`: response to request opcode `CMD & 0x7F` (`0x80 | request`).
  - `0xF0..0xFF`: reserved for future device events (`0x70..0x7F` request
    low bits are reserved and never used as requests).
- **Baseline message model:** strictly one outstanding request/response pair;
  the device sends no unsolicited bytes. Events are reserved and may only be
  emitted after a future explicit subscription capability/command; hosts that
  never subscribe will never receive them.
- **Sequence:** the host increments `SEQ` per request (any 8-bit value; wrap is
  allowed). Responses echo it. The host discards a response whose `CMD` or
  `SEQ` does not match its outstanding request. A timeout should be at least
  5 s for commands that may wait behind an acquisition. For a known successful
  response, the host parses the documented minimum payload and ignores any
  appended trailing fields; shorter payloads are errors.
- **Bad frames:** a frame with `LEN > 64`, bad CRC or malformed length is
  silently discarded; the receiver rescans for `A5 5A`. A valid-CRC frame with
  an unknown opcode or invalid payload returns an error response.
- **Error response:** every response payload starts with `status`. An error is
  a response whose payload is exactly that single status byte. Unknown future
  status bits are possible; any nonzero value is an error.

Example frames (hex):

```text
PING request, seq 0:              A5 5A 00 00 00 00
PING OK response, seq 0:          A5 5A 01 00 80 00 A0
HELLO request (major 1), seq 0:  A5 5A 01 00 01 01 04
UNSUPPORTED response to cmd 0x30: A5 5A 01 12 B0 02 23
```

### Status codes

| Code | Name | Meaning |
| ---: | --- | --- |
| `0x00` | `OK` | Success; data follows in the response. |
| `0x01` | `BAD_PAYLOAD` | Valid framing but payload length/structure is wrong. |
| `0x02` | `UNSUPPORTED_CMD` | Opcode not implemented by this firmware. |
| `0x03` | `BAD_ARG` | Argument/ID/region/range is invalid. |
| `0x04` | `BAD_STATE` | Command valid but not allowed in the current function/state. |
| `0x05` | `BUSY` | Reserved for an active acquisition; current synchronous v1 handlers do not emit it. |
| `0x06` | `NO_DATA` | No completed result/frame is available. |
| `0x07` | `VERSION_UNSUPPORTED` | `HELLO` protocol major is not supported. |
| `0x08` | `IO_ERROR` | Reserved for a failed persistence/IO operation. |
| `0x0F` | `INTERNAL` | Unexpected internal failure. |

Codes are frozen; new failure cases prefer existing codes before allocating a
new one.

## Handshake and capabilities

The host opens the explicitly chosen port and sends `HELLO` with its protocol
major. `HELLO` is repeatable and does not reset active functions or results.

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x00` | `PING` | empty | `[status]` |
| `0x01` | `HELLO` | `u8 proto_major` (must be `1`) | see below |
| `0x02` | `STATUS_GET` | empty | `[status, app_state u8, function u8, flags u8, uptime_ms u32]` |
| `0x03` | `SESSION_END` | empty | `[status]`; device exits PC mode after sending |

`HELLO` OK payload (18 bytes):

```text
offset  type        field
0       u8          status = 0x00
1..4    u8[4]       magic = "OLCR" (4F 4C 43 52)
5       u8          protocol_major = 1
6..8    u8[3]       firmware version major, minor, patch
9       u8          max_payload = 64
10..13  u32         capability bitmap
14..15  u16         engine_layout (layout identifier for the g_measure schema)
16..17  u16         engine_size = sizeof(measure_state_t)
```

Capability bits (firmware sets only implemented features; hosts must ignore
unknown bits). The v1 baseline sets bits `0..11` (`0x00000FFF`):

| Bit | Capability | Meaning |
| ---: | --- | --- |
| 0 | `COMPONENT` | Component acquisition and `RESULT_GET`. |
| 1 | `ZENER` | Zener acquisition and result kind `ZENER`. |
| 2 | `CONTINUITY` | Continuity manual function. |
| 3 | `LIVE_R` | Live resistance manual function. |
| 4 | `POT` | Potentiometer manual function. |
| 5 | `DHT` | DHT11/DHT22 manual function. |
| 6 | `IR` | IR decode, info and history commands. |
| 7 | `DIAG` | `DIAG_GET` diagnostics. |
| 8 | `SETTINGS_READ` | `SETTINGS_GET`. |
| 9 | `SETTINGS_WRITE` | `SETTINGS_SET`. |
| 10 | `CAL_READ` | `CAL_GET`. |
| 11 | `ENGINE_RAW` | `READ_CHUNK` region `ENGINE_RAW`. |
| 12 | `RAW_IR` | Optional raw IR interval capture (not in baseline). |
| 13 | `RAW_CAPTURE` | Optional broad raw waveform profile (not in baseline). |
| 14 | `EVENTS` | Reserved; no unsolicited events without explicit future subscription. |
| 15..31 | reserved | Must be ignored if set; currently zero. |

Function IDs used by `STATUS_GET` and `FUNCTION_START`:

| ID | Function | Kind |
| ---: | --- | --- |
| 0 | `NONE` | Idle; no function selected. |
| 1 | `COMPONENT` | Component auto acquisition (one-shot). |
| 2 | `ZENER` | Zener acquisition (one-shot). |
| 3 | `CONTINUITY` | Manual continuity. |
| 4 | `LIVE_R` | Manual Live R. |
| 5 | `POT` | Manual potentiometer. |
| 6 | `DHT` | DHT11/DHT22 sensor. |
| 7 | `IR` | IR capture/decode. |

`STATUS_GET` fields:

- `app_state`: wire field retained for compatibility (`0` idle, `1`
  busy-check, `2` measure, `3` Zener measure, `4` dispatch). Synchronous PC
  service completes each acquisition before processing the next request, so
  the firmware always reports `0`.
- `function`: current `FUNCTION_*` ID. One-shot functions remain selected
  after completion until replaced or `FUNCTION_STOP`.
- `flags`: bit 0 `pc_mode` (always 1 here), bit 1 `busy` (always 0 in the
  synchronous v1 service), bit 2 `result_ready`, bit 3 manual `hold`,
  bit 4 `low_battery` (always 0 here because low-battery supervision is
  suppressed while connected in PC mode), bit 5 `cal_record_valid`
  (`g_cal_valid`), bit 6 `ir_capture_active`, bit 7 reserved zero.
- `uptime_ms`: 32-bit millisecond tick since boot; wraps modulo 2^32.

## Function control and compact acquisition results

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x10` | `FUNCTION_START` | `u8 function` (`1..7`) | `[status]` |
| `0x11` | `FUNCTION_STOP` | empty | `[status]` |
| `0x12` | `RESULT_GET` | empty | `[status, result_seq u32, kind u8, ...fields]` |

- `FUNCTION_START` stops any active manual/IR/Zener state, releases the
  frontend, resets the selected function's transient state and starts it:
  - `COMPONENT`: Zener off, `measure_reset_all_results()`, start one scan;
    clears `result_ready`, then runs `measure_dispatch_acquire()` only before
    replying.
  - `ZENER`: Zener enabled (`PF6` high), reset result, sample Zener; clears
    `result_ready` then runs `measure_dispatch_acquire()` only before replying.
  - `CONTINUITY`/`LIVE_R`/`POT`/`DHT`: call the existing manual acquisition
    code with drawing suppressed (equivalent to `manual_start()` without LCD
    updates).
  - `IR`: stop other functions, reset IR info/history/last frame, arm capture;
    duplicate suppression remains 150 ms as in standalone firmware.
- `FUNCTION_STOP` stops manual/IR/Zener activity, releases probes/frontend
  (`PB3`/`PF6` low), disables IR and sets function `NONE`. A previously
  completed component/Zener result remains latched and readable.
- `FUNCTION_START` for `COMPONENT`/`ZENER` clears the previous latched result
  and increments no sequence until completion. On completion, `result_seq`
  increments (first completed result in a boot session is `1`, wrapping
  modulo 2^32) and `result_ready` is set.
- `RESULT_GET` returns `NO_DATA` if no component/Zener result has completed in
  the current boot session, and otherwise the last latched result with the
  latest `result_seq`. Because acquisition is synchronous, a completed result
  is already latched when `FUNCTION_START` returns. Repeated reads return the
  same result; `HELLO`/`SESSION_END` do not erase it.

### Socket role encoding

Socket roles are zero-based: `0` = socket pin 1, `1` = socket pin 2, `2` =
socket pin 3. Role bytes in component packets are the same raw roles the
standalone result screen uses. For dual results, `count` tells how many slots
are valid; unused slots are zero. Role-slot semantics by kind:

| Kind | Role bytes |
| --- | --- |
| Resistor / inductor / capacitor | `role_r0`, `role_r1`: the two active socket roles in firmware pair order (`rl_role_r0/r1`, or low bytes of `timing_role_r0/r1` for capacitors). |
| BJT NPN/PNP | `roles[3]` = `{B, C, E}`. |
| JFET N/P | `roles[3]` = `{G, D, S}`. |
| MOSFET N/P | `roles[3]` = `{G, D, S}`. |
| IGBT N/P | `roles[3]` = `{G, E, C}`. |
| SCR | `roles[3]` = `{G, A, K}`. |
| TRIAC | `roles[3]` = `{G, T2, T1}`. |
| Diode single/dual | `role8` (left pad / bar side in firmware diagram), `role9` (right pad / triangle side), in engine candidate order. |

The host renders pin labels/roles from these bytes; it does not need to
reconstruct probe permutations from the LCD.

### Result kind IDs and mapped dispatch kinds

`kind` is stable and independent of `dispatch_kind_t` numbering. Map
`DISPATCH_UNKNOWN`, `DISPATCH_MEASURING` and fallback/unclassified outcomes to
`UNKNOWN`; cancellation is impossible so no separate cancelled kind exists.

| Kind | Name | Source `dispatch_kind` |
| ---: | --- | --- |
| `0x00` | `UNKNOWN` | `DISPATCH_UNKNOWN`, `DISPATCH_MEASURING` (fallback) |
| `0x01` | `INDUCTOR` | `DISPATCH_INDUCTOR` |
| `0x02` | `RESISTANCE` | `DISPATCH_RESISTANCE` |
| `0x03` | `DUAL_RESISTANCE` | `DISPATCH_DUAL_RESISTANCE` |
| `0x04` | `DIODE` | `DISPATCH_DIODE` |
| `0x05` | `DUAL_DIODE` | `DISPATCH_DUAL_DIODE` |
| `0x06` | `NPN` | `DISPATCH_NPN` |
| `0x07` | `PNP` | `DISPATCH_PNP` |
| `0x08` | `JFET_N` | `DISPATCH_JFET_N` |
| `0x09` | `JFET_P` | `DISPATCH_JFET_P` |
| `0x0A` | `MOSFET_N` | `DISPATCH_MOSFET_N` |
| `0x0B` | `MOSFET_P` | `DISPATCH_MOSFET_P` |
| `0x0C` | `IGBT_N` | `DISPATCH_IGBT_N` |
| `0x0D` | `IGBT_P` | `DISPATCH_IGBT_P` |
| `0x0E` | `SCR` | `DISPATCH_SCR` |
| `0x0F` | `TRIAC` | `DISPATCH_TRIAC` |
| `0x10` | `CAPACITOR` | `DISPATCH_CAPACITOR` |
| `0x11` | `ZENER` | `DISPATCH_ZENER` |

### Compact result packet fields

All packets begin with the 6-byte prefix `status u8, result_seq u32, kind u8`.
Fields below are in wire order after `kind`; all values are unsigned unless
marked signed. Every packet is far below the 64-byte payload limit.

**Resistance fixed point (`rl_value` + `rl_flag`).** The engine stores stock
enum-scaled resistance. Convert to canonical **deci-ohm** (0.1 Ω) as:
`rl_value * (flag == 0 ? 1 : flag == 1 ? 1000 : flag == 2 ? 1000000 : invalid)`.
Do not copy the LCD's stock auto-ranging quirks into host math. `flag` values
outside `0..2` mean invalid.

| Kind | Fields after `kind` |
| --- | --- |
| `0x00 UNKNOWN` | none. |
| `0x01 INDUCTOR` | `rl_value u32`, `ind_deciuh u32`, `rl_flag u8`, `role_r0 u8`, `role_r1 u8`. `ind_deciuh` is `ind_value` in 0.1 µH units (`L_H = ind_deciuh * 1e-7`). `rl_value`/`rl_flag` are the companion "Value" row in stock fixed point. |
| `0x02 RESISTANCE` | `rl_value u32`, `rl_flag u8`, `role_r0 u8`, `role_r1 u8`. |
| `0x03 DUAL_RESISTANCE` | `count u8` (3 for the current dispatch), then three entries of `{role_r0 u8, role_r1 u8, rl_flag u8, rl_value u32}` in engine slot order. All engine pairs are exposed; the standalone renderer's stock selection effectively picks the two lowest raw `rl_value` slots (strict `>` comparisons) and relabels the diagram pads, which the host can replicate from the three entries. |
| `0x04 DIODE` | `role8 u8`, `role9 u8`, `vf_mv u16` (`diode_value[0]` in mV), `ir_deci_na u16` (`dispatch_arg0`, 0.1 nA units), `cap_centipf u16` (`dispatch_arg1`, 0.01 pF units). |
| `0x05 DUAL_DIODE` | `count u8` = number of nonzero `diode_value` candidates among slots 0..2 in increasing slot order (`0..2` after the acquire step zeroes the largest slot of a 3-candidate result; engine `diode_count` itself stays unchanged), then exactly two entries of `{role8 u8, role9 u8, vf_mv u16}`. The first `count` entries hold those nonzero candidates; unused entries are zero. `count == 0` means no valid candidate (standalone shows Unknown). |
| `0x06 NPN`, `0x07 PNP` | `roles[3]` (`B,C,E` byte order), `hfe_x100 u32` (`res[0]`, 0.01 hFE units), `ie_ua u32` (`res[2]` after dispatch compensation, µA), `ube_mv u32` (`res[1]`, mV). |
| `0x08 JFET_N`, `0x09 JFET_P` | `roles[3]` (`G,D,S`), `id_ua u32` (`res[2]`, µA), `vg_mv u32` (`res[5]`, mV), `vg2_mv u32` (`res[3]`, second gate row, mV), `idss_ua u32` (`res[1]`, raw µA; the standalone LCD's `>1000` branch displays `res[1]/10000` mA, a stock 10×-low scale quirk). |
| `0x0A MOSFET_N`, `0x0B MOSFET_P` | `roles[3]` (`G,D,S`), `vt_mv u32` (`res[5]`, mV), `cg_pf u16` (`cg_value & 0xffff`, pF as displayed), `rds_deciohm u16` (`res[1] & 0xffff`, 0.1 Ω units), `uf_mv u16` (`diode_value[0]`, mV). |
| `0x0C IGBT_N`, `0x0D IGBT_P` | `roles[3]` (`G,E,C`), `vt_mv u32` (`res[5]`, mV), `cg_pf u16` (`cg_value & 0xffff`, pF), `uf_mv u16` (`diode_value[0]`, mV). |
| `0x0E SCR`, `0x0F TRIAC` | `roles[3]` (`G,A,K` or `G,T2,T1`), `uf_mv u16` (`res754[1] & 0xffff`, mV). |
| `0x10 CAPACITOR` | `role_r0 u8`, `role_r1 u8`, `cg_value u32` (mantissa), `timing_exponent i8` (signed exponent), `esr_centiohm u16` (0.01 Ω, 0 means no ESR row), `loss_permille u8` (0.1 % units, 0 means no loss row, capped at 250 = 25.0 %). Capacitance is `cg_value × 10^timing_exponent` farads. |
| `0x11 ZENER` | `vz_mv u16` (`zener_value`, mV; 16-bit saturated at 65535), `flags u8` (raw `zener_flags`: bit 0 enabled, bit 1 stock range flag; bit 1 is clear in the low 101..999 band and drives the standalone reverse-insertion warning). |

For raw precision beyond these display-oriented compact fields (e.g. full
`res754`/`res770` arrays, ratio maxima, diode candidate table, scratch words
or oversized `cg_value` without the MOSFET/IGBT low-16-bit display mask), use
the raw engine snapshot below. Compact packets are the stable host contract.

## Manual functions

Manual functions are started with `FUNCTION_START` (`3..7`) and serviced
cooperatively by the PC-mode main loop with LCD output suppressed. The host
polls the relevant getter; the device returns `BAD_STATE` if that function is
not active. Firmware uses an active-pair fast path for Continuity/Live R (after
a full three-pair scan it samples the active pair and rescans all pairs every
~2 s or on failure), with a 10 ms post-scan pace. Typical fresh-update
intervals are ~150 ms (~6.5–6.8 Hz) for Live R and ~400 ms (~2.5 Hz) for the
three-pair Potentiometer update; host polling intervals do not create new
device samples. Because manual acquisition blocks the main loop, a
`MANUAL_GET` round trip can itself take ~145–150 ms while a manual function is
active.

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x20` | `MANUAL_GET` | empty | `[status, function u8, ...]` by active manual function |
| `0x21` | `MANUAL_HOLD` | `u8 hold` (`0` resume/restart, `1` hold) | `[status]` |

`MANUAL_HOLD` is only allowed for an active manual function (`3..6`). It is
idempotent for the requested state; hold releases the frontend/relay as in
standalone. Setting `hold=0` resumes accumulation/reinitializes the function;
for a DHT timeout, `FUNCTION_START(6)` is the reliable restart path.

### Continuity and Live R (`function` 3 or 4)

```text
status u8
function u8           3=continuity, 4=live_r
flags u8              bit0 valid, bit1 hold, bits2..7 zero
role_a u8, role_b u8  active socket roles when valid (0..2)
resistance_deciohm u64 canonical 0.1 ohm value, 0 when invalid
threshold_ohm u8      current continuity threshold: 5, 10, 50 or 100
```

The device reports `resistance_deciohm` in canonical deci-ohm from the manual
`rl_to_deci` path (no LCD auto-range quirks). Continuity status is host-derived
from `valid && resistance_deciohm <= threshold_ohm * 10`; the same comparison
gates the device continuity tone when `buzzer_on` is enabled. The threshold
byte is always the present settings value, including for Live R.

### Potentiometer (`function` 5)

```text
status u8
function u8 = 5
flags u8              bit0 mapped, bit1 valid, bit2 bad_active,
                      bit3 stable converged (3-cycle counter reached
                      threshold), bits4..7 zero
track_status u8       0 none, 1 OK, 2 WEAR, 3 OPEN, 4 WIPER
wiper_role u8, end_a_role u8, end_b_role u8
position_pct u8
min_pct u8, max_pct u8
mismatch_pct u8
faults u8
wear_score u8         internal 0..4 stability score
signal_miss u8        internal 0..3
total_deciohm u64
leg_l_deciohm u64
leg_r_deciohm u64
pair_deciohm[3] u64   pairs (0,1), (0,2), (1,2), smoothed canonical deci-ohm
```

This is 62 bytes including `status`, within the 64-byte payload limit. It
exposes every value shown on the main and Info screens plus the internal
wear/signal diagnostics. Unmapped/unavailable numeric fields serialize as zero.

### DHT11/DHT22 (`function` 6)

```text
status u8
function u8 = 6
flags u8              bit0 detecting, bit1 detected/pinout locked,
                      bit2 have_raw, bit3 checksum_ok, bit4 hold
type u8               0 unknown, 1 DHT11, 2 DHT22
last_status u8        0 OK, 1 timeout/no response, 2 checksum error,
                      3 bad data, 4 idle
vdd_role u8, data_role u8, gnd_role u8  valid when detected
humidity_tenths u16   0.1 %RH (DHT11/DHT22 decoded value)
temperature_tenths i16 0.1 °C, signed
raw_frame[5] u8       last raw 5-byte frame even when checksum failed
frames u32            valid frames since function start
errors u32            failed attempts since function start
```

### IR (`function` 7)

IR duplicate suppression matches standalone: identical non-repeat frames
within the 150 ms window (`30` 5 ms ticks) update the duplicate-suppression
timestamp but do not increment counters, enter history, beep or emit a new
decoded result. A new IR function start resets info/history/last frame and
arms capture.

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x28` | `IR_GET` | empty | decoded/info snapshot below |
| `0x29` | `IR_HISTORY_GET` | empty | `[status, count u8, entries[5]]` |
| `0x2A` | `IR_RESET` | empty | `[status]` |

`IR_GET` (requires active function `7`; returns `BAD_STATE` otherwise;
decoded-frame fields `protocol` through `bit_space` are zero when no decoded
frame exists):

```text
status u8
flags u8              bit0 have_decoded, bit1 capture_active,
                      bit2 have_attempt (info.have), bits3..7 zero
protocol u8           ir_protocol_t (0 none, 1 NEC, 2 NEC repeat,
                      3 Samsung, 4 Sony12, 5 Sony15, 6 Sony20, 7 RC5,
                      8 RC6)
bits u8               payload bit count
repeat u8             1 for NEC repeat frame
toggle u8             RC5 toggle bit
data[4] u8            protocol payload bytes (for waveform drawing/render)
address u16
command u16
lead_mark u16, lead_space u16, bit_mark u16, bit_space u16  (1 µs TIM4 ticks)
frames u32            successful decoded frames since reset/start (including
                      NEC repeat frames)
errors u32            rejected complete captures since reset/start
```

`have_attempt` is set for any complete capture, including one that fails CRC
or decoding; `have_decoded` (bit 0) is true only when a decoded frame exists,
and decoded-frame fields remain zero until then. Suppressed duplicates
increment neither `frames` nor `errors`; they only refresh the
duplicate-suppression timestamp. `IR_HISTORY_GET` requires active
function `7`. Response payload is 27 bytes: `status`, `count` (`0..5`), then
five fixed entries newest-first, each `{protocol u8, address u16, command u16}`;
only non-repeat decoded frames enter history, and entries beyond `count` are
zero. `IR_RESET` requires active function `7`, clears info/history/last
decoded frame and duplicate-suppression state, and ensures the capture is
armed again; it does not stop the function.

Raw captured intervals and analog waveforms are deliberately not part of the
baseline IR response. The `RAW_IR` capability bit and reserved chunk regions
cover any future opt-in waveform feature.

## Diagnostics, settings and calibration

All are read-only except validated settings write; there is no raw calibration
write and no firmware-update path.

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x04` | `DIAG_GET` | empty | `[status, battery_mv u16, adc_scale u16, cal_t10 u8, cal_t20 u8, cal_t21 u8, low_seconds u8, flags u8]` |
| `0x05` | `CAL_GET` | empty | `[status, flags u8, payload[16]]` |
| `0x06` | `SETTINGS_GET` | empty | `[status, settings[8]]` |
| `0x07` | `SETTINGS_SET` | `settings[8]` | `[status, stored u8, settings[8]]` |

- **Diagnostics:** `battery_mv` is the internal battery estimate
  (`adc_average_scaled(channel 8, selector 12, 10 samples) × 2`, mV), not an
  external supply reading and not a calibrated fuel gauge. `adc_scale` is the
  live ADC scale (default 4940). `cal_t10`, `cal_t20`, `cal_t21` are
  `g_cal_payload[6]`, `[7]`, `[8]` (the values shown in Diagnostics).
  `low_seconds` is the active low-battery countdown remainder (`0` when not
  counting down, and always `0` in PC mode because supervision is suppressed
  while connected). `flags`: bit 0 `cal_record_valid` (`g_cal_valid`), bit 1
  `cal_timing_nonzero` (the standalone Calibration screen shows "Calibrated"
  when any timing byte is nonzero), bit 2 low-battery countdown active (always
  clear in PC mode), bit 3 physical IR switch high; bits 4..7 zero.
- **Calibration read:** `CAL_GET` flags use bits 0/1 as above and returns the
  complete 16-byte `g_cal_payload` (zero bytes included; ADC scale is
  little-endian at bytes 12..13, timed paths at 6..8). Calibration write/run
  is intentionally not exposed over the protocol; use the on-device
  Calibration flow and its open-socket safety checks.
- **Settings format (`settings[8]`):**
  - byte 0: `buzzer_on` (`0`/`1`);
  - byte 1: `auto_off` (`0`=30 s, `1`=60 s, `2`=120 s, `3`=300 s, `4`=off);
  - byte 2: `continuity` (`0`=5 Ω, `1`=10 Ω, `2`=50 Ω, `3`=100 Ω);
  - bytes 3..7: reserved, must be `0`.
  `SETTINGS_SET` validates all values and reserved bytes first (`BAD_ARG` and
  no change on failure). On success it updates RAM and attempts
  `storage_save_all()`; response `stored` is `1` only when the flash record
  was written and verified, `0` if RAM was updated but persistence failed
  (caller may retry later). `SETTINGS_GET` returns the current 8 bytes.

## Raw snapshot chunks

`READ_CHUNK` exposes bounded, whitelisted regions without enlarging every
compact result packet. It is on-demand and not a streaming/waveform API.

| Opcode | Command | Request payload | Successful response payload |
| ---: | --- | --- | --- |
| `0x40` | `READ_CHUNK` | `region u8, offset u16, length u8` | `[status, region u8, offset u16, total u16, length u8, data[length]]` |

- Request `length` must be `1..56` (`BAD_ARG` otherwise). `offset` is the byte
  offset into the region; if `offset >= total`, return `BAD_ARG`. If the
  request extends past `total`, the device clamps it and returns the actual
  `length = min(requested, total - offset)` (always at least `1` for a valid
  offset). Response header is 7 bytes, so 7 + 56 = 63 bytes payload, within
  `MAX_PAYLOAD`.
- Region `0x01` = `ENGINE_RAW`: a verbatim little-endian snapshot of
  `measure_state_t g_measure` on the device, `total = engine_size`.
  `HELLO` reports `engine_layout` and `engine_size`; layout `1` is the schema
  in `firmware/c/include/measure/measure.h` (natural ARM alignment, no
  packing). It exposes all engine fields: classification and
  flags, timing/capture fields, `cg_value`/exponent, `res754`/`res770` and
  roles, diode candidate arrays, RL arrays and roles, scratch words, inductance
  timing, and `dispatch_kind`/`dispatch_arg0/1`.
- `ENGINE_RAW` is diagnostic/forward-compatible data, not a stable protocol
  ABI: firmware updates that change `measure_state_t` increment
  `engine_layout` and update `engine_size`; old hosts that do not know the
  layout still use compact result packets. `READ_CHUNK` is serviced between
  synchronous acquisitions, so each snapshot is coherent; request chunks when
  no function is actively changing engine state.
- Regions `0x10..0x1F` are reserved for future optional raw capture profiles
  (`RAW_IR`, `RAW_CAPTURE` capability bits); not implemented in the baseline.
  Unknown or unadvertised regions return `BAD_ARG`. There is no arbitrary
  address read/write command.

## Firmware footprint constraints

- Keep one bounded frame buffer of at most 70 bytes (reusable between completed
  RX and TX when no concurrent receive is needed; otherwise a small RX ring).
  No dynamic allocation, no float formatting, no locale strings and no
  `printf` in the protocol path.
- Reuse the existing `measure_dispatch_acquire()` result switch for result
  packets; reuse `measure_dispatch_render()` only for standalone display.
  Manual/DHT/Pot and IR poll paths use an acquisition-only/rendering-gated PC
  service mode so LCD output stays on the **PC Mode** screen.
- Raw engine chunks are `memcpy`-style reads over `g_measure`; manual compact
  packets read existing static state through small getters. No shadow copy of
  the engine state is required.
- Keep a healthy flash reserve and verify image size, `.bss` and free space
  with the linker map after each protocol change.

## Future-proofing rules

1. **Never break v1 layouts.** Field order, widths, units, opcode numbers,
   status codes and result kind IDs are append-only public contract. Existing
   fields are never removed, reordered or re-scaled. A success response may
   append new fields only at the end and only gated by a capability bit;
   request payloads are never extended implicitly. New features otherwise get
   new opcodes, result kinds, regions or capability bits.
2. **Capabilities are the feature test.** A host checks `HELLO` capability bits
   and gracefully handles `UNSUPPORTED_CMD`/`BAD_ARG` for optional features.
   Old hosts never request new opcodes/regions and never receive new event
   frames, so no protocol major bump is needed for additive growth.
3. **Raw schemas evolve independently.** `engine_layout`/`engine_size` version
   the raw snapshot; future regions have their own IDs under `READ_CHUNK`.
4. **Events stay opt-in and reserved.** The `0xF0..0xFF` device-message space
   is reserved; baseline is polled request/response only. Any future streaming
   requires an explicit subscription command so older hosts see no unexpected
   traffic.
5. **Host implementation can lag safely.** Unknown result kinds are preserved
   or skipped using count/knowledge from capability bits plus raw snapshot;
   unknown status codes are treated as errors. No host-side firmware/update
   protocol shares this framing.
6. **Incompatible change is a last resort.** If a future physical/MCU
   constraint makes the framing itself impossible, `HELLO` major would change;
   the design intent is that the compact v1 framing and additive tables are the
   final PC-link generation for this device.

## Host implementation notes

- Discover/open the port explicitly (on Linux, the CH341 is generic
  `1a86:7523`; `/dev/ttyUSB0` may re-enumerate). Configure 115200 8N1, clear
  stale bytes, then send `HELLO` and require `OLCR`, major `1` and expected
  capabilities before accepting data.
- Keep one request in flight. Resynchronize on `A5 5A`, validate `LEN`/CRC,
  check `CMD` and `SEQ`, parse the documented minimum response payload, and
  ignore unknown appended trailing bytes on success. Retry only after
  re-handshake or timeout. Never pipeline requests during a blocking
  component/Zener acquisition.
- Treat `battery_mv` as an internal estimate, `rl_value`/`rl_flag` conversions
  as canonical deci-ohm, and all compact result fields as fixed-point with the
  units in the tables above. Do PC-side formatting/history/statistics/export
  from these; use `ENGINE_RAW` only for diagnostics or optional deeper fields.
- For continuous/live data (manual, DHT, IR), poll at a calm rate (for example
  10–20 Hz) and update only on changed values/counters. The device has no
  history queue beyond the 5-entry IR history; host owns session history.
- The reference desktop host is
  [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion).
- This binary protocol is the only host wire contract.
