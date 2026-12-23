# mount_firmware

Firmware for a harmonic-drive equatorial mount. An ESP32-S3 drives two axes
(RA/DEC) through TMC2209 stepper drivers and reports state over USB CDC-ACM. The
[`mount_panel`](https://github.com/nmarsollier/mount_panel) desktop gateway
translates that protocol into Alpaca/ASCOM (N.I.N.A., PHD2) and a desktop UI.

## Overview

One codebase builds three mount profiles, selected by the mandatory
`MOUNT_PROFILE` variable: **H300** (German equatorial), **BFT** (fork) and
**Monturita** (German equatorial, bench development). The firmware is the
authority over the mount: it owns capabilities, mechanical parameters, limits and
motion execution; the gateway only translates and presents.

## Features

- Two-axis control: GoTo, tracking, PulseGuide, MoveAxis, park/unpark, home and
  operational limits.
- Dynamic microstepping (2..128), selected per move from the peak velocity.
- A CSV serial protocol over USB CDC-ACM (handshake, capabilities, state, config,
  control, action).
- Safety: mechanical/operational limits, position-uncertainty latching on motor
  power loss, and a global STOP contract.

## Requirements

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

## Build

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh
idf.py -B build/H300 -D MOUNT_PROFILE=H300 build
idf.py -B build/bft    -D MOUNT_PROFILE=bft    build
idf.py -B build/monturita -D MOUNT_PROFILE=monturita build
```

`MOUNT_PROFILE` is mandatory; a missing or unknown value fails at configure time.

## Flash

Connect exactly one ESP32. Flashing does not validate device or firmware
identity — the operator selects the board and the profile.

### H300
```sh
idf.py -B build/H300 -D MOUNT_PROFILE=H300 flash
```

### BFT
```sh
idf.py -B build/bft -D MOUNT_PROFILE=bft flash
```

### Monturita
```sh
idf.py -B build/monturita -D MOUNT_PROFILE=monturita flash
```

## Tests

### Test
```sh
idf.py -B build/test -D MOUNT_PROFILE=test flash
```

```sh
make -C test test-host      # host harness — production C, no hardware
make -C test test-proto     # protocol unit tests — no hardware
make -C test test-cdc       # CDC suite on a connected mount (auto-detect profile)
```

Functional validation needs the firmware flashed, the 12 V motor rail on, and a
valid mechanical HOME reference (`position_uncertain=false`); establish HOME with
SetHome before running. See [`test/README.md`](test/README.md) for the suite
structure and how to run individual cases.

## Documentation

- [CLAUDE.md](CLAUDE.md) — project rules and development guidelines.
- [docs/README.md](docs/README.md) — navigation and directory responsibilities.
- [docs/WORKFLOW.md](docs/WORKFLOW.md) — canonical development workflow.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) — build/flash/test procedures.
- [docs/VALIDATION.md](docs/VALIDATION.md) — validation summary.
- [docs/PRODUCT_AND_ARCHITECTURE.md](docs/PRODUCT_AND_ARCHITECTURE.md) — product, domain and architecture.
- [Global roadmap](https://github.com/nmarsollier/mount_panel/blob/main/docs/ROADMAP.md) — authoritative in `mount_panel` (relocated from this repository).
- [docs/adr/](docs/adr/) — architecture decision records (D01–D37).
- [docs/specifications/PROTO01_SPECIFICATION.md](docs/specifications/PROTO01_SPECIFICATION.md) and [docs/specifications/PROTO01_COMMON.md](docs/specifications/PROTO01_COMMON.md) — the mount wire protocol.
- [docs/audit/ASTRO01_AUDIT.md](docs/audit/ASTRO01_AUDIT.md) — historical audit.
- [test/README.md](test/README.md) — test suites and profiles.
- [docs/reference/TMC.md](docs/reference/TMC.md) — TMC2209 driver.
- [docs/reference/MOTOR_17HM19-1684S.md](docs/reference/MOTOR_17HM19-1684S.md) — stepper motor.
