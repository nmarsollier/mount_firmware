# DEVELOPMENT — Firmware development guide

Repository-specific development environment and procedures for `mount_firmware`.
The canonical workflow is `mount_panel/docs/WORKFLOW.md` (this repository's
`docs/WORKFLOW.md` adopts it); test-suite structure and how to run
individual cases are in `test/README.md` (referenced, not duplicated here).

## Supported development environments

- macOS (host tests, ESP-IDF builds). Linux for ESP-IDF builds; Windows for the
  gateway only (the firmware builds with ESP-IDF on macOS/Linux).

## ESP-IDF and toolchain requirements

| Tool | Version | Purpose |
|---|---|---|
| ESP-IDF | v6.0.1 | Build system |
| Python | 3.10+ | ESP-IDF tools and test suites |
| CMake | 4.x | Build |
| Ninja | 1.x | Build |

macOS setup:

```sh
mkdir -p ~/.espressif
git clone --depth 1 --branch v6.0.1 https://github.com/espressif/esp-idf.git ~/.espressif/v6.0.1/esp-idf
export IDF_TOOLS_PATH="$HOME/.espressif/tools"
cd ~/.espressif/v6.0.1/esp-idf && bash install.sh esp32s3
brew install cmake ninja
```

## Repository organization

```
main/
  proto/      wire protocol (CSV framing, dispatch, session, handlers)
  mount/      mount orchestration (state, coordinates, sync)
  motors/     high-level motor control + STEP/DIR execution
  motion/     unit conversion (degrees ↔ canonical steps) + slew ramp
  geometry/   mount geometry (german / fork)
  profiles/   mount profiles (mechanical data, pins, ceilings)
  tmc/        TMC2209 driver over single-wire UART
  usb_cdc/    USB CDC-ACM transport (TinyUSB)
  runtime/    init and lifecycle
  stepcheck/  PCNT01 step-pulse diagnostic (emitted/detected/expected, read-only)
  led/ buzzer/ utils/
test/
  host/       host harness — production C, no hardware
  proto/      CDC protocol suite (real hardware)
  proto_unit/ pure CSV protocol unit tests
```

## Mechanical profiles

One codebase, three profiles selected by the mandatory `MOUNT_PROFILE` variable:

- **H300** — German equatorial, harmonic drives + GT2 3:1 (303:1 total).
- **BFT** — fork, harmonic drives + GT2 5:1 (500:1 total).
- **Monturita** — German equatorial, GT2 4:1 (bench development).
- **test** — test profile, test content.

A missing or unknown `MOUNT_PROFILE` fails at configure time.

## Firmware configuration

- `sdkconfig` / `sdkconfig.defaults` — ESP-IDF configuration (TinyUSB CDC, flash,
  PSRAM). The profiles are selected via `-D MOUNT_PROFILE=…`, not sdkconfig.
- The flashing policy (CLAUDE.md) forbids any device/firmware identity validation:
  flash the selected firmware directly onto the single connected ESP32.

## Dependencies

- ESP-IDF v6.0.1 (managed components in `managed_components/`, lockfile
  `dependencies.lock`).

## Build

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh
idf.py -B build/H300     -D MOUNT_PROFILE=H300     build
idf.py -B build/bft        -D MOUNT_PROFILE=bft        build
idf.py -B build/monturita  -D MOUNT_PROFILE=monturita  build
```

## Host tests (no hardware)

```sh
make -C test test-host          # full host suite
make -C test/host test-all      # all profiles
```

The host harness compiles the production C with the RTOS and the hardware generator
(REF02/GPTimer, not RMT) mocked; it exercises the mathematical core, admission,
tracking and authorization logic without hardware.

## Protocol tests

```sh
make -C test test-proto         # pure CSV protocol unit tests
```

## CDC integration tests (real hardware)

```sh
make -C test test-cdc NRM_TEST_PROFILE=H300
make -C test test-cdc NRM_TEST_PROFILE=bft
make -C test test-cdc NRM_TEST_PROFILE=monturita
```

The CDC suite auto-detects the port by USB VID/PID and honours the HOME-preservation
rules (never redefines HOME; aborts on lost position certainty).

## Firmware flashing

Connect exactly one ESP32. The operator selects the board and the profile.

```sh
idf.py -B build/H300     -D MOUNT_PROFILE=H300     flash
idf.py -B build/bft        -D MOUNT_PROFILE=bft        flash
idf.py -B build/monturita  -D MOUNT_PROFILE=monturita  flash
# or, with the test wrapper that auto-detects the flash port:
make -C test flash
```

## Hardware prerequisites

- The target mount flashed with the firmware; one ESP32 connected for flashing.
- The 12 V motor rail on (VM feeds the TMC2209s; the drivers stay mute without it).
- A valid mechanical HOME reference (`position_uncertain == false`) established with
  `SET_HOME` before functional validation.

## Diagnostic procedures

- `tmc2209_probe()` reads DRV_STATUS to detect driver liveness (drivers are mute
  without VM).
- The host harness exposes fault/limit/generator test hooks for deterministic
  fault-injection scenarios.
- Exact per-suite run instructions are in `test/README.md`.

## Development restrictions

See `CLAUDE.md` and the canonical workflow (`mount_panel/docs/WORKFLOW.md` §4/§10). In particular:
never commit or push without authorization; never flash, move hardware, delete NVS, or run tests on
the assistant's own initiative; the owner performs all execution and reviews patches.

## References

- `test/README.md` — suite structure and per-case commands.
- `mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md` — product/architecture contract.
- `docs/specifications/PROTO01_SPECIFICATION.md` — wire contract.
- `docs/reference/TMC.md`, `docs/reference/MOTOR_17HM19-1684S.md` — hardware reference.
