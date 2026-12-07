# ASTRO01.7.1 — GEN_FAULT_EMISSION_DELAY investigation (E444–E448)

**Status:** resolved — E444 diagnostic, E447 virtual clock and E448 deterministic
emission-delay coverage implemented and owner-validated (host 213/213 NRM-HA, 213/213
BFT, 207+6 skips Monturita; zero failures; PROTO01 green). No production file changed.
**Reference date:** 2026-12-06.
**Parent:** `ASTRO01_AUDIT.md` (revision 23), `docs/PRODUCT_AND_ARCHITECTURE.md`.

This document analyses the intermittent `GEN_FAULT_EMISSION_DELAY` observed in the NRM-HA
host suite, the validity of the `fault_reason` diagnostic, and the host timing correction.
Production code is frozen for this investigation: no change under `main/`, no production
configuration change, no `mount_panel` change.

---

## 1. Owner-reported results

Two NRM-HA host runs (no BFT/Monturita; `test-all` stopped during NRM-HA):

- First run: **210/210 passed** (168.052 s).
- Second run (inside `test-all`): **207 passed, 3 failed** (214.677 s). The failures:

  1. `test_no_fine_correction_when_primary_is_exact` — `ra_steps=64`.
  2. `test_negative_slew_lands_on_grid_reachable_destination` — `ra_steps=-1038944`.
  3. `test_config_during_slew_then_tracking_restore` — `ra_steps=2528`, `dec_steps=7680000`.

  All three reported `status=4 mres=8 fault=1 fault_reason=1 uncertain=0 tracking=0`,
  i.e. `GEN_FAULT_EMISSION_DELAY`. PROTO01 passed (153 + 66 checks, 11 client tests).

The failures are intermittent (210/210 in one run, 207/210 in the next), which points to
a timing/scheduling cause, but does **not** by itself establish the root cause.

---

## 2. Current host temporal architecture

**Time sources (the only ones):**

| Source | Where | Nature |
|---|---|---|
| `esp_timer_get_time()` | `test/host/host_time.c:10-14` | `CLOCK_MONOTONIC` in µs (real clock) |
| `usleep()` (POSIX) | `host_gptimer.c` (20 µs), `host_time.c:16-18` (`esp_rom_delay_us`), `host_rtos.c:203-207` (`vTaskDelay`) | best-effort sleep (≥ requested) |
| `pthread_cond_timedwait` + `CLOCK_REALTIME` | `host_rtos.c:19-26,78-94,182-201` | semaphores / `ulTaskNotifyTake` |

**Time consumers:**

- `gen_timer_isr` (`motors_step_generator_hw.c:133-237`): computes `elapsed` from
  `esp_timer_get_time()` **in the emission phase only** (it toggles `s_phase`); calls
  `gen_axis_step`; detects finite-move finish and faults.
- `gen_emit_pulse` (`:103-122`): uses `esp_timer_get_time()` for the electrical minimums
  (2 µs HIGH/LOW/setup/hold).
- `coordinator_finalize` (`motors_motion_task.c`): uses `esp_timer_get_time()` for the
  "stuck" diagnostic (log after 60 s of continuous running).
- `motors_wait_generator_rest` (`motors_motion_task.c:52-60`): bounded loop with
  `vTaskDelay(1 ms)` (real `nanosleep`).

**Interaction (verified):**

1. `gptimer_thread` (`host_gptimer.c:24-29`) is a pthread that loops `usleep(20)` then
   calls `gen_timer_isr`.
2. `gen_timer_isr` computes `elapsed = (esp_timer_get_time() − s_last_emit_us) /
   GEN_EMIT_US`, accumulating the remainder in `s_frac_us` (`:155-159`).
3. `elapsed` is therefore the **real wall-clock** emission-phase interval in 25 µs units.

**Interrupt vs emission cadence:**

- Real ESP32: GPTimer at `GEN_TIMER_HZ = 80000` (12.5 µs interrupt period); `gen_timer_isr`
  toggles `s_phase`, so the emission opportunity is every **25 µs**; nominal `elapsed` ≈ 1.
- Host: `gptimer_thread` sleeps 20 µs, so the emission opportunity is every ~40 µs;
  nominal `elapsed` ≈ 1-2. The mock conflates the 12.5 µs interrupt cadence and the 25 µs
  emission cadence into one best-effort `usleep(20)`.

---

## 3. Fault lifecycle and diagnostic validity (E444) — implemented

The full fault lifecycle was inspected before implementing the diagnostic.

**Confirmed source facts:**

- `capture_fault()` (`motors_step_generator_hw.c:84-98`) keeps the **first** fault
  (`if (s_fault_captured) return`), sets `s_fault_captured = true`, `s_fault_capture.reason`.
- `gen_hw_fault()` (`:333-339`) returns the **active** latch `s_fault`.
- `gen_hw_fault_reason()` (`:342-348`) returns `s_fault_capture.reason` **unconditionally**.
- `gen_hw_clear_fault()` (`:351-357`, called by `host_reset`) resets `s_fault`,
  `s_fault_captured` and `s_fault_notified`, but **not** `s_fault_capture.reason` nor
  `s_fault_logged`.
- `gen_hw_enter_error()` (`:411-418`) sets `s_error = true` and stops both axes, but does
  **not** clear `s_fault` nor `s_fault_capture`.
- The coordinator (`motors_motion_task.c`, `motors_motion_task_run`) runs
  `if (gen_hw_fault()) { gen_hw_log_fault(); motors_enter_hardware_fault("generator fault"); }`
  on every wake; `motors_enter_hardware_fault()` sets `s_hardware_fault`, status `ERROR`
  and `gen_hw_enter_error()`, leaving `s_fault` and `s_fault_capture` intact.

**Answers to the E444 questions:**

1. **Can `gen_hw_fault_reason()` return a historical capture?** Yes — `s_fault_capture.
   reason` is not cleared by `gen_hw_clear_fault()`, so after a host reset it holds the
   previous fault's reason.
2. **Does the active generator fault remain available at STATUS_ERROR?** Yes — `s_fault`
   is latched by the ISR and never cleared by `motors_enter_hardware_fault`/`gen_hw_enter_error`,
   so `gen_hw_fault()` is still true when status is `ERROR`.
3. **Can separate reads of active fault and captured reason be misleading?** Yes — reading
   `fault_reason` without the active latch can present a stale capture (from a prior test
   or a non-generator fault) as if it were the current generator fault.
4. **Can fault injection contaminate subsequent tests?** The TMC injection
   (`s_microsteps_fail`) is reset by `host_tmc_reset()`, so the injected *behavior* does not
   leak. But the generator `s_fault_capture.reason` is **not** reset, so a stale capture can
   contaminate the *diagnostic* reading across tests.

**Implemented change (host only, minimal):** `host_gen_fault()` wraps the existing
`gen_hw_fault()` (active latch), with a Python binding, and `Harness.state_summary()` now
reports three distinct quantities: `fault` (motors-layer latch), `gen_fault` (active
generator latch) and `fault_reason` (captured generator reason). A reader interprets
`fault_reason` as current only when `gen_fault == 1`. No production fault handling was
changed, and no additional diagnostic infrastructure was introduced.

Files: `test/host/host_main.c`, `test/host/harness.py`.

---

## 4. Causal mechanism (E445/E446) — corrected

**CONFIRMED by source:**

- Threshold: `GEN_MAX_RECOVERY_TICKS = 200` × `GEN_EMIT_US = 25 µs` = **5 ms**
  (`motors_step_generator_hw.c:37`, `:163`).
- `elapsed` is computed from `esp_timer_get_time()` (real `CLOCK_MONOTONIC`), while the
  ISR cadence is a best-effort pthread (`usleep(20)`).

**CONFIRMED by owner observation:** the three failures report `fault_reason=1`
(`GEN_FAULT_EMISSION_DELAY`), `mres=8` (primary phase), `fault=1` (motors layer).

**CORRECTED claim (E446):** the previous revision stated that `GEN_FAULT_EMISSION_DELAY`
is *"exclusively a host artifact"* and that real ESP32 execution *"always produces an
elapsed value of one or two ticks"*, and that critical sections *"cannot contribute"*.
Those statements were unsupported and are withdrawn:

- `GEN_FAULT_EMISSION_DELAY` is a **legitimate production safety contract**, not a host
  artifact. The REF02 cache-safe contract (`motors_step_generator_hw.c:73-77, 249-253`)
  copies the ISR-used GPIO data to DRAM precisely because *"a FLASH write/erase would
  stall"* the CPU; a CPU stall during FLASH cache disabling can delay the ISR by
  milliseconds, which is exactly the scenario the 5 ms recovery ceiling protects against.
- Real ESP32 `elapsed` is *normally* ~1-2 ticks, but it **can** spike during a FLASH
  cache disable (or other CPU stall); "always 1-2 ticks" is therefore wrong.
- Long critical sections / interrupt-disabled regions **can** contribute to emission
  delays on the target. The host's short critical sections do not explain a 5 ms delay,
  but the absolute "cannot contribute" claim is wrong.

**Distinction to preserve:**

- The **protection mechanism** (5 ms ceiling, `GEN_FAULT_EMISSION_DELAY`) is a real
  production contract and must not be weakened or removed.
- The **triggering path observed in the host** is different from the production path: the
  production path is a CPU stall (e.g. FLASH cache disable); the host path is the pthread
  timer mock falling behind the real clock under OS scheduling.

**HYPOTHESIS (unconfirmed, needs measurement):** the host's >5 ms delay is produced by
pthread preemption under CPU contention (three threads — test, coordinator, gptimer —
plus `wait_status` polling every 10 ms). This is not yet measured, and is **not** the same
as a production defect.

**Secondary factor (fact, host-vs-target difference):** `portMUX_TYPE` is a
`pthread_mutex_t` on the host, not a spinlock (`test/host/stubs/freertos/FreeRTOS.h:14-21`);
`gen_timer_isr` can therefore **block** on `s_lock` if another thread holds it. The host
critical sections are short, but this is a recorded semantic difference, not proof that
they are harmless.

---

## 5. Solution alternatives (E445/E447)

| Option | What changes | Consequence | Viable |
|---|---|---|---|
| **A. Decoupled virtual clock** | `esp_timer_get_time()` returns a virtual µs clock advanced by the simulated ISR cadence (e.g. `GEN_EMIT_US` per emission phase), instead of `CLOCK_MONOTONIC`. | `elapsed` becomes deterministic (≈1), removing scheduling-induced EMISSION_DELAY. Affects `gen_emit_pulse` (electrical minimums), the "stuck" log and `motors_wait_generator_rest`. | Preferred (see §6). |
| **B. Longer mock period** | `usleep(20)` → `usleep(1000..2000)`. | Lower relative scheduling sensitivity, but a >5 ms delay still exceeds the ceiling and it slows the suite. | Partial. |
| **C. Fixed `elapsed` on host** | Force deterministic `elapsed` in `gen_timer_isr`. | "Artificially limiting elapsed to hide delays" → **forbidden**. | No. |
| **D. Deterministic stepping** | Replace the pthread with a loop calling `gen_timer_isr` N times. | Breaks test/coordinator/gptimer concurrency and the real-time phase model. | No. |

---

## 6. Deterministic host timing evaluation (E447)

**Guidance applied:** prefer correcting an existing mechanism over a new simulation
architecture. Option A is a *correction of the existing `esp_timer_get_time()` mechanism*,
not a new scheduler or event framework.

**Timing contract to preserve:**

- GPTimer frequency 80 kHz → nominal interrupt period **12.5 µs**.
- Emission opportunity period **25 µs** (alternating emission/cleanup phases).
- `esp_timer_get_time()` returns integer microseconds.
- Recovery interval **5 ms** (200 ticks) — must stay as a testable contract.

**Interrupt vs emission cadence (resolved):** `gen_timer_isr` computes `elapsed` only in
the emission phase, so the quantity that matters for the recovery ceiling is the
**emission-phase interval** (nominal 25 µs), not the raw interrupt interval (12.5 µs). The
current mock drives both from one `usleep(20)`; a virtual clock should advance by
`GEN_EMIT_US` per **emission phase** (or equivalently `GEN_EMIT_US/2` per raw ISR call if
the mock keeps toggling `s_phase` every call).

**Impact of a virtual clock on each consumer:**

- `gen_timer_isr` `elapsed`: deterministic (≈1) → no spurious EMISSION_DELAY.
- `gen_emit_pulse` electrical minimums (2 µs): a 25 µs virtual step still exceeds 2 µs, so
  the HIGH/LOW/setup/hold guards behave as "one step apart" — acceptable for the host,
  where `gpio_set_level` is a recording mock.
- `coordinator_finalize` "stuck" log (60 s): becomes virtual-time based; the log is stubbed
  in the host (`esp_log.h` `if (0)`), so no observable effect.
- `motors_wait_generator_rest` (`vTaskDelay` real 1 ms × 200): this uses the **real** RTOS
  delay, not `esp_timer_get_time()`, so it keeps real wall-clock semantics. This is the one
  place where "simulated motion time" and "real wait time" must be kept distinct — a
  virtual clock must not shorten or lengthen the rest-confirmation bound.

**Localized correction vs full virtual clock:** a minimal correction is to make the
gptimer mock advance a shared virtual µs counter by `GEN_EMIT_US` per emission phase and
have `esp_timer_get_time()` return that counter; `CLOCK_MONOTONIC` would still back the
RTOS waits. This keeps clock monotonicity (the counter only advances), keeps reset simple
(reset the counter in `host_reset`), preserves trajectory timing (the generator advances by
the same tick count), and removes the accidental OS-scheduling coupling.

**Not yet implemented** (owner approval required before changing the host timer).

---

## 7. Temporal safety coverage (E448)

**Confirmed:** `test_no_burst_on_delay`, `test_debt_limit_no_emission` and
`test_overflow_fault` (`test/host/test_step_generator.py`) are **pure-layer** tests: they
compile `motors_curve.c` + `motors_step_generator.c` with `step_generator_driver.c`, and
drive `gen_axis_step` with controlled `elapsed` and `max_pending`. They do **not** include
`motors_step_generator_hw.c`, so they do **not** exercise the production ISR path that
raises `GEN_FAULT_EMISSION_DELAY` (`gen_timer_isr`, `:163-169`). There is currently **no**
direct test of the production emission-delay protection.

**Proposed minimum deterministic test mechanism (not implemented):** once deterministic
timing (a virtual clock) exists, add a test-only fast-forward hook (e.g.
`host_advance_us(6000)`) that moves the virtual clock forward, so a test can
deterministically inject an emission delay into `gen_timer_isr`. The proposed coverage
must verify:

- Normal behavior below the recovery threshold (`elapsed < 200` → no fault).
- Correct behavior at the threshold (`elapsed == 200` → no fault; the check is `> 200`).
- Fault generation above the threshold (`elapsed > 200` → `GEN_FAULT_EMISSION_DELAY`).
- Correct fault reason (1).
- Global stop of both axes (`gen_axis_stop` on both).
- No unintended pulse emission after fault detection.
- Preservation of executed positions.
- Correct propagation to the motor layer (`motors_enter_hardware_fault` → status `ERROR`).

This would exercise the production HW path directly (no reimplementation of the algorithm
inside a test), with deterministic `elapsed`.

---

## 8. Minimal solution proposal and affected files

**Implemented (this iteration, E444 only):**

- `test/host/host_main.c` — `host_gen_fault()` wrapper.
- `test/host/harness.py` — `host_gen_fault` binding and `state_summary()` extension.

**Proposed (E445/E447, pending owner approval):**

- `test/host/host_time.c` — virtual µs clock (or expose a host clock the gptimer mock
  advances); keep `CLOCK_MONOTONIC` for the RTOS waits.
- `test/host/host_gptimer.c` — advance the virtual clock by `GEN_EMIT_US` per emission
  phase (or `GEN_EMIT_US/2` per raw ISR call).
- `test/host/host_main.c` — reset the virtual clock in `host_reset`; add the
  `host_advance_us()` fast-forward hook for E448.

**Recommended next implementation (justified):** re-run the three failing tests in
isolation with the E444 diagnostic first. If they now report `gen_fault=1 fault_reason=1`,
the generator path is confirmed and the next step is the E447 virtual clock (owner
approval first), followed by the E448 deterministic emission-delay test. If they report
`gen_fault=0`, the fault is a motors-layer fault and the investigation must shift to the
motors-layer reason (currently invisible — see §9).

---

## 9. Remaining uncertainties and owner-side validation

**Uncertainties:**

- The host's >5 ms delay has not been measured; pthread preemption is a hypothesis.
- The motors-layer fault reason string is invisible in the host (`esp_log.h` stubs
  `if (0)`); if `gen_fault=0`, the actual motors-layer reason needs a further
  (minimal) instrumentation to expose the last `motors_enter_hardware_fault` string.

**Exact owner-side commands (existing host harness):**

```sh
# Rebuild the host library, then run the three failures in isolation with the new diagnostic.
cd test/host && make build
NRM_TEST_PROFILE=nrm_ha python3 -m unittest -v \
  test_fine_positioning.FinePositioningTests.test_no_fine_correction_when_primary_is_exact \
  test_slew_completion.SlewCompletionTests.test_negative_slew_lands_on_grid_reachable_destination \
  test_tracking_resolution.TrackingResolutionTests.test_config_during_slew_then_tracking_restore

# Full NRM-HA host suite.
make -C test/host PROFILE=nrm_ha test

# All three profiles (requires the compiled libraries; stops at first failure).
make -C test/host test-all
```

---

## 10. Implemented correction (E447/E448)

**New owner-confirmed evidence:** `test-all` reproduced the failure on **BFT** —
`test_peak_selection.test_short_triangular_slew_selects_finer_resolution` failed waiting
for `_slew_resolution(0.5, 4.0)` with `status=4 ra_steps=1076510 dec_steps=0 mres=16
fault=1 gen_fault=1 fault_reason=1 uncertain=0 tracking=0` — i.e. the E444 diagnostic now
confirms the active generator fault and `GEN_FAULT_EMISSION_DELAY` on both NRM-HA and BFT.

**Selected correction (host only):** a virtual clock advanced by the gptimer mock in
lockstep with the configured GPTimer alarm period. This corrects the mock's two
deficiencies: it ignored `gptimer_new_timer(config)`/`gptimer_set_alarm_action(config)`,
and it drove the ISR from `usleep(20)` against the real `CLOCK_MONOTONIC`.

- `test/host/host_time.c` — `esp_timer_get_time()` now returns a virtual clock held as an
  atomic integer timer-tick counter (`1/resolution_hz` seconds), so fractional periods
  (12.5 µs at 80 kHz) are exact with no cumulative drift; `host_time_set_resolution`,
  `host_time_advance_ticks` and `host_time_advance_us` control it.
- `test/host/stubs/esp_timer.h` — declares the host-only clock control.
- `test/host/host_gptimer.c` — reads `resolution_hz`/`alarm_count`, advances the virtual
  clock by `alarm_count` ticks per ISR, and yields `usleep(5)` (was 20) between calls.
- `test/host/host_main.c` + `test/host/harness.py` — `host_advance_us(us)` fast-forwards
  the simulated clock to inject a deterministic emission delay.

**Simulated vs real time:** the clock advances `alarm_count` ticks (12.5 µs) per ISR call,
so the nominal emission cadence is 25 µs and `elapsed` is exactly 1 per emission — the
production `GEN_FAULT_EMISSION_DELAY` (200-tick ceiling) is no longer triggered by OS
scheduling. A `usleep(5)` yield keeps the simulated motion near/above 1× real time
(roughly `12.5 µs / (5 µs + ISR work)`), so the existing 30 s slew timeouts are preserved
without adjustment. An OS scheduling delay only slows the simulated motion — it never
faults — and the `s_frac_us` accumulator stays at zero because each emission advances
exactly 25 µs. The clock is monotonic and never reset by `host_reset` (matching the prior
real-clock behaviour), so a reset cannot produce a negative `elapsed`.

**Deterministic safety coverage (`test/host/test_emission_delay.py`):** three tests drive
the production `gen_timer_isr` path with a deterministic injected delay:
`test_below_recovery_ceiling_no_fault` (4000 µs), `test_at_boundary_no_fault` (4975 µs,
elapsed ≤ 200), and `test_above_recovery_ceiling_fault` (8000 µs), which asserts the
`GEN_FAULT_EMISSION_DELAY` capture, the motors-layer ERROR propagation, position
preservation, and that no STEP is emitted after the fault latches. The pure generator
tests (`test_no_burst_on_delay`, `test_debt_limit_no_emission`, `test_overflow_fault`) are
unaffected (they compile `motors_step_generator.c` standalone, without the HW layer or the
host clock).

**Remaining limitations:** the injection is deterministic, not phase-dependent: an
injection of `us` µs yields exactly `elapsed = (us + 25) / 25` at the next emission phase
(the injected time plus the 25 µs nominal emission period), because the virtual clock
advances one timer tick per ISR with exact fractional handling. `4975 µs` therefore
yields exactly 200 elapsed ticks (the largest non-faulting value), and `5000 µs` yields
201 (the smallest faulting value). The correction is host-only and does not touch
production timing or safety thresholds.

## Conclusion

- **E444 (implemented):** the host diagnostic now distinguishes the motors-layer fault,
  the active generator fault and the captured generator reason, reusing `gen_hw_fault()`
  with no new infrastructure.
- **E445/E446 (analysis, corrected):** `GEN_FAULT_EMISSION_DELAY` is a real production
  protection (against CPU stalls such as FLASH cache disabling); the host triggering path
  is the pthread timer mock falling behind the real clock. The earlier "exclusively host
  artifact" / "always 1-2 ticks" / "critical sections cannot contribute" claims are
  withdrawn and replaced by qualified statements distinguishing confirmed source behavior,
  owner-observed evidence and unconfirmed hypotheses.
- **E447 (design):** the preferred correction is a virtual clock advanced by the simulated
  emission cadence, keeping `CLOCK_MONOTONIC` for the RTOS waits; not implemented.
- **E448 (design):** the three temporal tests are pure-layer and do not cover the
  production emission-delay path; a deterministic fast-forward test is proposed, not
  implemented.

No test, build, script, Git operation, flash, or hardware access was performed. E443 and
ASTRO01.7.1 remain open, pending owner validation and explicit approval before any host
timing change.
