# ASTRO01.7.2 — Unified continuous tracking: implementation preparation

**Status:** analysis and planning only — no production code or test change.
**Reference date:** 2026-12-07.
**Parent:** `ASTRO01_AUDIT.md` (revision 23), `docs/PRODUCT_AND_ARCHITECTURE.md`.

This document prepares the second mechanical increment of ASTRO01.7: one unified
continuous velocity mechanism supporting independent signed base velocities and additive
manual and timed corrections, per the approved target

```
effective_velocity = base_velocity + manual_velocity + timed_velocity
```

It distinguishes **confirmed findings** (source), **approved contracts** (D01–D37) and
**implementation proposals**. It does not reopen approved decisions and does not
implement anything.

---

## 1. Current continuous-motion implementation inventory (confirmed)

MOUNT v2 implements **three separate continuous-motion mechanisms**, each with its own
admission, MRES selection and generator publication:

### 1.1 Tracking — base velocity, RA-only, constant

- Entry: `motors_start_tracking(mode)` (`motors_start_tracking.c:6`) →
  `motors_motion_tracking(mode)` (`motors_motion_task.c:498-529`).
- `tracking_begin(mode)` (`:235-245`) selects MRES from
  `need = fmax(tracking_rate + guides.ra, guides.dec)`; `tracking_publish(mode)`
  (`:248-268`) loads `gen_hw_load_velocity(RA, rate)` and `gen_hw_load_velocity(DEC, 0.0)`
  and sets `ra_speed = rate`, `dec_speed = 0`, status `TRACKING`.
- The base rate is **constant per mode** — `motors_get_tracking_speed(mode)`
  (`motors_get_tracking_speed.c:9-16`) returns `TRACKING_SPEED_*_DPS`; DEC base is always
  zero. Tracking is a special maintained session (`MOTORS_STATUS_TRACKING`).

### 1.2 MoveAxis — manual velocity, both axes, replaces tracking

- Entry: `motors_set_move_axis_speed(ra, dec)` (`motors_move_axis_speed.c:21-42`) →
  all-zero → `motors_move_axis_stop()`; otherwise `motors_motion_move_axis(ra, dec)`.
- `motors_motion_move_axis` (`motors_motion_task.c:590-611`) and `move_axis_apply`
  (`:533-587`): on a new session it **saves the active tracking** (`motors_saved_tracking`),
  sets status `SLEWING`, stops, and selects MRES from `MOTORS_MOVE_AXIS_MRES_DPS = 3.0`
  (`motors.h:83`), StealthChop. It then loads `gen_hw_load_velocity(RA, ra_speed)` /
  `(DEC, dec_speed)`.
- Single-axis update: `motors_motion_move_axis_rate` (`:614-…`) atomically reads the other
  axis, and finalizes when both are zero.
- Session state: `motors_manual_move`, `motors_move_axis_ra_dps/dec_dps`,
  `motors_saved_tracking` (`motors_move_axis_speed.c:13-17`, `motors_admission.c`).
- `motors_manual_finish` (`motors_stop.c:103-125`) stops, publishes READY, and restores the
  saved tracking via `motors_tracking_restore`.

### 1.3 PulseGuide — timed correction, per axis

- Entry: `motors_pulse_guide_start(axis, offset_dps, duration_ms)`
  (`motors_pulse_guide.c:7-18`) → `motors_motion_guide` (`motors_motion_task.c:672-761`).
- `motors_motion_guide` selects a per-guide MRES, checks the composed budget, loads a zero
  velocity on an idle axis, and `arm_guide` (`:114-123`) → `gen_hw_guide`.
- Timed replacement/expiry is in the generator's `curve_guide_t` (`motors_curve.h:113-136`,
  `motors_step_generator.c:124-129`): a new guide **replaces** the prior on that axis; on
  expiry `curve_guide_consolidate` removes only its contribution; no queue.
- The coordinator parks expired standalone guides (`coordinator_finalize` `:774-780`).

### 1.4 Generator capabilities (reusable)

The generator already composes **one open-ended velocity + one timed correction** per
axis:

- `gen_axis_t` (`motors_step_generator.h:43-77`): `running`, `finite`, `d1` (velocity),
  `guide` (`curve_guide_t`), `now`, `origin_q`, `executed`, `dir`, `pulse_high`, limits,
  `pending_q`, `finish`, `limited`, `fault_reason`.
- `gen_axis_load_velocity` (`motors_step_generator.c:99-121`): open-ended velocity.
- `gen_axis_guide` (`:124-129`): arm/replace the timed correction.
- `gen_axis_step` (`:211-340`): composes `desired = origin + velocity + guide_displacement`,
  emits pulses, clamps limits, detects finish and debt/overflow faults.

So the generator already models `velocity + timed` (which is the target's `base+manual`
combined, plus `timed`). It does **not** separate `base` from `manual`.

---

## 2. Existing mechanisms to reuse (confirmed)

- The generator (`gen_hw_load_velocity` + `gen_hw_guide`) — already composes velocity and
  timed correction; no new generator state machine is needed.
- MRES/chopper selection: `motors_microsteps_select/apply`, `motors_chop_apply`
  (`motors_microsteps.c`).
- Admission gates and locks: `motors_motion_admit`, `motors_guide_admit`,
  `motors_stop_begin`, `motors_admission_open/close`, `motors_state_lock`,
  `motors_admission_lock` (`motors_admission.c`).
- STOP/cancellation: `motors_stop`, `motors_stop_and_wait`, `gen_hw_stop`
  (`motors_stop.c`).
- Coordinator finalization, non-finite limit termination, fault handling
  (`motors_motion_task.c:769-…`).
- Guide-rate compatibility: `motors_set_guide_rates`, `motors_guide_rates_fit`
  (`motors_guide_rate.c`).

---

## 3. Confirmed differences vs the approved target (D15/D16/D19/D20/D22/D23/D29)

| # | Approved contract | Current implementation | Gap |
|---|---|---|---|
| 1 | **D15/D16** — one continuous mechanism; independent signed base velocities on both axes; `effective = base + manual + timed`. | Three mechanisms; tracking is RA-only and constant; MoveAxis **replaces** tracking instead of adding; guide is separate. | Needs one session with `base[2]` (signed) + `manual[2]` (signed) + `timed`; additive composition. |
| 2 | **D29/B.4** — `TrackingParams {ra,dec velocity, max_expected_velocity_dps}`; one MRES sized from the dimensioning value; hot base update without MRES reconfigure. | Three dimensioning paths: tracking (`rate+guides`), MoveAxis (`3.0 dps`), guide (`max guides`). No hot base update (TRACKING_UPDATE absent). | One session-admission MRES from `max_expected_velocity_dps`; hot updates re-publish velocity only. |
| 3 | **D22/C.2** — validate B, B+M, B+P, B+M+P; atomic reject; no clamp; no reconfigure. | Per-mechanism admission (tracking/MoveAxis exclusive; guide requires no discrete op + no manual move); no four-combination check. | One composition admission validating the four combinations. |
| 4 | **D19/B.8** — timed correction independent per axis; replace valid, preserve on invalid, expiry removes only the timed contribution. | Already satisfied by `curve_guide_t` + `gen_axis_guide` (replacement, no queue, expiry). | None — reuse as-is. |
| 5 | **D20/B.9** — global STOP cancels all; normal termination distinct. | Already satisfied by `motors_stop` / `gen_hw_stop` and the coordinator. | None — reuse as-is. |
| 6 | **D23/C.3** — maintained session vs MoveAxis-initiated session lifecycle. | Approximated by `MOTORS_STATUS_TRACKING` (maintained) and `motors_manual_move` (MoveAxis session), but tied to the three-mechanism split. | Replace with a single session with `tracking_maintained` (deferred to MOUNT v3 STATE, per D32). |
| 7 | **D22/C.2** — no double-count of correction margins (dimensioning vs admission). | Tracking dimensions `rate + max guide rates`; MoveAxis dimensions `3.0 dps`; guide checks `|offset| + tracking`. | One dimensioning from `max_expected_velocity_dps`; admission validates actual combinations. |

---

## 4. Minimal proposed implementation

The smallest change is a **composition layer in the motors module**, reusing the existing
generator unchanged.

1. Introduce a single continuous session with, per axis:
   - `base_velocity[2]` — signed deg/s (the tracking base).
   - `manual_velocity[2]` — signed deg/s (the MoveAxis correction).
   - `timed` — the existing generator `curve_guide_t` (the PulseGuide correction).
2. A `continuous_compose()` that, on any change, computes
   `effective[axis] = base[axis] + manual[axis]` and publishes
   `gen_hw_load_velocity(axis, effective[axis])`; the timed correction is armed separately
   via `gen_hw_guide`.
3. A single session-admission path that selects the finest admissible MRES from
   `max_expected_velocity_dps` (StealthChop), fixed for the session.
4. A `continuous_admit()` that validates the four combinations `B`, `B+M`, `B+P`, `B+M+P`
   against the pulse budget before publishing, and rejects atomically (no clamp, no
   reconfigure, no silent replacement).
5. Hot updates: a base or manual change recomputes `effective` and re-publishes, without
   touching MRES/chopper.

No new generator, no new state machine, no new timer. The timed correction stays exactly
as it is today (replacement, expiry, no queue).

---

## 5. Required internal state and ownership

Owned by the motors module (new single source of truth), replacing the split
`motors_state.tracking` / `motors_move_axis_ra_dps/dec_dps` / `motors_manual_move` /
`motors_saved_tracking` (or migrating them):

- `base_velocity_ra/dec` — signed float, guarded by `motors_state_lock` (or admission lock).
- `manual_velocity_ra/dec` — signed float, guarded by the admission lock (hot, per axis).
- `session_kind` — maintained vs MoveAxis-initiated (D23), for lifecycle only.
- The timed correction stays inside the generator (`guide`), observed via `gen_hw_axis_snapshot`.

`motors_state.ra_speed/dec_speed` continue to report the **admitted commanded velocity**
(redefined per D32/E370/E376: effective velocity during the session, 0 during finite
moves/REST/PARKED/ERROR), so no protocol change.

---

## 6. MOUNT v2 transitional compatibility

MOUNT v2 remains the operational protocol. The v2 command handlers map onto the unified
state **preserving v2 semantics**:

- `TRACKING(mode)` → maintained session: `base = tracking_rate(mode)` on RA, DEC `0`,
  `manual = 0`.
- `MOVE_AXIS(ra,dec)` from REST → MoveAxis-initiated session: `base = 0`,
  `manual = (ra,dec)`. `MOVE_AXIS` during tracking → **preserve v2**: the base is
  temporarily zeroed and restored on manual release (i.e. v2's "MoveAxis replaces
  tracking"), because activating the additive `base + manual` composition would change the
  gateway-visible behavior.
- `GUIDE` → `timed` correction (unchanged).

**Activation dependency:** the additive `base + manual` semantics (D15/D22) **cannot be
activated under MOUNT v2** without changing gateway-visible behavior (a MoveAxis
correction would no longer pause tracking). That activation depends on the MOUNT v3
transition (D37), where `TRACKING_START/UPDATE` and additive `MOVE_AXIS` replace the v2
commands. No permanent compatibility layer or duplicated engine is introduced: the unified
state is the single mechanism; only the command mapping is v2-flavoured until v3.

---

## 7. Proposed affected files and responsibilities

- `main/motors/motors_internal.h` — declare the unified continuous-session state and the
  `continuous_compose`/`continuous_admit` entry points.
- `main/motors/motors_motion_task.c` — replace `tracking_begin/tracking_publish`,
  `move_axis_apply`, and the guide MRES path with one session-admission + compose + publish
  path (the guide's timed arming is retained).
- `main/motors/motors_start_tracking.c`, `motors_move_axis_speed.c`, `motors_pulse_guide.c`
  — thin v2 handlers mapping onto the unified state.
- `main/motors/motors_admission.c` — session admission/lifecycle helpers.
- `main/motors/motors_guide_rate.c` — reused for guide-rate compatibility (dimensioning
  input changes from per-mechanism to `max_expected_velocity_dps`).
- `main/motors/motors.h` — public API (unchanged signatures under v2; internal semantics
  change).
- No change to `main/motors/motors_step_generator*.c`, `motors_curve.c`, `tmc/*`,
  `proto/*`, `mount/*` (mount layer stays a thin wrapper).

---

## 8. Existing regression coverage and additional tests

Reusable existing coverage: `test_tracking_resolution.py` (dimensioning + guide-rate
compatibility), `test_move_axis_limit.py` / `test_move_axis_setpoint.py` (setpoint limits
and replacement), `test_mount_guard.py` (guide-rate validation + manual-stop tracking
restore), `test_step_generator.py` (guide replacement/expiry, reversal, debt/overflow),
`test_stop_barrier.py` (STOP), `test_emission_delay.py` (E448), `test_profile_contract.py`
(profile). All must remain green (deterministic E447/E448 timing preserved).

Additional cases needed to verify the unified mechanism (proposal):
- Independent signed base velocities on both axes, and a signed base update (hot update)
  with **no MRES change**.
- Four-combination admission: `B`, `B+M`, `B+P`, `B+M+P`, each admitted or rejected
  atomically; a rejected candidate leaves the accepted velocities/corrections unchanged.
- Per-axis manual correction add/update/cancel (zero) without reconfiguring MRES.
- Per-axis timed correction replacement and expiry (existing guide tests extend to both
  axes).
- Maintained session survives a temporary zero effective velocity; a MoveAxis-initiated
  session ends when the last correction ends (D23).
- Legacy v2 semantics preserved: MoveAxis pauses/restores tracking; `GUIDE` behavior
  unchanged; STOP cancels everything.

---

## 9. Safety implications and dependencies

- Preserve REF02 pulse accounting, limits, `GEN_MAX_RECOVERY_TICKS` /
  `GEN_MAX_PENDING_STEPS` timing protections, and the E447/E448 host timing.
- Preserve global STOP and fault handling; no auto-fault-clear.
- No continuous acceleration ramps (not approved).
- Cache-safe ISR execution is unchanged (the generator and its DRAM-copied `s_pins` are
  untouched).
- The four-combination admission must not silently clamp or replace velocities; atomic
  rejection is a safety contract (D22/C.2).

---

## 10. Proposed implementation sequence

1. Introduce the unified continuous-session state and `continuous_compose` (effective =
   base + manual) behind the existing v2 handlers, with **no observable behavior change** —
   this is a pure refactor that must keep the whole host suite green.
2. Unify MRES/chopper selection to one session-admission path sized from
   `max_expected_velocity_dps` (still v2-mapped so the observable resolution is unchanged).
3. Add the four-combination admission check (B/B+M/B+P/B+M+P) as an internal guard,
   without yet activating additive semantics.
4. Add the new host tests from §8.
5. (Deferred to MOUNT v3) activate `base + manual` additive composition and the
   `TRACKING_START/UPDATE`/additive-`MOVE_AXIS` command surface.

---

## 11. Genuine unresolved decisions requiring owner approval

1. **Additive activation boundary.** Confirm that the additive `base + manual` composition
   is **externally** deferred to MOUNT v3 (the internal mechanism is implemented and
   tested now; only the v2 command mapping keeps "MoveAxis replaces tracking").
2. **Dimensioning source under v2.** `max_expected_velocity_dps` (D29) does not exist on
   the v2 wire; confirm the internal session adopts the D29 dimensioning contract while
   the v2 entry points keep their current criteria (no new fixed constant).
3. **`motors_state.ra_speed/dec_speed` semantics.** Confirm that, for this increment, they
   continue to report the v2 "admitted commanded velocity" and that the effective
   (B+M+P) telemetry change belongs to MOUNT v3 (D32/E370/E376), not now.

---

## 12. Review findings (E450–E453)

### E450 — Hot velocity updates preserve the active timed correction (confirmed)

- `gen_axis_load_velocity` (`motors_step_generator.c:99-121`) re-adopts the origin from
  `gen_base_desired` (`:53-59`), which returns `origin + relative` **excluding** the guide,
  then calls `motion_reset` (`:22-35`) — which resets the motion fields (`running`, `finite`,
  `d1`, `quantum`, `pending_q`, `finish`, …) but **not** `guide`, `now`, `origin_q`,
  `executed`, `pulse_high`, `dir` or the limits. It then loads the new `d1`.
- Therefore a hot base/manual update **preserves**: the active timed correction
  (`guide.d1`/`start`/`duration`), its original expiry, its accumulated displacement
  (`guide.accrued`), desired-position continuity (`origin_q` re-adopted), the executed
  position, and the STEP/DIR electrical state. `gen_hw_load_velocity`
  (`motors_step_generator_hw.c:443-452`) takes `s_lock` and refuses while faulted/errored.
- **Proposed minimal test:** a hot velocity update while a guide is active keeps the guide
  displacement, expiry and continuity (pure generator test extending `test_step_generator.py`;
  the existing `test_slope_change_continuity` and `test_pulse_guide` cover velocity update
  and guide separately but not together).

### E451 — Timed correction ownership and admission (confirmed gap)

- The snapshot `fill_snapshot` (`motors_step_generator_hw.c:506-522`) exposes only
  `guide_active` (bool) — it does **not** expose the signed guide velocity `ax->guide.d1`.
- The authoritative signed `P` is `ax->guide.d1` (Q steps/tick, constant over the
  correction lifetime, `0` when inactive or expired). D22 admission needs this value.
- **Proposed minimal solution:** extend `gen_axis_snapshot_t` with `int64_t guide_d1` (Q),
  populated in `fill_snapshot`; the motors admission converts it to deg/s via
  `gen_hw_tick_period()` and the canonical scale. This keeps guide ownership, duration,
  expiry and timers in the generator (single source of truth).
- **Rejected alternative:** a motors-layer `guide_velocity_dps[2]` copy — it duplicates the
  guide velocity and would require the motors layer to track expiry, risking inconsistency
  with the generator.

### E452 — Atomic candidate publication (confirmed: existing mechanisms sufficient)

- `gen_hw_load_velocity` takes `s_lock` **per axis**, so a two-axis publication is two
  critical sections.
- **Rejection atomicity is already guaranteed**: the compose/validate runs under the
  control mutex (`motors_control_lock`), which also serializes STOP and all commands, so a
  rejected candidate is never partially published (validate before publish; no clamp; no
  reconfigure).
- **Publication**: per-axis `gen_hw_load_velocity(RA)` then `(DEC)`, exactly as the current
  `move_axis_apply` (`motors_motion_task.c:574-575`). A failure mid-publication is a
  **hardware fault** (global termination), not an ordinary rejection — it must not roll
  back; the fault latches `s_fault`/`s_error`, which subsequent loads refuse.
- **Concurrent guide expiry/replacement**: the guide is owned by the generator under
  `s_lock`; admission uses the worst-case `P`, so an expiry between validation and
  publication does not invalidate it.
- **Concurrent STOP/limits/fault**: STOP needs the control mutex (held during compose), so
  it cannot interleave; a fault is observed by the generator and refuses the next load.
- **Localized extension (only if two-axis publication atomicity is ever required):** a
  `gen_hw_load_velocity_both(ra, dec, h, quantum)` that loads both axes under one `s_lock`.
  Not necessary for rejection atomicity; describe, do not implement yet.

### E453 — Transitional MOUNT v2 behavior (expanded)

The v2 handlers map onto the unified state and preserve, per contract:

- **MoveAxis replaces legacy tracking** — the manual session saves `motors_saved_tracking`
  and restores it on release (`motors_move_axis_speed.c`, `motors_stop.c:103-125`).
- **Legacy manual-session dimensioning** — the v2 MoveAxis entry keeps
  `MOTORS_MOVE_AXIS_MRES_DPS`; the internal session adopts D29, but the v2 observable
  resolution is unchanged.
- **MRES/chopper selection** — StealthChop, fixed for the session.
- **Tracking restoration after manual release and after finite movement** —
  `motors_tracking_restore` / `motors_resume_tracking` / `slew_reject_restore`.
- **GUIDE admission and standalone guiding** — unchanged `motors_guide_admit` and the
  coordinator's standalone-guide parking.
- **Externally reported movement states** — `MOTORS_STATUS_TRACKING`/`SLEWING`/`READY`.
- **STOP/cancellation/limits/faults** — unchanged.
- **Guide-rate configuration admission** — `motors_set_guide_rates` /
  `motors_guide_rates_fit`.

**Removable only during MOUNT v3:** the `motors_manual_move`/`motors_saved_tracking` split,
the per-mechanism MRES selection, and the v2 "MoveAxis replaces tracking" composition
mapping. No two continuous-motion engines and no permanent compatibility layer: the
unified state is the single mechanism; only the v2 command handlers are v2-flavoured.

---

## 13. Revised implementation sequence (per E450–E453 and the stated boundaries)

1. Implement the **complete internal additive mechanism** (`base + manual + timed`) and its
   four-combination admission, behind a host-only test surface that can set base/manual/
   timed independently — so the internal additive behavior is implemented **and** tested in
   ASTRO01.7.2 even though MOUNT v2 does not expose it.
2. Map the v2 entry points (`TRACKING`, `MOVE_AXIS`, `GUIDE`) onto the unified state,
   preserving current gateway-visible behavior.
3. Adopt the D29 dimensioning contract internally; keep the v2 entry points' dimensioning
   unchanged (no new fixed constant).
4. Add the `guide_d1` snapshot extension (E451) for D22 admission of `B+P` / `B+M+P`.
5. Add the host tests: internal additive B+M+P; hot base/manual updates while guiding
   (E450); fixed MRES/chopper; all four D22 combinations; atomic two-axis rejection; timed
   replacement/expiry; maintained session with zero effective velocity; and the full legacy
   v2 regression.

---

## 14. Implementation record (ASTRO01.7.2)

The increment was implemented as proposed, with one documented simplification.

- `main/motors/motors_step_generator_hw.h` / `.c` — added `gen_axis_snapshot_t.guide_d1`
  (signed active guide velocity per tick, `0` when inactive/expired), populated in
  `fill_snapshot` (E451).
- `main/motors/motors_internal.h` / `motors_motion_task.c` — added the unified
  continuous-session state and entry points; `tracking_begin`/`tracking_publish`/
  `move_axis_apply` were rewired onto it; `motors_motion_guide` (timed correction) is
  unchanged in structure.
- `test/host/host_main.c` / `harness.py` — host-only surface `host_continuous_begin` /
  `host_continuous_begin_moveaxis` / `host_continuous_apply`.
- `test/host/test_unified_tracking.py` — new regression coverage.

**Deviation from the reviewed proposal (revised in E455):** the first patch kept no
persistent `base_velocity[2]` / `manual_velocity[2]` state; this review withdraws that
deviation and the motors layer now retains the authoritative admitted components (see
§15). The generator still holds the effective velocity, and the v2 state
(`motors_state.tracking`, `motors_move_axis_*_dps`) holds the per-mechanism inputs.

---

## 15. Review corrections (E454–E459)

The first patch had concrete gaps; this revision closes them. Each item is described by
the actual behavior on disk. **Owner-confirmed validation:** the owner confirms that all
executed tests pass after the latest implementation and test corrections. No exact test
count, execution duration, or additional build/CDC/physical validation result beyond this
statement is claimed here; any remaining validation is listed in the audit.

**E455 — authoritative base and manual components (implemented):** the motors layer
retains the admitted `s_base_ra_dps/dec_dps` and `s_manual_ra_dps/dec_dps` (signed),
committed only after successful admission and publication. `motors_continuous_set_base`
/ `set_manual` update one component while preserving the other, and
`motors_continuous_apply` is the full candidate path (used by the v2 handlers). The
earlier "no persistent state" deviation is withdrawn.

**E454/E455 — component lifetime and cleanup (implemented):** a new
`s_continuous_active` flag marks an admitted session (set by `motors_continuous_begin`,
cleared by `motors_continuous_reset`). `motors_continuous_reset()` now also clears the
flag and `s_continuous_maintained`. Cleanup is centralized in the existing session
termination points — explicit STOP (`motors_stop`), park (`motors_park`), legacy manual
finish (`motors_manual_finish`), both coordinator limit branches, host reset — and a new
call in `motors_recover_to_ready()` closes the one genuine stale-state gap: a power-loss
ERROR → READY recovery previously left the admitted base/manual intact, so a subsequent
guide admission or velocity update could read a stale component. The finite-movement path
was reviewed: during a slew the active-operation flag blocks guide admission and no
continuous apply runs, and the tracking restore re-commits the base, so no stale value is
observable there. All accesses to the admitted components remain under `motors_control_lock`
(the production lock contract), including the recovery call.

**E454 — D22 admission for every component update (implemented):** `motors_motion_guide`
validates the candidate timed correction against the four combinations (`B`, `B+M`,
`B+P`, `B+M+P`) using the retained base/manual and the signed `P`, rejecting without
touching the previous correction. `continuous_combinations_fit` takes the resolution as a
parameter so the guide path uses `guide_mres` and the base/manual path uses the active
MRES.

**E456 — production-owned session lifecycle (implemented):** `s_continuous_maintained` is
now set (maintained for tracking, MoveAxis-initiated otherwise) and used by the
coordinator. `motors_continuous_start(max_expected_dps, maintained, manual_ra, manual_dec)`
validates the dimensioning input *and the complete initial candidate* before any side
effect — a non-finite, negative or infeasible dimensioning, or an initial manual correction
that exceeds the dimensioning-selected resolution, is rejected as `OUT_OF_RANGE` (an
ordinary invalid request, not a hardware failure) without changing the motor configuration,
the movement state or any previously admitted component; a session already admitted
(`s_continuous_active`) or an active operation is refused as `BUSY`. An intervening fault
after rest/begin is returned as `HARDWARE_ERROR`, never a success.
`motors_continuous_apply`/`set_base`/`set_manual` refuse outside an admitted session
(`NOT_READY`), so the host harness cannot manufacture session state. The coordinator's D23
branch terminates a non-maintained session once its last correction (manual + timed) ends
and safe rest is confirmed, while a maintained session survives a temporary zero effective
velocity.

**E457 — profile-dependent admission fixtures (implemented):** the rejection fixtures
derive the exceeding velocity from the *active* resolution capacity
(`_capacity()`, from `host_microsteps_active()` and the mechanical `steps_per_dps`), never
a fixed `0.5 → 1.0` assumption, and four new discriminating fixtures isolate each of the
four D22 combinations (only the target combination exceeds the budget). The hard-coded
`0.75` above-dimensioning test is replaced by a capacity-derived value so it is genuinely
admissible for every profile.

**E458 — regression coverage (implemented):** `test_unified_tracking.py` covers
simultaneous B+M+P (signed executed displacement over the deterministic timed-correction
interval), hot base/manual updates while a timed correction is active (no MRES/chopper
change, no restart/cancel), invalid timed replacement preserving magnitude/lifetime/
displacement, independent per-axis timed-correction expiry including the intermediate
condition where the shorter correction has ended while the longer remains active (D19), a
strengthened atomic two-axis rejection (RA keeps the previously admitted velocity, DEC
stays zero), direction reversal accounting for the in-flight STEP/DIR hold,
maintained-session zero-effective survival, non-maintained session surviving a timed
correction to safe rest, explicit STOP, an unexpected limit (both axes moving, all three
components active, RA reaching its limit before the timed correction expires, both axes
stationary afterwards) and power-loss recovery all clearing the admitted components, and
the session precondition (`apply` without a session is refused).

**E459 — admission-domain validation (implemented):** `motors_continuous_apply` rejects
non-finite candidates and non-finite/negative/infeasible dimensioning is rejected before
any configuration change; the pulse-budget check now runs in double precision
(`motors_microsteps_fits`, the single source of truth shared with
`motors_microsteps_select`) and the guide candidate is quantized to Q28.36 *before*
admission, so no float rounding can shift a boundary comparison into an unsafe
acceptance. The published effective velocity is now computed in double
(`(double) base + (double) manual`), the same representation the admission check uses, so
the admitted velocity matches the velocity actually published (no float-sum divergence).
The Q28.36 quantization of the generator reference is applied at publication and — for the
guide candidate — at admission; the base/manual path's Q28.36 step is far below float
precision and is therefore not a boundary concern. Publication failures follow the existing
global fault-termination path (no rollback, no speculative transactional logic).

**Remaining limitation (documented, no new limit invented):** there is no approved
StealthChop admissible-velocity limit, so the applicable StealthChop constraint for the
continuous admission is **reported as an open contract question** (G.2 in the audit), not
substituted with an arbitrary margin. Monturita cannot exercise a pulse-budget rejection
at MRES 128 for any velocity within its physical mechanical domain; the rejection
fixtures therefore use profile-derived velocities that genuinely exceed the budget, which
is a justified test input, not a changed physical parameter.

---


## Conclusion

The generator already provides the required primitive (`velocity + timed correction` per
axis, where the timed guide and its expiry/replacement are preserved across hot velocity
updates). The increment is a **motors-layer composition refactor**: one continuous session
with `base` + `manual` (signed, per axis) + the existing `timed` guide, one
session-admission MRES (D29), four-combination admission (D22) reading the signed `P`
via a minimal `guide_d1` snapshot extension (E451), and the D23 maintained/non-maintained
lifecycle. The **internal additive mechanism is implemented**; only the external additive
command semantics and the `TrackingParams` command surface are activation-deferred to
MOUNT v3, while the v2 handlers preserve current gateway-visible behavior (E453).
Rejection atomicity is guaranteed by the control mutex + validate-before-publish (E452).

E454–E459 are implemented at source level. The owner confirms that all executed tests pass
after the latest implementation and test corrections; no further build/CDC/physical result
is claimed here. The StealthChop admissible-velocity domain remains an open contract
question (not substituted with an arbitrary limit). ASTRO01.7.2 is **not** closed
prematurely: its final closure is pending consolidation of the owner-confirmed results into
the permanent audit and any remaining physical/CDC validation.
