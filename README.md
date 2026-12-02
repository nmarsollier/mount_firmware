# mount_firmware — Harmonic Drive Equatorial Mount

Equatorial mount with harmonic drives for astrophotography, controlled by an
ESP32-S3 over a USB CDC-ACM serial protocol. A desktop gateway (Go) translates
that protocol to Alpaca/ASCOM for N.I.N.A. and PHD2.

## Hardware

- **Board**: ESP32-S3-WROOM-1 N16R8 (16 MB flash, 8 MB PSRAM octal)
- **Motor drivers**: 2× TMC2209 (one per axis), configured over **single-wire UART**
  (TX via 1 kΩ resistor to PDN_UART, RX direct to PDN_UART), with **dynamic
  microstepping** (2..128) selected from the peak velocity of each move/session.
- **Motors**: 2× NEMA 17 (0.9° per full step on NRM-HA/BFT; 1.8° on the bench profile)
- **Harmonic Drives**: 100:1 reduction
- **Belt reduction**: 3:1 (GT2 9mm, 20T → 60T)
- **Total reduction**: 300:1 on both axes
- **Power**: 12V supply → motors directly (VM of the TMC2209); the board via
  LM2596 (12V→5.5V).
- **Power sense**: the TMC2209 drivers go mute without VM, so `tmc2209_probe()`
  (reads DRV_STATUS) detects the absence of the 12V rail and the mount enters ERROR.
- **LED**: PWM indicator (GPIO 5) — dim at idle, bright while slewing, breathing on error.
- **Buzzer**: active beeper (GPIO 4, HIGH = beep) — beeps on boot and on
  goto/move-axis start & end.

### Harmonic Drives

- Harmonic Drive 100:1 reduction (https://www.ebay.com/itm/286960016334)
- Belt reduction 3:1 at harmonic input: GT2 9mm, 20T → 60T
- Total reduction on both axes: 300:1
- DEC body threads onto the RA structure through the Harmonic output
- DEC control cables pass through the Harmonic center

### NEMA 17 Motors

- 2× NEMA 17, 0.9° full step (StepperOnline 17HM19-1684S on NRM-HA/BFT); 1.8° on Monturita
- Driven by TMC2209 in StealthChop / SpreadCycle (selected per motion strategy)
- Microstepping is **dynamic**: the physical resolution is chosen per move/session
  from the anticipated peak velocity.

### Pin mapping

| GPIO | Function    | Notes                                              |
|------|-------------|----------------------------------------------------|
| 10   | STEP-RA     | Right ascension step pulse (direct to TMC2209)      |
| 9    | DIR-RA      | Right ascension axis direction (direct to TMC2209)  |
| 15   | STEP-DEC    | Declination step pulse (direct to TMC2209)          |
| 7    | DIR-DEC     | Declination axis direction (direct to TMC2209)      |
| 12   | TMC RA TX   | UART1 TX → 1 kΩ → PDN_UART of the RA TMC2209        |
| 13   | TMC RA RX   | UART1 RX direct to PDN_UART of the RA TMC2209        |
| 17   | TMC DEC TX  | UART2 TX → 1 kΩ → PDN_UART of the DEC TMC2209       |
| 18   | TMC DEC RX  | UART2 RX direct to PDN_UART of the DEC TMC2209       |
| 5    | LED (PWM)   | External status indicator                            |
| 4    | Buzzer      | Active beeper (HIGH = beep)                          |

### TMC2209 wiring (single-wire UART, no level shifting)

The TMC2209 accepts 3.3 V logic on STEP/DIR and VCC_IO, so the STEP/DIR GPIOs wire
directly to the drivers — no level shifting is needed. Each TMC is configured over
its own single-wire UART: the TX GPIO drives PDN_UART through a 1 kΩ series
resistor, and the RX GPIO reads PDN_UART directly. The ENABLE pin is left
unconnected (enabled by default); the DIAG/INDEX diagnostic pins are unused in this
revision.

**Power connections:**

| Pin  | Purpose                                             |
|------|-----------------------------------------------------|
| 12 V | Motor power (VM of the TMC2209)                     |
| GND  | Common ground — shared by the board and both drivers |

STEP/DIR are driven by the **GPTimer** step generator; the pulse timing margins
(STEP HIGH/LOW ≥ 2 µs, DIR setup/hold ≥ 2 µs) are enforced in the timer ISR.

## Architecture

```
Desktop gateway (Go) — Alpaca + UI
  └─ USB CDC-ACM serial protocol
       └─ ESP32-S3: Proto → Mount → Motors → STEP/DIR (GPTimer)
```

- **usb_cdc** (`main/usb_cdc/`) — CDC-ACM transport (TinyUSB): init, RX task, TX.
- **proto** (`main/proto/`) — the serial protocol: framing, dispatch, one handler per message family, session (`boot_id`, `config_rev`, idempotency).
- **mount** (`main/mount/`) — orchestration: state, coordinates, settings.
- **motors** (`main/motors/`) — high-level motion control + hardware execution: DIR GPIO, GPTimer STEP generation, dynamic microstepping, power gating.
- **tmc** (`main/tmc/`) — TMC2209 driver over single-wire UART: init, probe, reinit, microstep switch with verification.
- **motion** (`main/motion/`) — unit conversion (degrees ↔ canonical steps) and slew ramp.
- **geometry** (`main/geometry/`) — mount geometry (German / fork).
- **profiles** (`main/profiles/`) — mount profiles (mechanical data, pins, ceilings).
- **led** (`main/led/`) — GPIO 5 PWM: dim / bright / breathing.
- **buzzer** (`main/buzzer/`) — GPIO 4 active beeper.
- **runtime** (`main/runtime/`) — init sequence + periodic loop.
- **utils** (`main/utils/`) — transversal helpers (parser, validation).

## Protocolo CDC-ACM (serial)

The ESP32-S3 speaks a small, deterministic serial protocol over USB CDC-ACM.
The desktop gateway (Go) is the only client and translates the protocol to
Alpaca/REST/UI. The ESP is the authority over the mount: it publishes a coherent
state and executes a small set of operations.

### Message families

| Family | Role |
|---|---|
| `capabilities` | identity + static capabilities (read once on connect) |
| `state` | coherent snapshot of the whole mount (on-demand read) |
| `config` | read/edit persistent config (site, time, guide rates) |
| `control` | desired continuous-motion state (tracking + manual rates) |
| `action` | operation with a start and end: `stop`, `goto`, `guide`, `home`, `park`, `unpark` (and `sync`, deferred) |

**Framing**: frame = `[u32 little-endian length][JSON UTF-8]` (no app CRC — USB is
reliable). ~2048 B max per frame, preallocated buffers.

The full protocol spec (format, per-family semantics, design decisions) lives in
[`main/proto/README.md`](main/proto/README.md).

### Tests

Two test suites:

- `test/proto/` — the serial protocol suite (pytest), drives a real mount over
  CDC-ACM.
- `test/host/` — the host harness (production C with RTOS/GPTimer mocked), no board.

The complete build → flash → test workflow for physical boards is documented in
[Running tests on real mounts](#running-tests-on-real-mounts).

## Profiles

A single codebase builds **three profiles**, selected by the mandatory
`MOUNT_PROFILE` variable:

| Profile | Geometry | Reduction | Full-step | Use |
|---|---|---|---|---|
| `nrm_ha` | German (meridian flip) | 300:1 | 0.9° | Production |
| `bft` | Fork (no flip) | 500:1 | 1.8° | Production |
| `monturita` | German (coarse) | 4:1 | 1.8° | Bench development |

Each profile has its own build directory (`build/<profile>`); flashing one profile
overwrites the other.

## Setup

### Requirements

| Tool    | Version      | Purpose                       |
|---------|--------------|-------------------------------|
| ESP-IDF | v6.0.1       | Firmware build system         |
| Python  | 3.10+ (venv) | Required by ESP-IDF tools     |
| CMake   | 4.x          | Build system                  |
| Ninja   | 1.x          | Build executor                |

### macOS install

```sh
mkdir -p ~/.espressif
git clone --depth 1 --branch v6.0.1 https://github.com/espressif/esp-idf.git ~/.espressif/v6.0.1/esp-idf
export IDF_TOOLS_PATH="$HOME/.espressif/tools"
cd ~/.espressif/v6.0.1/esp-idf && bash install.sh esp32s3

brew install cmake ninja
```

Add to `~/.zshrc` (adjust paths to match your system):

```sh
export IDF_PATH="$HOME/.espressif/v6.0.1/esp-idf"
export IDF_TOOLS_PATH="$HOME/.espressif/tools"
export IDF_PYTHON_ENV_PATH="$HOME/.espressif/tools/python/v6.0.1/venv"
export PYTHON="$IDF_PYTHON_ENV_PATH/bin/python"
alias idf.py="$PYTHON $IDF_PATH/tools/idf.py"
```

### Build (per profile)

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh

idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha build
idf.py -B build/bft    -D MOUNT_PROFILE=bft    build
idf.py -B build/monturita -D MOUNT_PROFILE=monturita build
```

`MOUNT_PROFILE` is mandatory: a missing or unknown value fails at configure time.

### Flash (per profile)

```sh
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha -p PORT flash
```

The flash port is the board's USB-Serial-JTAG (a `/dev/cu.usbmodem*` device with an
Espressif MAC-derived name) or the CH343 bridge (`/dev/cu.usbserial*`). The CDC-ACM
protocol port is a separate `usbmodem` device and is **not** the flash port.
Flashing does not need the 12 V rail — only motion does.

To watch the boot log (it prints the selected profile at startup):

```sh
idf.py -B build/nrm_ha -p PORT monitor   # Ctrl+] to exit
```

## Running tests on real mounts

The **serial protocol suite** (`test/proto/`, pytest) drives a physical mount over
USB CDC-ACM. It needs the firmware flashed first, and the **12 V motor rail must be
on** — a USB-only mount enters ERROR and the motion tests fail.

### 1. Build

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha build
idf.py -B build/bft    -D MOUNT_PROFILE=bft    build
idf.py -B build/monturita -D MOUNT_PROFILE=monturita build
```

### 2. Flash

Find the flash port with `ls /dev/cu.*` — the USB-Serial/JTAG or CH343 device
(see [Flash (per profile)](#flash-per-profile)); it is **not** the CDC-ACM
`usbmodem` port.

```sh
# NRM-HA
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha flash
```

```sh
# BFT
idf.py -B build/bft -D MOUNT_PROFILE=bft flash
```

```sh
# Monturita
idf.py -B build/monturita -D MOUNT_PROFILE=monturita flash
```

### 3. Run the serial protocol suite

```sh
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha flash
sleep 10 && make -C test test-cdc
```

```sh
idf.py -B build/bft -D MOUNT_PROFILE=bft flash
sleep 10 && make -C test test-cdc
```

```sh
idf.py -B build/monturita -D MOUNT_PROFILE=monturita flash
sleep 10 && make -C test test-cdc
```

Para monitorear consola :

```sh
idf.py -B build/bft -D MOUNT_PROFILE=bft flash monitor

idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha flash monitor

idf.py -B build/monturita -D MOUNT_PROFILE=monturita flash monitor
```
En otro terminal
```sh
make -C test test-cdc
```


### Host suite (no hardware)

The host harness compiles the production C with RTOS/GPTimer mocked and runs the
regression suite — no board, no ESP-IDF:

```sh
make -C test test-host        # NRM-HA
make -C test/host test-all    # NRM-HA + BFT + Monturita
```

## Project conventions

- Language: **C** (not C++), `snake_case`; macros `UPPER_CASE`
- One `.c` file per use case within each module
- Public API: `module.h` — Internal API: `module_internal.h`
- Function prefix matches module name (`motors_`, `mount_`, …)
- Code and documentation are **always written in English**; the code is the source
  of truth.
- Dependencies: proto → mount → motors (no reverse deps)
