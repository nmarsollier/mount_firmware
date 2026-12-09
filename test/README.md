# Mount test suite

Functional acceptance suite for an equatorial mount against real hardware,
driven through the **CDC-ACM serial protocol**.  One suite validates every mount
profile:

- **NRM-HA** — German equatorial (meridian flip, pier side east/west).
- **BFT** — equatorial fork (no flip, pier side unknown).
- **Monturita** — German equatorial (same board design as NRM-HA, opposite DIR
  polarity from a motor replacement; coarse reduction for development on the bench).

Which tests run is decided by the capabilities the connected mount declares via
`CAPABILITIES` — a test states its requirements with `@pytest.mark.requires(...)`
and `@pytest.mark.geometry(...)` and is skipped when the mount does not satisfy
them.  `profiles.py` holds the per-mount *expected* values, used only to validate
identity and `CAPABILITIES`; every other expectation is derived from
`CAPABILITIES` and the independent oracle in `oracle.py`.

## Structure

```text
test/host/           host harness (no hardware): compiles the production
                     mount/motors/motion/tmc C (motion task, Q28.36 generator,
                     GPTimer step generation) with RTOS/GPTimer/time mocked
  harness.py         ctypes bindings + STEP observability + polling helpers
  host_main.c        harness C entry points (mount/motors/generator exposures)
  host_gptimer.c     GPTimer + GPIO mock (records every STEP transmission)
  tmc_stubs.c        TMC2209 stub (resolution/chopper state)
  test_curve_math.py       Q28.36 math + finite-difference/trajectory oracle
  test_step_generator.py   per-axis generator (finite/velocity/guide)
  test_home_exact.py       HOME exactness (microstep refinement)
  test_microsteps_select.py  selector (pulse budget, powers of two)
  test_peak_selection.py   peak-velocity selection for short/trapezoidal slews
  test_tracking_resolution.py  tracking/guiding resolution selection
  test_tracking_start.py   unified TRACKING command (v4 contract)
  test_move_axis_guide_interaction.py  MoveAxis/PulseGuide interaction (checkpoint 2)
  test_finite_positioning.py  finite-positioning transitions + D18 (checkpoint 3)
  test_control_operations.py  control operations (checkpoint 4): TRACKING_STOP/STOP/PARK/
                              UNPARK/SET_HOME/CONFIG_LIMITS across the five states
  test_slew_admission.py   SLEW admission vs tracking/queue
  test_slew_completion.py  slew destination quantization + completion
  test_slew_duration.py    ramp duration vs the oracle
  test_mount_guard.py      redundant manual-zero guard + guide-rate validation
  test_move_axis_setpoint.py  MoveAxis setpoint semantics
  test_stop_barrier.py     STOP barrier and rest confirmation
  test_profile_contract.py profile scale/polarity/speeds/limits contract
  test_fork*.py            fork coordinate/guide math against an oracle

test/proto/          serial protocol acceptance suite (MOUNT v3 — mechanical only)
  client.py          serial client (framing, request/response, error taxonomy)
  oracle.py          independent oracle (spherical angular distance + slew-time model)
  profiles.py        per-mount expected values (identity + CAPABILITIES validation)
  profile.json       versioned profile (budgets/tolerances)
  conftest.py        fixtures, capability-driven selection, polling/axis helpers,
                     collect_ignore (deferred astronomical v2 tests — see below)
  test_capabilities.py  identity + capabilities (validated against profiles.py)
  test_state.py         snapshot coherence and fields (18-field STATE)
  test_val.py           contract, invalid inputs, exact result codes
  test_csv.py           malformed CSV / structural rejection
  test_trk.py           TRACKING_START/UPDATE/STOP (admitted velocity, displacement)
  test_trk_preserve.py  manual/timed corrections never lose the tracking session
  test_stp.py           STOP and cancellation
  test_man.py           MOVE_AXIS + MOVE_AXIS_RENEW (renewable authorization)
  test_move_axis_continuous.py  quantitative continuous-MoveAxis executor
  test_gui.py           PULSE_GUIDE (signed timed correction)
  test_guide_effect.py  PULSE_GUIDE displacement ≈ velocity × duration
  test_phd_calibration.py  mechanical signed-correction sequence
  test_prk.py           PARK / UNPARK
  test_ref.py           SET_HOME origin / SLEW_TO(0,0)
  test_limits.py        CONFIG_LIMITS (apply / restore / reject / enforcement)
  test_actions.py       SLEW_TO + SLEW_AND_TRACK
  test_session.py       long mixed mechanical session
  test_position_diagnostic.py  degrees-based physical-position diagnostic
  test_nvs_write.py     NVS/FLASH write validation (opt-in)

Deferred astronomical v2 tests (`test_cfg.py`, `test_got*.py`, `test_mer.py`) are
preserved on disk but excluded from collection via ``conftest.py`` ``collect_ignore``:
site/time, sidereal time, astronomical GOTO, meridian flip, pier side, guide directions and
tracking modes moved to the gateway (D06/D07/D08/D34) and are covered by the Go ASTRO01.6
geometry / tracking-rate / guide-direction tests plus ASTRO01.7.6/1.8 integration.
```

## Requirements

- An NRM-HA, BFT or Monturita board connected over USB, flashed with the firmware
  (CDC-ACM).  The suite auto-detects the serial port by USB VID/PID and the
  profile from `CAPABILITIES`.
- Python 3 + `pytest`.

```sh
python3 -m pip install pytest
```

## Running

```sh
make -C test test-host     # host harness (no hardware, compiles production C)
make -C test test-cdc      # serial protocol suite (auto-detect profile)
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha   # NRM-HA only (verify identity)
make -C test test-cdc NRM_TEST_PROFILE=bft      # BFT only (verify identity)
make -C test test-cdc NRM_TEST_PROFILE=monturita # Monturita only (verify identity)
make -C test test-cdc-all  # common + NRM-HA + BFT + Monturita (requires all three)
make -C test flash         # flash the firmware
```

Manual equivalent:

```sh
cd test/host
python3 -m unittest discover -s . -v    # host harness

cd test/proto
python3 -m pytest -q            # the whole suite (auto-detect profile)
NRM_TEST_PROFILE=bft python3 -m pytest -q   # BFT only
python3 -m pytest --lf          # only the ones that failed last time
python3 -m pytest test_trk.py   # one family
python3 -m pytest -k "park"     # by name
```

`test-cdc-all` runs the three suites in sequence and stops at the first failure,
so it reports success only when *all three* mounts ran.  With `NRM_TEST_PROFILE`
set, the suite aborts if the connected device reports a different `device_id`.

The host harness runs the *production* mount/motors/motion/tmc C — the motion
task, the Q28.36 trajectory generator and the GPTimer step generation — with only
RTOS, time and the GPTimer/GPIO peripherals mocked.  It observes the actual STEP
transmissions per axis (not a stub that fakes movement), so a suppressed DEC
output that still ACKs `ok` makes the nominal sequence fail.  It requires only
`cc` and Python 3 (no ESP-IDF, no board).


## Skill

There is a project skill, **`nrm-test`** (`.claude/skills/nrm-test/SKILL.md`),
that encapsulates this whole workflow: how to run the suite, how to recover the
board when the serial link is down, how to diagnose a failure (transport vs
device vs assertion, serial capture for crashes) and how to fix it without
weakening the test expectations.

In Claude Code, invoke it with:

```
/nrm-test
```

or just ask to "run the tests and fix any failure" and the skill triggers by its
description.

## Results

- Tests are skipped only when the connected mount does not declare the required
  capability or geometry (`@pytest.mark.requires` / `geometry`) — a legitimate
  deselection, never a way to hide an unimplemented feature.  What cannot be
  exercised over the protocol (encoder, camera, power bench, N.I.N.A.) stays out
  of the automated suite and is neither declared passed nor pending.
- Each case uses an independent oracle (angular distance, slew-time ramp model)
  for the reported position and duration, not the value of the protocol itself.

## Profiles

- `profiles.py` is the per-mount *expected* values (identity, geometry,
  mechanical scale, speeds, ramp, limits).  It is read only by the `profile`
  fixture and `test_capabilities.py` to validate what the firmware declares —
  a wrong value there fails the suite instead of shifting the assertions.
- `profile.json` is the versioned run profile (serial port, tolerance budgets).
  `null` fields block the tests that use them; a pending value is not a PASS.
  `budgets.reported_position_deg` is the tolerance for the reported position
  (not physical pointing).
