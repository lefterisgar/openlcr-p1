# Documentation

Start with the [project README](../README.md) for the beginner-friendly
overview, build/flash quick start and tester button guide. Component guides
live with their code:

| Guide | Scope |
| --- | --- |
| [Development workflow](development.md) | Build/test loop, build constraints, version updates and commit hygiene. |
| [Firmware developer guide](../firmware/README.md) | Firmware layout, build constraints, configuration, runtime and safety boundaries. |
| [Real-hardware photo gallery](gallery.md) | Boot/about screens, component identification, sensor tests and the early firmware milestone. |
| [Tooling guide](../tools/README.md) | Unified `openlcr` CLI, flasher GUI, build, inspect, ports and flash. |
| [Flashing, recovery and calibration safety](recovery.md) | Step-by-step upgrade mode, flashing, first-boot calibration, stock restore and failure handling. |

## Firmware

- [Architecture](firmware/architecture.md) — module layout, boot flow, memory and persistence.
- [Memory map](firmware/memory-map.md) — stock and OpenLCR flash/RAM layout.
- [Measurement algorithms](firmware/measurement-algorithms.md) — stock measurement flow and OpenLCR implementation anchors.
- [RAM map and diagnostics](firmware/ram-and-diagnostics.md) — stock RAM use, class dispatch, buzzer and USART1 diagnostics.

## Hardware

- [Hardware pinout](hardware/pinout.md) — logical MCU pin map, evidence and confidence.
- [MCU identification](hardware/mcu-identification.md) — N32G032 evidence and open questions.
- [Input, power and display](hardware/input-and-power.md) — tick, power-off, backlight, display orientation and input analysis.

## Protocols

- [Bootloader protocol](protocols/bootloader.md) — stock updater framing, reply rule and Linux implementation.
- [PC-link protocol](protocols/usb-companion.md) — compact binary v2 contract for PC Mode measurements, control, diagnostics, settings, timing/retention rules and bounded raw diagnostic snapshots.
- [OpenLCR Companion](https://github.com/lefterisgar/openlcr-companion) (separate repository) — reference desktop PC host for PC-link v2.

## Project

- [Roadmap](project/roadmap.md) — implemented architecture, deferred work and verification gates.
- [Feature feasibility](project/feature-feasibility.md) — prioritized feature assessment.

## Releases

- [v1.2.0](releases/v1.2.0.md) — first public release: flasher GUI, real-hardware gallery, Tools menu refresh and source-built releases.
- [Release notes template](release-notes-template.md) — structure for per-module release notes (`firmware`, `flasher GUI`, `tooling/updater/build`).
