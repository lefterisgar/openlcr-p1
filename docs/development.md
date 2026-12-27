# Development workflow

This is the day-to-day loop for firmware work. Command details live in the
[Tooling guide](../tools/README.md); firmware layout and runtime behavior live
in the [Firmware developer guide](../firmware/README.md).

## Setup

- Linux or Windows host (see [Windows notes](../README.md#windows))
- Python 3.11+
- Clang and `ld.lld` for `thumbv6m-none-eabi` (LLVM 23 is the CI baseline;
  install `clang-23`/`lld-23` from apt.llvm.org on Ubuntu or your
  distribution's Clang/LLD packages; `OPENLCR_CLANG` / `OPENLCR_LLD` override
  `PATH`)
- `gcc` optional for the host C logic test
- Tkinter for the flasher GUI (`python3-tk` on Debian/Ubuntu,
  `python3-tkinter` on Fedora; included with the official Windows Python
  installer)
- PyInstaller optional for building standalone flasher executables

Run the baseline checks:

```bash
make test
make build
```

`make test` runs the host C logic and PC-link handler tests when `gcc` is
available, and the firmware build/packaging tests when Clang/LLD are available.

## Change loop

1. Edit sources under `firmware/c/`; keep changes scoped to one behavior or fix.
2. Add or update tests in `tests/` when behavior, layout or parsing changes.
3. Run `make test`.
4. Build and inspect:

   ```bash
   make build
   python3 tools/openlcr.py inspect artifacts/openlcr.bin
   ```

   Use `python3 tools/openlcr.py build /tmp/openlcr-dev` for throwaway output.

5. Validate the flash plan without hardware:

   ```bash
   python3 tools/openlcr.py flash artifacts/openlcr.bin --dry-run
   ```

6. Update docs when commands, memory layout, record format or behavior change.
   `make test` also checks relative Markdown links and that every document
   under `docs/` is listed in [docs/README.md](README.md).
7. Validate hardware-dependent changes on a confirmed test unit using the
   [recovery instructions](recovery.md). For PC Mode changes, flash the updated
   image, enter **Tools -> PC Mode** with all sockets open, and run:

   ```bash
   python3 tools/pc_mode_hw_test.py --port /dev/ttyUSB0
   ```

   The script treats blocking component/Zener calls with a 30 s timeout,
   reports the protocol regression result, and attempts to restore the
   original settings and exit PC Mode at `SESSION_END` (back to Tools with PC
   Mode selected) on both success and failure. If cleanup cannot complete (for
   example, USB is unplugged or cleanup is interrupted), hold TEST on the
   tester to leave PC Mode and re-check settings. The script is separate from
   `make test`.

Flashing is never automatic and never part of `make`; it always requires an
explicit `--port` and `--confirm-test-device`.

## Build constraints

- Application window is `0x08001800–0x0800FE00` (58,880 B). The linker and
  `tools/builder.py` reject overflow; check `openlcr.py inspect` after each
  build for current usage and free bytes.
- Persistence page is `0x0800FE00–0x08010000`; never link code there or change
  the record layout without updating the format version and docs.
- No libc/libgcc and no initialized writable data: writable statics must be
  zero-initialized (`.bss`); the linker rejects non-empty `.data`. SRAM must
  stay below `0x200018C8`.
- Sources and headers are resolved by basename: avoid duplicate `.c`/`.h`
  basenames. Source link order is sorted by basename so folder moves stay
  byte-identical.
- New sources compile with `-Os` by default. Add UI/logic modules (including
  probe/calibration/board/ADC helpers) to `oz_files` in `tools/builder.py` for
  `-Oz`; keep cycle/timing-sensitive acquisition/timing-capture drivers at
  `-Os` (the LCD uses SysTick delays and is safe to compress). The build also
  uses `-fomit-frame-pointer` to keep the Cortex-M0 image within the window.
- Keep one standard profile. Optional or hardware-dependent features belong
  behind compile-time switches such as `OPENLCR_FEATURE_PC_LINK` (default-on
  explicit PC Mode) or `OPENLCR_FEATURE_SERIAL_DIAG` (off stock diagnostic
  chatter) in `firmware/c/include/config.h`, not as a second flash layout.
  Runtime user defaults (for example `OPENLCR_DEFAULT_BUZZER_ON`) live in
  `config.h`; the menu and buzzer are always compiled.
- USART1 must stay off during normal standalone operation: PC Mode initializes
  the pins, USART and IRQ28 RX ring on entry and shuts them down on exit.
- The LCD is bit-banged but all delays are SysTick-based; keep the timing
  loops in acquisition/timing-capture files untouched when changing build
  options.
- The UI is English-only. Edit visible text only in
  `firmware/c/include/ui/ui_strings.h` as `STR_*` macros; keep labels within
  21 display cells and keep all characters covered by the 76-glyph font
  subset (75 ASCII glyphs plus the internal Ω unit glyph). There is no i18n
  runtime, UTF-8 decoder or language build switch.

## Version and release updates

`OPENLCR_VERSION_MAJOR`, `OPENLCR_VERSION_MINOR` and `OPENLCR_VERSION_PATCH`
live in `firmware/c/include/config.h`; the firmware version string, About
display and PC-link `HELLO` version bytes derive from them. Firmware releases
use semantic versioning (`MAJOR.MINOR.PATCH`); 1.x is the stable series, while
the separate PC-link wire protocol keeps its own `HELLO` protocol major (`2`).
Tooling and the flasher GUI version lives in `tools/__init__.py` and is
aligned with every project release tag. Build outputs use the fixed
`artifacts/` directory and are overwritten on each build; there is no separate
build-label directory to bump.

When cutting a new release:

1. Update `OPENLCR_VERSION_MAJOR/MINOR/PATCH`, `tools/__init__.py`, and
   version/feature assertions in `tests/test_firmware.py` to the release
   version.
2. Run `make test`; for PC Mode changes, also run
   `tools/pc_mode_hw_test.py --port /dev/ttyUSB0` on a confirmed test unit and
   report the validation scope in the release notes. The release workflow
   builds the raw image with a pinned date derived from the annotated tag's
   UTC timestamp using Ubuntu 24.04 `clang-23`/`lld-23` as the canonical
   release toolchain.
3. Copy `docs/release-notes-template.md` to `docs/releases/vX.Y.Z.md`, fill it
   in and link it from `docs/README.md`. Start with `## Highlights` (no H1
   release title) and list user-visible fixes under `OpenLCR firmware`,
   `Flasher GUI` and `Tooling, updater and build`, plus flashing/first-boot
   notes, verification scope and credits. Do not add artifact sizes, hashes or
   an artifact table; the release workflow generates those automatically.
4. Create an annotated tag whose message starts with `OpenLCR vX.Y.Z` followed
   by the release summary. Tags do not need machine-readable hash or build-date
   fields: the workflow derives the build date from the tagger timestamp and
   computes all artifact metadata itself. Tag the verified release commit.
5. Push the release tag. The release workflow validates the annotated tag and
   source versions, runs the tests, builds the raw image with the derived build
   date, packages the tooling bundle and standalone flasher executables, writes
   `SHA256SUMS`, appends the generated artifact table to the release notes, and
   publishes the release assets and notes.
6. Update `docs/project/roadmap.md` only if implementation status or deferred
   features change.

## Release assets

Each firmware GitHub Release publishes:

- `openlcr.bin` — raw firmware image for flashing.
- `openlcr-tools-vX.Y.Z.zip` — Python builder/updater bundle containing
  `tools/` (including the flasher GUI), `firmware/`, `tests/`, the bundled
  stock recovery image, documentation, `Makefile`, `README.md` and `LICENSE`.
- `openlcr-flasher-linux-x86_64.tar.gz` — standalone Linux flasher GUI.
- `openlcr-flasher-windows-x86_64.exe` — standalone Windows flasher GUI.
- `SHA256SUMS` — checksums covering the four built assets above.

Artifacts are built directly from the tagged source in the release workflow
and uploaded to the GitHub Release; no separate binary-storage branch is used.
The pre-padded USB carrier used internally by `openlcr.py flash` is not
published as a release asset. The publish job runs `tools/release_notes.py` to
compute sizes and SHA-256
digests for every built asset, write `SHA256SUMS`, and append the generated
`## Included artifacts` section (with build date and toolchain) to the release
body. The standalone flasher executables are built with PyInstaller from the
same `tools/flasher_gui.py` source and run their bundled-resource `--self-test`
in CI before upload. The separate OpenLCR Companion desktop application keeps
its own repository and release cadence.

### Tooling and flasher versioning

The flasher GUI has no separate version or release stream. Its version comes
from `tools/__init__.py`, is displayed by `--version` and the window title, and
is aligned with the firmware release tag (`vX.Y.Z`). Each tagged release builds
fresh Linux/Windows flasher assets alongside the firmware and tooling bundle.
A GUI-only fix is shipped in the next patch release with normal version
alignment; a separate release cadence would only make sense if the flasher
became an independent application.

## Continuous integration and releases

- `.github/workflows/ci.yml` runs the test suite on Linux with the LLVM 23
  toolchain (including Tk GUI tests under Xvfb), a Windows tooling smoke job,
  and Linux/Windows PyInstaller builds of the flasher executable with its
  bundled-resource `--self-test` on pushes to `main`, pull requests and manual
  dispatch. Documentation-only changes (`**/*.md`, `docs/**`) skip CI unless
  dispatched manually; superseded branch runs are cancelled, and flasher
  executables are restored from a cache keyed on their source inputs.
- `.github/workflows/release.yml` runs when a `vX.Y.Z` tag is pushed (or via
  manual dispatch with an existing tag). It validates the annotated tag and
  source versions, derives the build date from the tagger timestamp, runs the
  tests (under Xvfb for Tk coverage), builds the raw image, packages the
  tooling bundle, builds and self-tests the standalone flasher executables on
  Linux and Windows, then runs `tools/release_notes.py` to
  compute all asset sizes and SHA-256 values, write `SHA256SUMS` and append the
  generated artifact section to the notes, and publishes the release from the
  final publish job.
- `.github/workflows/release-notes.yml` updates existing GitHub Releases from
  `docs/releases/vX.Y.Z.md` whenever release notes change on `main`, using
  `tools/release_notes.py` to preserve the workflow-generated
  `## Included artifacts` section.
- CI cancels superseded branch runs; release and release-notes workflows use
  non-cancelling concurrency groups so duplicate runs serialize instead of
  overwriting each other.

## Commit naming and scope

- Use a concise imperative subject in sentence case, with no trailing period
  and no `Release` prefix, for example `Fix Zener idle alignment`,
  `Simplify DHT reading` or `Document commit naming guidelines`.
- Keep the subject under about 72 characters. Put what changed and why in the
  body, including test results or firmware size/hash notes when relevant.
- Prefer small focused commits: one behavior change, bug fix, refactor or doc
  update per commit. Keep tests and docs for the change in the same commit or
  an immediately following one.
- Do not mix formatting, renames or file moves with behavior changes.
- Leave the working tree clean and `make test` passing before handing off.
- Start from [docs/README.md](README.md); component guides live in
  `firmware/README.md` and `tools/README.md`.

### Version and release commits

- A version commit uses exactly the subject `OpenLCR vX.Y.Z`, for example
  `OpenLCR v0.15.0`.
- A version commit contains **only** release metadata and version bumps:
  `OPENLCR_VERSION_MAJOR/MINOR/PATCH`, the `tools/__init__.py` version, and
  version/feature assertions in tests. It must not contain feature work, bug
  fixes, refactors or unrelated docs/tests.
- If a release needs follow-up fixes or documentation polish, make those as
  separate normal commits with descriptive imperative subjects; do not hide
  them inside the `OpenLCR vX.Y.Z` commit.
- Create an annotated `vX.Y.Z` tag whose message starts with
  `OpenLCR vX.Y.Z`, followed by the release summary. The release workflow
  derives the build date from the tagger timestamp and generates artifact
  metadata, checksums and notes from the built assets; hashes and build-date
  fields are not stored in the tag. Tag the verified release commit.
- Avoid rewriting already-published version commits or tags; if history must
  change, coordinate explicitly and force-push only with intent.
