# PCNT01 — STEP pulse verification and tracking-precision diagnostic

Normative specification for the independent step-diagnostic (firmware-owned). The diagnostic is
read-only: it verifies that the physical STEP pulse stream matches what was commanded, and reports
discrepancies for an external host to act on. It never alters velocity, corrects position, stops
the mount, or disturbs STEP timing.

## 1. Objective

The firmware emits STEP pulses from a GPTimer ISR with no independent evidence that the physical
pulse stream matches the command. A clock error, an emission-timing bug, a wiring fault or a lost
pulse is invisible today. PCNT01 adds a PCNT-based cross-check of three per-axis references,
exposed over the wire for independent host verification.

## 2. Hardware

The feedback is physical: the STEP output of each axis is wired back to a PCNT input GPIO over an
external connection (no internal loopback, no DIR signal).

| Axis | PCNT input GPIO |
|---|---|
| RA  | GPIO41 |
| DEC | GPIO42 |

Each axis uses one dedicated ESP32-S3 PCNT unit. The unit counts rising edges only
(`POSEDGE` increase, `NEGEDGE` hold), with no control/level signal (`level_gpio_num = -1`, level
action `KEEP`). The count is unsigned — every pulse is counted positively regardless of direction.

The hardware counter **resets to zero** when it reaches its high/low limit (it does not wrap at the
16-bit boundary). The unit therefore uses the driver's native overflow accumulation: `accum_count`
with watch points on the largest 16-bit limits (`SHRT_MIN`/`SHRT_MAX`), followed by
`pcnt_unit_clear_count()` so the watch points take effect immediately, so `pcnt_unit_get_count`
returns a 32-bit accumulated count and the driver ISR fires as rarely as possible. No per-pulse
interrupt is used.

The feature is gated by `MountProfile.stepcheck_enabled`, which controls **only** the PCNT
peripheral and the physical pulse measurement (counter B). Enabled for H300 only; `bft` and
`monturita` have it disabled until their physical feedback exists. When disabled, PCNT is not
initialised and not queried, but the mathematical reference (counter A emitted and counter C
expected) still runs in every profile — a missing bridge never disables the A−C mathematical
cross-check; it only marks counter B (detected) unavailable (the −1 sentinel on the wire).

## 3. Three references (per axis)

- **A — emitted** (physical pulses the generator considers emitted): a `uint32_t` counter in the
  generator ISR, incremented exactly once per physical rising edge in `gen_emit_pulse`, independent
  of direction, velocity, microstepping and motion mode. The only ISR change is that one 32-bit
  increment. Active in every motion mode (Fine, High, SlewTo, PulseGuide).
- **B — detected** (physical pulses counted by PCNT): the PCNT unit's accumulated 32-bit count
  (native `accum_count`).
- **C — expected** (theoretical physical pulses): a fractional reference computed outside the ISR,
  from the commanded velocity and the mechanical/microstep scale, only during constant-velocity Fine
  motion. It never reuses the generator's accumulators.

A and B are extended to `uint64_t` by unsigned modular arithmetic (`cur - prev`) at each ~1 s tick;
C is a `double` accumulated over valid periods only. A failed PCNT read contributes no delta (never
a fictitious increment).

## 4. Measurement periods

- **~1 s tick** (driven by the existing runtime loop, `stepcheck_tick`): read A and B coherently,
  extend them, and record the absolute B−A emission discrepancy (all modes). While an axis is in a
  valid constant-velocity Fine state, also accumulate C and the matching emitted/detected deltas.
- **60 s / 600 s / session windows**: evaluated by the host differencing two samples. A and B are
  cumulative and never reset; the valid-period accumulators (`expected`, `emitted`, `detected`,
  `elapsed_us`) are also never reset but advance only over valid periods. The `valid` flag marks
  whether a window was continuously measuring.

## 5. Validity and invalidation

C (and the valid-period emitted/detected/elapsed) advance only while an axis is in a valid measuring
state; A and B advance in every mode. A valid state requires all of:

- `status == TRACKING`, `active_config == Fine`,
- no timed correction (PulseGuide) and no manual correction (MoveAxis) on the axis,
- a nonzero commanded velocity, settled to the instantaneous executed velocity,
- the commanded velocity and direction unchanged since the window opened.

Two mechanisms guarantee a window is only marked valid when the conditions held for the WHOLE
interval:

- **Instantaneous predicate** at each tick (the snapshot's status/config/velocity/corrections).
- **Measurement epoch**: the motors layer bumps a monotonic counter on any continuous-session
  component change (guide arm, base/manual change). The tick compares the epoch to the previous
  tick's; a change invalidates the window, catching a short guide that started and finished within
  one sample interval.

Any change invalidates the window (`STEPCHECK_VALID_INVALIDATED`); a fresh window re-opens when the
conditions hold again, keeping the cumulative counters.

## 6. Protocol exposure — `19 STEP_CHECK` (read, additive)

Request `19,<id>`; response `19,<id>,0,<available>,` then per axis (RA, DEC), in order:

`<valid>,<elapsed_us>,<expected>,<emitted_valid>,<detected_valid>,<emitted_total>,<detected_total>`

Raw counters only — no derived data is transmitted (the host computes every frequency and relative
error from these).

- `available` — enum 0/1: the PCNT **physical detection** is available (profile `stepcheck_enabled`
  and PCNT init success).  When 0, the detected counters are the −1 sentinel; the mathematical
  counters (expected/emitted) are still present.
- `valid` — enum 0 none / 1 measuring / 2 invalidated.
- `elapsed_us` — uint64 monotonic µs of valid measuring time.
- `expected` — float 6 decimals, reference C (fractional, valid periods).
- `emitted_valid` — int64, A over valid periods.
- `detected_valid` — int64, B over valid periods; **−1 when `available` is 0**.
- `emitted_total` — int64, absolute A (every motion mode, never reset).
- `detected_total` — int64, absolute B (every motion mode, never reset); **−1 when `available` is 0**.

`expected`, `emitted_valid` and `detected_valid` are all over the SAME valid period, so the host's
three evaluations are coherent: **A−C** (`emitted_valid − expected`, generation error), **B−A**
(`detected_valid − emitted_valid`, emission error over the window) and **B−C** (`detected_valid −
expected`, total error).  The absolute B−A across every mode is `detected_total − emitted_total`.
The host's independent expected-frequency check uses `expected_hz == |v|·3600 / fine_resolution_arcsec`
from CAPS, so the host and firmware never share the same clock-derived arithmetic.  The command is
additive: the wire version stays 6; a client treats an old firmware's `INVALID_REQUEST` on id 19 as
"not available".

## 7. Precision and limitations

- `expected_hz` carries the profile's 32-bit scale precision (`full_step_deg` is a `float`), matching
  the existing pulse-budget formula.
- Pulse quantization (integer pulses vs the fractional reference) and transient read-concurrency
  (a pulse emitted between the A and B reads) bound the instantaneous discrepancies; only sustained
  discrepancies over a window are meaningful.
- The ~1 Hz tick quantizes the raw counter reads: an independent host-clock measurement over a
  window carries ~2 s / window of uncertainty, so sub-1 % characterization needs a ≥ 600 s window,
  while the firmware's own `elapsed_us`-based `err_rel` is exact at any window length.
- The diagnostic is non-essential: a PCNT init failure disables it (`available = 0`) and never faults
  the mount.
- No automatic correction, no stop, no velocity/position adjustment — diagnosis only.

## 8. Tests

- Host pure-math (`test/host/test_stepcheck_math.py`): 32-bit wrap (including deltas > 16 bits), the
  expected frequency, fractional precision, signed relative error, ±0.1 %/0.5 %/1 % drift and
  no-drift, and the measuring predicate (config/guide/manual/direction/transition).
- Host integration (`test/host/test_stepcheck.py`): the mathematical A−C reference reconciles in
  every profile (with or without PCNT); a Fine sideral session reconciles A≈B (exact) and C≈A
  (quantization) when PCNT is present; guide/stop invalidate the window; a transient guide (shorter
  than the sample interval) still invalidates via the epoch.
- Protocol (`test/proto_unit/test_dispatch.c`): STEP_CHECK wire contract.
- CDC (`test/proto/test_stepcheck.py`): hardware validation authored for the owner — independent
  expected frequency from `expected_profile`, the exact `err_rel` check (<0.5 %), a host-clock
  cross-check, and a configurable window for 600 s quantitative runs.
