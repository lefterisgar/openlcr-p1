# Provisional board pinout

These are logical MCU pin names. Physical package pins, passives, nets and
board revisions require photographs and continuity measurements. Pin labels
assume the N32G032 register family. [N32G032 pinout and pin functions](https://nsing.com.sg/uploads/Microcontrollers/N32G032xx_V2.5.0/2-Datasheet/EN_DS_N32G032_Series_Datasheet_V2.4.1.pdf)

| Function | Firmware evidence | Confidence and remaining evidence |
| --- | --- | --- |
| Display serial bus | `0x08007160` sets PB13/PB14/PB15 alternate function and `0x08005FD8`/ `0x0800720C` access SPI1. PB13 clock and PB15 output are the expected pin mapping. | Confirmed SPI1, high confidence pin assignment. PB14's panel connection is unknown. |
| LCD reset, D/C and CS | Decompressed `[0x200006E0] = 0x40010C14`, the GPIOB output latch. `0x080057E0` pulses PB4, `0x08006090` switches PB5 around commands, and both command/data helpers switch PB6. | High confidence PB4 reset, PB5 D/C, PB6 chip select. |
| Backlight | PB9 is configured AF5 (`TIM8_CH2`) at `0x08005544`. Shared `TIM8` uses `PSC=47`, `ARR=369` (**2.7 kHz**, `0x0A8C`); `backlight_pwm_set` writes `min(level, 10) × 270` to `TIM8+0x38` (saturates above level 1–2 at 48 MHz). | **Hardware-verified active-high backlight pin PB9**. PWM saturation quirk still needs scope check. [Input & power](input-and-power.md) |
| Buzzer / pulse output | `0x0800277C` configures PB8 (`0x0100`) as AF5 (`TIM8_CH1`). `0x080027C4(0x0A8C)` configures 2.7 kHz PWM (`Pulse=50` ≈ 13.5% duty). `0x08002858` (5 ms `TIM6` tick) toggles `TIM8+0x20` bit 0; pressing `TEST` schedules a 50 ms beep at `0x0800BA56` and result dispatch schedules 100 ms at `0x0800BD12`. OpenLCR implements PB8 AF5 + TIM8_CH1 2.7 kHz PWM (ARR=369, CCR=185), the TIM6 5 ms IRQ, 20 ms button-press / 15 ms menu-scroll beeps, 50 ms menu-toggle confirm and 100 ms result beeps (runtime Buzzer setting, factory default `OPENLCR_DEFAULT_BUZZER_ON=1`); the press beep replaces the stock 50 ms TEST-start tone. | High-confidence static PB8 buzzer mapping; acoustic confirmation in use. [RAM & diagnostics](../firmware/ram-and-diagnostics.md) |
| User input | `0x08004100` reads PC13 (mask `1`) and PF7 (mask `2`), each active low; `0x08004124` debounces 20 ms (`4 × 5 ms`), `0x080052B8` emits `33/37/38` (PC13) and `43/47/48` (PF7). | PC13 TEST and PF7 MODE/ZENER inputs confirmed in use; PF7 toggles PF6/Zener mode. [Input & power](input-and-power.md) |
| Transistor/IR mode switch | `0x08005234` configures **PC14** (`GPIOC`, mask `0x4000`) as an input with pull-up (same config path as PC13/PF7). Main startup `0x0800B8FE–0x0800B93E` and loop `0x0800BABC–0x0800BB30` read PC14: high enables the IR decode path/EXTI mask bit11 (`u8[0x20000802] |= 4`); low disables IR and selects the normal component/transistor measurement path. OpenLCR configures PC14 and renders the selected transistor/IR mode. | High-confidence static pin/polarity association; physical switch orientation and IR decode behavior are in use. |
| Power latch | Main startup sets PA8 (`0x080081E4`). Power-off clears PA8 at `0x0800B9DC`/`0x0800BA0C`. `PB3` is configured output in `0x080081E4`, driven high by `reset_all_result_state` before measurement and low after result dispatch (`0x0800BD2A`), and driven high/low around active calibration (`0x08003ED2`/`0x08003F3E`). | **Hardware-verified PA8 power latch**. External circuit role of PB3 remains unknown; OpenLCR matches stock output config and bracketing. [RAM & diagnostics](../firmware/ram-and-diagnostics.md) |
| Battery sense | Main samples ADC channel 8 at `0x0800B94C` and `0x0800B972`. Recurring check doubles scaled result, compares with 3300, and drives the low-battery countdown. OpenLCR requires two consecutive low samples before entering low-power countdown. External battery voltage reading is not supported (removed after safety/benefit audit). | High confidence channel 8. Divider, reference and exact voltage calibration require board evidence. |
| IR input | PA11 selected and routed to EXTI11 at `0x08004978`. TIM4 counter deltas collected at `0x08003C4C`. | High confidence. Physical receiver model and voltage unknown. |
| USART1 link | `0x08008F34` configures PA9 AF4 and startup passes 115200. `0x08002454` (`Check Pin`, 6× per scan) is the **only** stock caller of `0x08008F98` / `0x0800B2D0`. OpenLCR opens USART1, the PA9/PA10 mux and IRQ28 RX ring only while PC Mode is active and restores PA9/PA10 to inputs on exit. | **Hardware-verified PA9 TX + PA10 RX → CH341 USB**. The CH341 is a generic bridge, so the host uses an explicit port and `HELLO`/`OLCR` handshake; [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) is the reference host side. [Input & power](input-and-power.md) |
| USB bridge | The vendor archive bundles a WCH CH341-family Windows driver. Prior Linux communication with the device works. | Bridge chip marking, VID/PID in both modes and its wiring remain unknown. |
| Zener path | Main's alternate state (event `43`, PF7) toggles PF6 (`0x40`) and calls `0x08004790`, which reads ADC channel 2 (`×10`), sets class `15`, flags `101..999`, and clears class if `> 33000` or `<= 100`. OpenLCR keeps the Zener class for every reading so the `Zener Diode`/`Vz:` result is always shown; idle intentionally shows `Vz: --` + `TEST: Measure` until TEST. | High confidence software association. PF6 is kept explicitly LOW outside Zener mode. Converter topology and divider require tracing. [RAM & diagnostics](../firmware/ram-and-diagnostics.md) |
| Calibration | Startup reads `0x0800FFD0`. Missing/invalid record runs calibration: `0x080041C4` doubles ADC channel 0 into live scale/payload `+12`; `0x080042EC` derives timing bytes `+8/+7/+6` for role pairs `(2,1)/(2,0)/(1,0)`, then saves a 16-byte payload. | Confirmed persistent record location and algorithm. OpenLCR replaces stock's confusing short-connector prompts with an open-socket flow (boot-splash status line, validation, defaults fallback) because the shorted state is unused by calibration math; does not read the stock record and writes one combined record on the final page `0x0800FE00–0x08010000`. Analog reference design/absolute voltage units remain unknown. |
| SWD | The supported profile uses PA13/SWDIO and PA14/SWCLK. | MCU capability only. Pads, NRST routing and readout protection are unknown. [NSING hardware design guide](https://www.nsingtech.com/uploads/Microcontrollers/N32G032xx_V2.5.0/8-User_Guide/EN_UG_N32G032_Series_Hardware_Design_Guide_V1.1.0.pdf#page=10) |

## Probe frontend

The three firmware indices select parallel tables. Direct sense masks
`2/8/64` load from `0x0800EE68`, channel numbers `1/3/6` from
`0x0800EE74`, and the two drive banks from `0x0800EE50` and
`0x0800EE5C`. GPIO drive code at `0x08006890` resolves the pins through
three register-pointer groups in decompressed RW memory starting at
`0x200006B0`. The two drive paths per index are supported by static evidence.
The socket labels below follow the diagnostics' index-plus-one convention
and need continuity confirmation.

| Firmware index | Candidate socket label | Direct sense | Drive bank at EE50 | Drive bank at EE5C |
| --- | --- | --- | --- | --- |
| 0 | 1 | PA1 / ADC1 channel 1 | PA4 (`0x10`) | PA5 (`0x20`) |
| 1 | 2 | PA3 / ADC1 channel 3 | PA7 (`0x80`) | PB1 (`0x100`) |
| 2 | 3 | PA6 / ADC1 channel 6 | PB2 (`0x04`) | PB10 (`0x400`) |

The precision resistor values, resistance of the switch paths, protection or
discharge devices, supply/reference nets and socket pin routing are still open.
FNIRSI advertises anti-burn discharge and a separate high-voltage Zener
measurement channel. The claims do not resolve circuit values or software
interlocks. [FNIRSI product page](https://www.fnirsi.com/products/lcr-p1)

## Display

The drawing state at `0x200008A4` uses **128 × 128** logical dimensions
and orientation-dependent offsets. The initialization at `0x080057E0`
pulses PB4, waits, then sends sleep-out, frame and power settings, orientation,
two gamma tables, tearing output enable, `3A 05` and display-on. The
window helper emits commands `2A`, `2B`, `2C`. Each pixel goes
high byte first. The command set and RGB565 selection strongly favor an
**ST7735-compatible** controller. The actual panel marking and wiring
remain open.
[Sitronix ST7735S controller datasheet](https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/908/ST7735S_5F00_v1.3.pdf#page=66)

| Resource | Image offset | Geometry and reference |
| --- | --- | --- |
| Warning icon | `0xD6CC` | 14 × 22, drawn by `0x0800C232` and `0x0800DF24` |
| Startup logo | `0xD6FE` | 93 × 18 FNIRSI wordmark, drawn at (19, 56) by `0x0800DE96` |
| Low-battery icon | `0xD7DC` | 21 × 36, drawn by `0x080026B4` |
| ASCII font | `0xD84E` | 6 × 12 pixels per glyph, LSB-first rows, printable ASCII entry order |

The bitmap format has three little-endian 16-bit header fields
`(0x0100, width, height)` followed by MSB-first, byte-padded rows.
A zero bitmap bit draws foreground in the startup path. Branding is feasible within the existing allocation after recovery is established.

## Physical investigations

Keep the device unopened and record its stock version and any external
revision markings. Check USB enumeration in normal and upgrade modes without
sending updater traffic. In normal mode, look for accessible USB serial
diagnostics while measuring a known passive component. Compare the displayed
readings with the stock baseline.

Internal PCB photos, continuity checks, SWD access and signal probing need a
second unit or manufacturer-provided evidence. The provisional pin map
remains usable for interpreting the firmware, but leaves board-level
assignments unverified.
[Recovery plan](../recovery.md)

---


**LCD note:** the bit-banged ST7735 driver asserts `PB6` (CS) once during
init and leaves it low (display is the only device on those GPIO lines),
clocks bytes with an unrolled loop, and uses fast single-window writes for
horizontal/vertical lines.

**Relay note:** PB3 is the only unexplained output toggled once per measurement/calibration (high active, low idle); it is the most plausible relay/frontend control. See [input-and-power](input-and-power.md#8-openlcr-runtime-behavior).
