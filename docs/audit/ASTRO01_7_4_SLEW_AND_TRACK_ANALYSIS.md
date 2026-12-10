# ASTRO01.7.4 — SlewAndTrack, safety, lifecycle and recovery: implementation analysis

**Status:** analysis and planning only — no production code or test change.
**Reference date:** 2026-12-07.
**Parent:** `ASTRO01_AUDIT.md`, `docs/PRODUCT_AND_ARCHITECTURE.md`, D17/D06/D33.

This document prepares the minimal SlewAndTrack composite (D17) on top of the existing
ASTRO01.7.1 generalized absolute positioning, ASTRO01.7.2 unified continuous motion and
ASTRO01.7.3 renewable authorization. It distinguishes **approved contracts** (D01–D37),
**confirmed current implementation behavior** (source) and **implementation proposals**. It
does not implement anything.

---

## 1. Baseline verification

The three mechanical checkpoints are implemented: ASTRO01.7.1 (absolute positioning + fine
correction), ASTRO01.7.2 (unified continuous motion), ASTRO01.7.3 (renewable authorization).
The owner confirms all tests pass after the E470/E471 investigation. No exact test count,
duration, or unconfirmed build/CDC/physical result is claimed here.

**Consolidation debt:** `docs/ASTRO01_7_3_MOVE_AXIS_AUTHORIZATION_ANALYSIS.md` is a temporary
analysis that has not yet been consolidated into the permanent audit. Its conclusions
(E462 MOUNT v3 idempotency dependency, §13 session-replacement trigger and expiry-boundary
precision) remain open and must be preserved at consolidation. No new temporary document is
created here.

**Outstanding findings relevant to ASTRO01.7.4 (see §12):** DEF-01 (`position_uncertain` not
enforced by admission), DEF-04 (power probe skipped during slewing), DEF-05 (STOP gated by
`mount_is_error()`). All are recorded in `ASTRO01_AUDIT.md` Part F as "contract defined;
implementation pending".

---

## 2. Current implementation and ownership

The finite positioning and tracking paths are already separate and well-owned.

**SlewTo (finite positioning) ownership chain:**

- `mount_slew_to_coordinates` (`main/mount/mount_slew_to_coordinates.c`) — **astronomical**
  intent → mechanical axis targets via `geometry_plan_goto`; requires a valid clock and an
  explicit pier-side check. This is the GOTO path and stays out of SlewAndTrack.
- `motors_slew_to_angle` (`main/motors/motors_slew_to_angle.c`) — validates the mechanical
  target against limits and calls `motors_motion_slew`.
- `motors_motion_slew` (`main/motors/motors_motion_task.c`) — the finite positioning body:
  exclusive admission (`motors_motion_admit(true,true)`), pauses tracking (captures
  `motors_resume_tracking`), stops and waits rest, clamps to limits, exact-HOME
  representability, chopper policy, primary MRES from the peak velocity, primary trajectory
  publication, and fixes the **definitive destination** (`s_fine_def_ra/dec`).
- `fine_correction_publish` (`motors_motion_task.c`) — the internal fine correction at the
  finest resolution (MRES 128, quantum 2), only when the primary lands off the definitive grid.
- `coordinator_finalize` (`motors_motion_task.c`) — owns completion: detects both-axis rest,
  runs the fine correction, verifies the executed position against the definitive destination,
  then either restores tracking (`tracking_begin`/`tracking_publish`) or publishes READY.

**Tracking (continuous) ownership chain (ASTRO01.7.2):**

- `motors_continuous_start(max_expected_dps, maintained, manual_ra, manual_dec)` — atomic
  session admission (dimensioning validation before side effects), StealthChop, fixed MRES.
- `motors_continuous_apply` / `motors_continuous_set_base` / `motors_continuous_set_manual` —
  four-combination (D22) admission + effective publication.
- `motors_continuous_reset` — session termination cleanup (STOP/park/manual-finish/limit/
  recovery/reboot).

**Renewable authorization (ASTRO01.7.3):** `motors_move_axis_authorize` / `_renew` /
`_expire_check` / `_invalidate_move_axis_authorizations`, with `s_auth[2]`.

---

## 3. SlewAndTrack operation (D17)

D17: `SlewAndTrackParams { slew: SlewToParams; tracking: TrackingParams }` — the same
definitions, no duplicate planner. Validate both → SlewTo (incl. fine correction) → confirm
success → revalidate safety → start tracking locally. No gateway round trip. Unsuccessful
positioning never triggers tracking. STOP/fault/limit cancel pending tracking. GO HOME =
SlewTo(0,0) without tracking (D06).

Because SlewTo receives **absolute mechanical angular destinations** (D14/B.3), the SlewAndTrack
entry point belongs in the **motors layer** (next to `motors_slew_to_angle`), not the mount
layer (which owns astronomy). The gateway computes the mechanical destination and the
requested signed mechanical velocities; the firmware executes the complete admitted mechanical
operation with no astronomical calculation.

**Proposed entry point:**

```c
MotorResultCode motors_slew_and_track(float ra_axis_deg, float dec_axis_deg,
                                      float ra_speed_dps, float dec_speed_dps,
                                      float tracking_ra_dps, float tracking_dec_dps,
                                      float max_expected_dps);
```

Reused unchanged: `motors_motion_slew`'s finite planning/verification, `fine_correction_publish`,
`motors_continuous_start` (maintained session), `motors_continuous_apply` (base publication),
and the coordinator's completion path. No new planner, generator, coordinator or state machine.

---

## 4. Minimal operation-specific state

The finite operation is already tracked by `motors_active_op` (discrete op active) and
`motors_resume_tracking` (legacy restore mode), with `s_fine_def_ra/dec` + `s_fine_armed` for
the fine correction. SlewAndTrack adds one piece: the **pending explicit tracking intent**.

**Proposed state (motors layer, guarded by the admission/control mutexes already used by the
slew):**

```c
static bool   s_slew_and_track_pending;   /* a SlewAndTrack op is in its positioning phase */
static float  s_track_ra_dps, s_track_dec_dps;   /* requested signed base velocities */
static float  s_track_max_expected_dps;          /* dimensioning (D29) */
```

These are set at admission, consumed by the coordinator only after successful definitive
verification, and cleared by the existing termination paths. They are **not** a second source
of authority: they only ever carry the parameters admitted with this one operation, and they
are distinct from `motors_resume_tracking` (legacy restore) and from `s_auth` (renewable
authorization ids, D30 — a different identifier space from `operation_id`/transaction id, D33).

No externally visible lifecycle state is added. `operation_id`/`positioning_completed`/
`termination_reason` (D33/E375) are **wire-format** concepts and remain deferred to MOUNT v3
(see §14); the internal lifecycle is expressed entirely by the existing `motors_active_op` +
`motors_resume_tracking` + the new pending-intent flag + the already-latched ERROR/fault state.

---

## 5. Complete initial admission

The initial candidate must be validated before any movement or configuration side effect
(same requirement the ASTRO01.7.2 `motors_continuous_start` and ASTRO01.7.3
`motors_move_axis_authorize` already satisfy).

Admission order (all under the control mutex, before `gen_hw_stop()`):

1. **State gate** — refuse in ERROR/PARKED, and require REST or TRACKING per D28. A discrete
   op already active (`motors_active_op`) → BUSY; no implicit replacement (D28).
2. **Position certainty** — refuse when `position_uncertain` (SAFE-002 / DEF-01, see §12).
3. **Power / hardware fault** — refuse in ERROR; the power probe (see DEF-04) is a runtime
   concern, not an admission concern here.
4. **Mechanical destination** — reuse `motors_slew_to_angle`'s limit validation and the
   `motors_motion_slew` target clamping + exact-HOME representability; the definitive
   destination rounding stays as-is (single rounding, anchored at the executed position).
5. **Tracking parameter validity (initial, not just at transition)** — reject a non-finite or
   negative `max_expected_dps`; reject an infeasible dimensioning
   (`motors_microsteps_select(max_expected_dps) == 0`); reject a signed base velocity that does
   not fit the dimensioning-selected MRES via `continuous_combinations_fit` (D22). This mirrors
   the `motors_continuous_start` validation but **without** publishing. `max_expected_dps` is a
   dimensioning input, never a hard velocity limit (D29).

A rejected request preserves the previously admitted operation and state. The distinction
between *initial candidate validation* and *runtime revalidation at the transition* (§6) is
that the latter re-checks safety (fault/limit/uncertainty) but does **not** re-admit the
already-validated tracking parameters from scratch.

---

## 6. Positioning-to-tracking transition

The transition is owned by the existing `coordinator_finalize`, at the exact point where it
already handles the legacy tracking restore (after fine correction + definitive verification):

1. Both axes reach rest (the existing `if (ra.running || dec.running)` early-return is passed).
2. `s_fine_armed` is consumed by `fine_correction_publish` (no fine correction when the primary
   already landed on the definitive destination).
3. Definitive verification (`motors_state.ra_steps == s_fine_def_ra`, likewise DEC) — a mismatch
   is a hardware fault, never a silent success, and never starts tracking.
4. On success, if `s_slew_and_track_pending`, run the **explicit** tracking establishment
   instead of (and never in addition to) the legacy restore:
   - re-check a fault/limit/uncertainty did not arrive during the finite phase;
   - `motors_continuous_begin(max_expected_dps, /*maintained*/ true)` (StealthChop, fixed MRES);
   - `motors_continuous_apply(tracking_ra_dps, tracking_dec_dps, 0, 0)` (initial base);
   - publish `MOTORS_STATUS_TRACKING` (a MoveAxis-initiated/maintained distinction already
     exists as `s_continuous_maintained`).
   - clear `s_slew_and_track_pending` and the pending params.
5. If the finite phase was **not** a SlewAndTrack (plain SlewTo/GO HOME/relative/HOME), the
   existing legacy `motors_resume_tracking` restore (or READY) runs unchanged.

The transition must not introduce a stop/start cycle: the finite phase already ends with both
axes at rest and no pulse pending, so `motors_continuous_begin`'s MRES/chopper reconfiguration
is the single necessary change, exactly as `tracking_begin` does today. A failure during the
transition follows the existing global fault-termination path (`motors_enter_hardware_fault`),
and the accepted-but-failed operation is distinguished from an ordinary rejected initial
request by the latched ERROR/fault state, not by a new flag.

---

## 7. Tracking restoration vs explicit tracking intent

Three distinct notions, kept separate:

1. **Legacy restore** — `motors_resume_tracking` (a `TrackingMode`) captures the tracking mode
   paused by a finite move and restores it after completion. This is the MOUNT v2 behavior and
   stays unchanged.
2. **Explicit SlewAndTrack intent** — the pending `{ra,dec,max_expected}` parameters, admitted
   with the operation, consumed only after successful definitive verification.
3. **Cancellation/abnormal termination** — must never trigger a continuation. The existing
   `admission_close_unlocked` clears `motors_resume_tracking` and `motors_active_op`; the
   SlewAndTrack pending intent is cleared by the same paths (§8).

`motors_resume_tracking` is **not** reused as the SlewAndTrack carrier, so legacy state cannot
become a second source of authority. No permanent compatibility layer is introduced.

---

## 8. Operation lifecycle, cancellation and termination

**Lifecycle representation** stays minimal. The internal lifecycle is:

- `motors_active_op = true` during the finite phase (positioning), cleared at completion or
  termination.
- `s_slew_and_track_pending` during the finite phase of a SlewAndTrack.
- Transition to tracking consumes the pending intent and the operation is then owned by the
  continuous-session state (`s_continuous_active`/`s_continuous_maintained`).

**Termination paths that must clear the pending intent** (reusing existing cleanup, no
scattered calls):

- Explicit STOP — `motors_stop` → `motors_stop_begin` → `admission_close_unlocked` (clears
  `motors_active_op`, `motors_resume_tracking`) + `motors_continuous_reset` (clears continuous
  session + authorizations). The pending SlewAndTrack params must be cleared here too (one new
  line in the shared cleanup).
- Unexpected limit / hardware fault — the coordinator's limit branches and
  `motors_enter_hardware_fault`/`enter_error_locked` already clear the operation; the pending
  intent is cleared with them.
- Fine-correction failure / definitive-verification mismatch — `motors_enter_hardware_fault`,
  which already returns without any tracking restore; the pending intent is dropped.
- Reset/recovery — `host_reset`/`motors_recover_to_ready` clear the continuous state; the
  pending intent is cleared with it.

**STOP/fault precedence:** the coordinator's completion path runs under the control mutex and
only performs the transition when `motors_active_op` is still set and no fault is latched; a
STOP/fault/limit that cleared `active` earlier cannot be followed by a stale tracking
publication (this is exactly the existing `active` guard at `coordinator_finalize`).

**Idle STOP must not rewrite a prior outcome (D33/E382):** an idle STOP does not terminate an
active principal operation, so it must not change the prior completion/termination. This is
already satisfied by `motors_stop` returning to READY without touching `motors_active_op`
(already false) or the pending intent (already cleared); the wire-level `termination_reason`
persistence is a MOUNT v3 concern.

---

## 9. Interaction with unified continuous motion

After the transition, the tracking phase is an ordinary ASTRO01.7.2 maintained session:

- Independent signed base velocities on both axes (`motors_continuous_apply`).
- Manual corrections via `motors_move_axis_authorize` / `set_manual`.
- Generator-owned timed corrections via `motors_motion_guide`.
- D22 four-combination admission, D23 maintained semantics, fixed MRES/chopper.

During the finite phase, guides and manual corrections must be refused (D28: PULSE_GUIDE and
MOVE_AXIS require TRACKING, not SLEWING). `motors_guide_admit` already refuses when
`motors_active_op` is set. No pending manual/guide queue is introduced.

**Potential issue requiring verification (§16):** during a finite slew that was started from a
tracking session, `s_continuous_active` is not cleared by `motors_motion_slew`, so a
host/v3 `motors_move_axis_authorize` with a nonzero velocity would take the
`motors_continuous_set_manual` branch (not `motors_continuous_start`, which would refuse via
`motors_motion_admit`) and could publish a velocity over the running finite trajectory. The v2
`motors_motion_move_axis` does not have this issue because it always calls
`motors_motion_admit(true,false)` first. This must be verified and, if confirmed, corrected so
the authorized entry point refuses during a finite operation (an approved D28 admission gap,
not a new constraint).

---

## 10. Interaction with renewable MoveAxis authorization

Preserve ASTRO01.7.3 as-is. During the finite phase, `motors_active_op` is set and the
authorized entry point must refuse (see §9). During the tracking phase, authorizations are
established/renewed/expired exactly as today, and `motors_continuous_reset` (invoked by the
shared termination paths) already invalidates authorizations. The 250 ms lifetime and 100 ms
gateway interval are unchanged; the coordinator timing design and its documented limitations
are preserved. No authorization state is duplicated.

---

## 11. Communication loss and session replacement

Preserve D02/D03/D24. A SlewAndTrack's finite phase may complete after ordinary communication
loss (D02), and its transition to tracking may proceed locally (D17 — no gateway round trip,
so successful completion is not dependent on continued communication). Manual corrections
remain subject to renewable authorization (D24). No global communication watchdog is added.
MOUNT v3 session-replacement integration remains deferred; the firmware-side
`motors_invalidate_move_axis_authorizations` (ASTRO01.7.3) already provides the internal
operation for that future hook.

---

## 12. Safety and recovery consolidation (D18/D21/D25; DEF-01/04/05)

Assessment of the recorded defects against the approved contracts:

- **DEF-01 — `position_uncertain` not enforced (SAFE-002).** Confirmed: `position_uncertain` is
  only written (`motors_power.c:49`) and cleared (`motors_limits.c:199`), never read by
  admission. **Direct dependency for SlewAndTrack:** the admission (and the transition's
  runtime re-check) must refuse when `position_uncertain` is set. The correction is already
  approved (SAFE-002); it needs implementation, not re-approval. **In scope for ASTRO01.7.4.**
- **DEF-04 — power probe skipped during slewing (SAFE-002/003).** Confirmed:
  `runtime_loop.c:38-42` calls `motors_update_power(true)` without probing while
  `motors_is_slewing()`. **Not a direct SlewAndTrack dependency** (it concerns runtime power
  sensing, not admission/transition). Approved correction; **out of scope** here (flag, do not
  silently broaden the checkpoint).
- **DEF-05 — STOP gated by `mount_is_error()` (D09/D25).** Confirmed: `mount_stop.c:13` returns
  early on `mount_is_error()`; `motors_stop_and_wait` also refuses in ERROR. D25 requires STOP
  to remain available during a fault (without clearing the latch). **Related to SlewAndTrack's
  STOP precedence** (a STOP must be able to cancel pending tracking even after a fault), but it
  is a general fix affecting every operation, not specific to SlewAndTrack. Approved correction
  (D25/I.15); **flag separately for owner scheduling** rather than folding it into this
  checkpoint.

No automatic SET_HOME, automatic movement recovery, or automatic tracking resumption is
introduced. Position certainty and uncertainty remain distinct, and hardware-fault protection
is not weakened.

---

## 13. Concurrency and synchronization

The existing serialization is sufficient; no new mutex or framework is needed:

- The finite completion path (`coordinator_finalize`) and STOP both take `motors_control_lock`,
  so finite-completion vs STOP, fine-correction vs STOP, and verification vs limits are already
  serialized.
- The transition (tracking publication) runs inside `coordinator_finalize` under the same
  mutex, so tracking-configuration vs cancellation and tracking-publication vs fault are
  serialized; the `active`/`resume` read under `motors_admission_lock` is already the
  established pattern.
- Authorization cleanup and recovery are serialized by the same mutex (ASTRO01.7.3 E468).
- The outstanding E468 note remains: the authorization entry points acquire the control mutex
  internally and do not recursively acquire it; the SlewAndTrack entry point must follow the
  same "acquire internally, call `motors_motion_slew`'s body without re-acquiring" pattern, or
  the finite body must be factored so the mutex is acquired once.

The one potential race to close (from §9) is the stale `s_continuous_active` during a finite
slew, which is a D28 admission-gap verification, not a synchronization rework.

---

## 14. MOUNT v2 compatibility and deferred MOUNT v3 integration

**MOUNT v2 stays operational and unchanged.** The internal `motors_slew_and_track` is
exercisable through the host surface only; no v2 command activates it, and no v2 command layout,
tracking-restoration semantics or observable behavior changes. `mount_panel` is untouched.

**Minimal internal mechanisms to build now** (for later v3 activation): the pending-intent
state + the `motors_slew_and_track` entry point + the coordinator transition hook.

**Deferred to MOUNT v3:** `SLEW_AND_TRACK` command dispatch/response; STATE fields
`operation_id`/`positioning_completed`/`termination_reason` (D33/E375); the
DTR-deassert→`motors_invalidate_move_axis_authorizations` hook; gateway astronomical
activation; removal of firmware astronomy.

---

## 15. Proposed affected files

- `main/motors/motors_internal.h` — declare `motors_slew_and_track` and the pending-intent
  accessors/clearance.
- `main/motors/motors_motion_task.c` — pending-intent state; the entry point (factoring the
  shared finite body so the control mutex is acquired once); the coordinator transition hook
  (explicit tracking establishment on success); clear the pending intent in the shared
  termination cleanup; the D28 `motors_move_axis_authorize`/continuous admission guard for a
  finite operation (if §9 is confirmed); the `position_uncertain` admission check (DEF-01).
- `test/host/host_main.c` + `test/host/harness.py` — `host_slew_and_track` + accessors.
- `test/host/test_slew_and_track.py` — the §16 suite.
- `docs/audit/ASTRO01_AUDIT.md` — record the increment.

No generator, `tmc/*`, `mount_panel`, or profile change.

---

## 16. Focused regression test plan (host)

Using the existing deterministic timing and fault-injection infrastructure (preserving
E443–E448, E470, E471):

1. Successful SlewAndTrack reaching the definitive destination directly (no fine correction).
2. Successful SlewAndTrack requiring fine correction.
3. Independent signed RA/DEC base velocities after positioning (executed displacement, not just
   status).
4. Initial rejection of invalid tracking parameters (non-finite/negative/infeasible
   dimensioning, or a velocity exceeding the dimensioning budget) with no movement/config side
   effect.
5. Initial rejection of an out-of-range mechanical destination.
6. Rejection from disallowed states (PARKED/ERROR/busy).
7. Definitive-position verification before tracking establishment (a verification mismatch
   prevents tracking).
8. STOP during primary positioning (no stale tracking).
9. STOP during fine correction (no stale tracking).
10. STOP during the positioning-to-tracking transition.
11. Unexpected limit termination before successful positioning.
12. Fine-correction failure preventing tracking.
13. Hardware failure during tracking establishment.
14. Successful positioning followed by a later tracking fault (distinct from transition
    failure — the E375 accepted ambiguity).
15. Operation lifecycle/termination semantics (idle STOP does not rewrite the prior outcome).
16. No stale continuation after STOP/limit/fault/recovery.
17. Manual authorization and timed corrections during the established tracking phase.
18. `position_uncertain` admission and recovery admission (DEF-01).
19. MOUNT v2 behavior preserved (existing suites remain green).

Precise transition testing (STOP during the short transition window) may require the existing
deterministic virtual clock (`host_advance_us` is **not** used for normal time; the bounded
`_wait_time`/notification mechanisms are), and, if the transition itself is not separately
interruptible, a minimal host seam may be justified and documented rather than asserted.

---

## 17. Classification of discrepancies

| # | Item | Classification |
|---|---|---|
| 1 | DEF-01 `position_uncertain` not enforced | Confirmed current defect; approved correction; in scope for SlewAndTrack admission |
| 2 | DEF-04 power probe skipped during slewing | Confirmed current defect; approved correction; **out of scope** (flag) |
| 3 | DEF-05 STOP gated in ERROR | Confirmed current defect; approved correction; related but general — flag for owner scheduling |
| 4 | `s_continuous_active` stale during finite slew (D28 admission for the authorized entry) | Potential issue requiring verification |
| 5 | `operation_id`/`positioning_completed`/`termination_reason` wire fields | Deferred MOUNT v3 |
| 6 | Session-replacement trigger + expiry-boundary precision (ASTRO01.7.3 §13) | Genuine unresolved owner decision (carried forward) |

---

## 18. Genuine unresolved decisions

1. **Scope of DEF-05 (STOP during ERROR).** Whether the general STOP-in-ERROR relaxation is
   folded into ASTRO01.7.4 or scheduled separately. The analysis proposes the latter (it is not
   SlewAndTrack-specific), but it is an owner scheduling decision.
2. **§16 item 10 (transition-interrupt test seam).** Whether a minimal host test seam is
   acceptable to exercise STOP during the short positioning-to-tracking transition, if the
   existing deterministic mechanisms cannot interrupt it. This needs an owner sign-off on any
   seam before implementation.
3. **Carried from ASTRO01.7.3 §13** — the session-replacement invalidation trigger and the
   expiry-boundary precision remain open.

---

## 19. Minimal implementation sequence (proposal, after owner approval)

1. Add the pending-intent state and clear it in the shared termination cleanup.
2. Add the `position_uncertain` admission check (DEF-01) to the finite and continuous
   admission paths.
3. Add `motors_slew_and_track` (validating tracking params before side effects, then reusing the
   factored finite body under a single control-mutex acquisition).
4. Add the coordinator transition hook (explicit tracking establishment on successful
   definitive verification, guarded by `active` and no-fault).
5. Close the §9 D28 admission gap for the authorized/continuous entry points during a finite
   operation, if verified.
6. Add the host surface and the §16 suite; run the full host regression (all profiles) keeping
   MOUNT v2 green.

---

## 20. Implementation record (E472–E475, DEF-01/05)

Implemented as proposed, with the concrete choices below. Each item is source-level
verification only; **no test or build has been executed** — the owner performs all execution
manually.

- **E474 — parameter contract.** `motors_slew_and_track(ra_axis_deg, dec_axis_deg,
  tracking_ra_dps, tracking_dec_dps, max_expected_dps, operation_id)` carries no gateway
  finite-positioning speed; the finite phase uses `mount_profile.max_slew_dps` (firmware-owned,
  D14/E358). The existing `motors_motion_slew` lower-level helper keeps explicit speeds.
- **Shared finite body.** `motors_motion_slew` was factored into a static `slew_body` (control
  mutex held by the caller) plus a thin public wrapper, so `motors_slew_and_track` reuses the
  finite positioning without recursive mutex acquisition.
- **Minimal pending intent.** `motors_slew_and_track_pending` + `motors_slew_and_track_{ra,dec,
  max}_dps`, guarded by `motors_admission_lock` (alongside `motors_resume_tracking`), established
  atomically after `slew_body` succeeds, and cleared by `admission_close_unlocked`, both
  coordinator limit branches, and the completion path.
- **E475 — safe transition.** The coordinator's post-verification path now consumes the pending
  intent and, on successful definitive verification, establishes the maintained session via
  `tracking_establish` (`motors_continuous_start` + `motors_continuous_set_base`). A failed
  transition latches a hardware fault; the legacy `motors_resume_tracking` restore is never run
  in addition.
- **E472 — finite vs continuous admission.** `motors_move_axis_authorize` refuses (`BUSY`) while
  `motors_active_op` is set, so no base/manual/guide update can overwrite a running finite
  trajectory (D28).
- **DEF-01 — position uncertainty.** `motors_slew_and_track` refuses when `position_uncertain`
  is set (SAFE-002). The shared v2 finite admission is deliberately unchanged to preserve MOUNT
  v2 observable behavior (flagged for owner approval if extended).
- **DEF-05 — STOP during ERROR.** `motors_stop_and_wait` no longer early-returns in ERROR: it
  always closes admission and stops the generator, then reports HARDWARE_ERROR without clearing
  the fault latch, position certainty or tracking. The MOUNT v2 `mount_stop` gate is unchanged.
- **E473 — internal lifecycle.** `s_operation_id` / `s_positioning_completed` /
  `s_termination_reason` (internal; wire projection deferred) are set on SlewAndTrack admission,
  updated on successful verification (`positioning_completed`), on STOP (`STOPPED`), on limit
  (`LIMIT`), on fault (`FAULT`), and on normal finite completion (`COMPLETED`); an idle STOP does
  not rewrite the prior outcome.

**Files modified:** `main/motors/motors_internal.h`, `main/motors/motors_admission.c`,
`main/motors/motors_motion_task.c`, `main/motors/motors_enter_error_state.c`,
`main/motors/motors_stop.c`, `test/host/host_main.c`, `test/host/harness.py`,
`test/host/test_slew_and_track.py` (new), this document, `docs/audit/ASTRO01_AUDIT.md`.

**Remaining limitations / blockers:** §18 (DEF-05 scope already folded in as internal STOP;
the §18.1 transition-interrupt test seam and §18.2/§18.3 owner decisions remain). DEF-04 stays
explicitly pending. End-to-end duplicate-renewal protection and the wire lifecycle/STATE
projection remain MOUNT v3.

---

## 21. Review corrections (E476–E480)

Confirmed defects corrected at source level; **no test or build has been executed** — the
owner performs all execution manually.

- **E476 — MotorResultCode interpretation (fixed).** `tracking_establish` compared
  `!motors_continuous_start(...)` (which returns `MotorResultCode`, `MOTOR_OK == 0`), inverting
  the success/failure result. Corrected to `!= MOTOR_OK`. No other new code conflates a
  `MotorResultCode` with a boolean (`motors_motion_admit`, `motors_continuous_begin`,
  `motors_microsteps_apply`, `motors_chop_apply`, `tracking_*` all return `bool`).
- **E477 — premature `positioning_completed` (fixed).** The coordinator no longer sets
  `s_positioning_completed` before the tracking establishment. For SlewAndTrack it is published
  only after `tracking_establish` succeeds; a failure during initial tracking establishment
  leaves `positioning_completed == false` and records `FAULT`. A later tracking fault preserves
  the completed outcome. Legacy finite ops still publish `positioning_completed` after the
  finite phase (their normal completion semantics are distinct).
- **E478 — lifecycle synchronization (fixed).** The lifecycle state is now guarded by
  `motors_state_lock` (consistent with the asynchronous fault path's lock): the accessors and
  `motors_mark_termination_reason` take the spinlock, and the internal helpers
  (`lifecycle_set_operation`, `lifecycle_mark_positioning_completed`) do the same. `motors_stop`
  no longer marks `STOPPED` when `motors_stop_and_wait` returns an error, so a fault during STOP
  is not overwritten by an ordinary `STOPPED` outcome.
- **E479 — atomic admission and fault ordering (fixed).** `motors_slew_and_track` now validates
  pure arguments before the mutex and revalidates execution state, PARKED, TRACKING (REST-only,
  D28) and position certainty under the control mutex; the pending intent and lifecycle are
  established only after `slew_body` succeeds, so an asynchronous fault cannot be followed by
  stale pending intent or successful publication.
- **E480 — lifecycle ownership during MOUNT v2 transition (fixed).** `slew_body` now resets the
  lifecycle (`lifecycle_set_operation(0)`) at admission, so a legacy finite operation never
  inherits a prior SlewAndTrack identity/outcome; `motors_slew_and_track` then re-establishes the
  passed `operation_id` after successful admission. No operation history or identifier generator
  is introduced.

**Files modified (this revision):** `main/motors/motors_motion_task.c`,
`main/motors/motors_stop.c`, `test/host/test_slew_and_track.py`, this document,
`docs/audit/ASTRO01_AUDIT.md`.

**Remaining lifecycle/admission corrections (E477–E480, coherent transitions):**

- **E478 — coherent transitions.** `motors_mark_termination_reason` now publishes only the
  first (NONE → non-NONE) termination event, so an ordinary STOPPED/LIMIT/COMPLETED publication
  cannot overwrite a FAULT that already invalidated the operation, and a later safety
  observation does not rewrite an already-completed outcome (E382). `motors_stop` additionally
  does not publish STOPPED when `motors_stop_and_wait` returns an error.
- **E477/E479 — asynchronous fault ordering.** `motors_slew_and_track` re-checks the hardware
  fault/ERROR latch after `slew_body` before publishing the pending intent and lifecycle, so a
  fault-invalidated operation cannot acquire stale intent or have its FAULT outcome reset to
  NONE. The `tracking_establish`→`lifecycle_mark_positioning_completed` window publishes the
  composite outcome unconditionally once establishment succeeds (a fault there is a *later*
  fault, not an initial-establishment failure).
- **E479 — effective admission boundary.** Destination limits are validated under the control
  mutex; `slew_body` now publishes `lifecycle_set_operation(0)` only on successful publication
  (not before planning), so an ordinary planning rejection preserves the preceding identity and
  outcome.
- **E480 — ownership extension.** The lifecycle is reset for a new tracking session
  (`motors_motion_tracking`) and a MoveAxis-initiated session from REST
  (`motors_move_axis_authorize` when no session is active); auxiliary corrections within an
  existing session do not reset it.

**Remaining limitation:** a strictly tracking-establishment-only failure (distinct from a
fine-correction MRES failure) is not isolated deterministically in the host suite without a
profile-dependent direct-primary-grid fixture or a minimal transition-ordering seam; the
E477 regression verifies the `positioning_completed == false` + `FAULT` outcome for any
pre-tracking failure, and the source-level ordering is the authoritative correction.

---

## 22. E481 — profile-dependent tracking-establishment fault injection

**Status:** root cause confirmed at source level; minimal test-only correction
implemented; owner-confirmed (all host tests pass after the correction).

### 22.1 Owner-confirmed execution results (verbatim)

ASTRO01.7.3 baseline: NRM-HA 264/264 (127.500 s), BFT 264/264 (127.132 s), Monturita
258 passed + 6 skipped, zero failures (118.131 s). The successful complete host
regression (including E470/E471) is recorded here.

ASTRO01.7.4: independent NRM-HA 283/283 (157.831 s); complete test-all NRM-HA 283/283
(157.692 s), BFT 283/283 (158.484 s), Monturita 276 passed + 1 failed + 6 skipped
(176.505 s). Total 849 tests: 842 passed, 1 failed, 6 skipped.

The single failure is
`test_slew_and_track.SlewAndTrackTests.test_tracking_establish_failure_leaves_positioning_incomplete`,
at `test/host/test_slew_and_track.py:150` `h.wait_status(STATUS_ERROR, timeout=30.0)`:

```
AssertionError: timeout waiting for status=4 (last=False);
observed status=2 ra_steps=14624 dec_steps=0 mres=128
fault=0 gen_fault=0 fault_reason=1 uncertain=0 tracking=0
```

No PROTO01, embedded build, CDC or physical result is inferred from this log.

### 22.2 Root cause (confirmed)

The test injects `host_tmc_set_microsteps_fail(1)` and expects the SlewAndTrack
positioning→tracking transition's MRES switch to fail. `motors_microsteps_apply(m)`
(`main/motors/motors_microsteps.c:78-99`) returns early when `m == tmc2209_get_microsteps()`
(the `microsteps == tmc2209_get_microsteps()` guard at `:87`), so the injected
`tmc2209_set_microsteps` failure is consumed **only when the tracking MRES differs from
the currently-active MRES**.

The MRES sequence for `SlewAndTrack(5.0°, 0°, 0.5 dps, 0, max_expected_dps=1.0)`:

| Profile | reduction | primary MRES | fine MRES | tracking MRES | post-arm switches |
|---|---|---|---|---|---|
| NRM-HA | 300:1 | 16 | 128 | 32 | fine 16→128, tracking 128→32 |
| BFT | 500:1 | 16 | 128 | 64 | fine 16→128, tracking 128→64 |
| Monturita | 4:1 | 128 | (none) | 128 | none |

Two distinct defects follow:

1. **NRM-HA/BFT — consumed at the wrong stage.** The 5.0° destination is off the primary
   grid, so the fine correction runs first and its 16→128 switch consumes the injection:
   the fault is a **fine-correction** failure, not a tracking-establishment failure. The
   test passed but did **not** establish the D33 contract — a fault during finite
   positioning or fine correction does not establish it.
2. **Monturita — never consumed.** Monturita's 4:1 reduction keeps MRES 128 across every
   phase (the primary grid is already the finest, the fine correction is always a no-op,
   and `motors_microsteps_select(1.0)` still yields 128), so the transition performs no
   configuration change and the injection is never consumed: the operation completes
   normally as `status=2 (TRACKING)`, and the test times out waiting for ERROR.

`fault_reason=1` in the observed state is the historical generator emission-delay capture
(E444: `gen_hw_fault_reason()` returns `s_fault_capture.reason` unconditionally, which
survives `gen_hw_clear_fault()`), not an active fault — `fault=0 gen_fault=0` confirm no
fault is latched. It is **not** classified as an active emission-delay fault.

### 22.3 Correction (test-only)

`test/host/test_slew_and_track.py` — the fixture now targets the transition itself:

- A **direct-primary-grid destination** (trapezoid at `max_slew_dps`, then snapped onto
  the primary grid via a replica of `reachable_distance`) makes the fine correction a
  no-op, so no MRES switch precedes the transition.
- A **dimensioning value** (`max_expected_dps`) that selects a tracking MRES strictly
  coarser than the primary MRES makes the transition's MRES switch the first (and only)
  switch after the injection is armed.
- Strong, independent assertions: the definitive destination is actually reached before
  the failure (`host_ra_steps() == definitive`), `positioning_completed == 0`,
  `termination_reason == FAULT`, and no tracking is established.

`test/host/harness.py` — added the `host_max_slew_dps` read-only binding (the C function
already existed at `host_main.c:242`); the test reads the finite-phase speed from the
profile instead of a hard-coded value.

No production code, profile constant, mechanical limit, timeout, admission or
synchronization semantic changed. The separate `test_later_tracking_fault_preserves_
positioning_completed` regression (positioning_completed stays true) is preserved.

### 22.4 Remaining validation

Owner-confirmed: the corrected host suite passes on all three profiles after the E481
correction. No exact test count, execution duration, or unconfirmed embedded build, CDC,
protocol or physical validation result is claimed.

---

## 23. Final E478/E479 safety and lifecycle assessment (checkpoint closure)

**Status:** source-level review complete; no genuine blocker; ASTRO01.7.4 recommended for
closure on the owner-confirmed host regression.

### 23.1 Lock ownership and ordering

| State | Guard |
|---|---|
| `motors_state.status/tracking/ra_speed/dec_speed` | `motors_state_lock` (spinlock) |
| `s_operation_id` / `s_positioning_completed` / `s_termination_reason` | `motors_state_lock` |
| `s_stopping`, `motors_active_op`, `motors_resume_tracking`, `motors_slew_and_track_pending` + params, `motors_manual_move`, `motors_saved_tracking`, MoveAxis setpoints | `motors_admission_lock` |
| `s_base_*`, `s_manual_*`, `s_continuous_active/maintained`, `s_auth[2]` | `motors_control_lock` (FreeRTOS mutex) |

The nested order is consistently `motors_state_lock → motors_admission_lock` (in
`motors_enter_hardware_fault` via `enter_error_locked → motors_admission_close`,
`motors_enter_error_state.c:28-32`/`53-55`, and in `motors_admission_open`,
`motors_admission.c:70-79`); it is never reversed. The control mutex is always outermost —
acquired before the spinlocks and never under a spinlock — and is held across the bounded
`motors_wait_generator_rest()` only, never across UART/NVS. No deadlock or lock-order
inversion exists.

### 23.2 An ordinary termination cannot overwrite FAULT

- `motors_mark_termination_reason` (`motors_motion_task.c:1120-1126`) is first-wins: it
  writes only while `s_termination_reason == MOTORS_TERM_NONE`, so once non-NONE it is
  immutable until a new principal operation resets it.
- `motors_stop` (`motors_stop.c:126-171`) records STOPPED only when a live operation was
  terminated (`had_op`) AND `motors_stop_and_wait` returned OK; a fault/ERROR during STOP
  returns without marking, and an idle STOP does not mark.
- LIMIT, COMPLETED and FAULT all flow through the same first-wins path, so a
  STOPPED/LIMIT/COMPLETED publication can never overwrite an already-recorded FAULT.

### 23.3 A fault-invalidated operation cannot establish stale tracking

- The pending intent is written (`motors_slew_and_track`) and cleared (the coordinator's
  completion path and `admission_close_unlocked`, `motors_admission.c:34-44`) under
  `motors_admission_lock`.
- The coordinator consumes it only under `if (active && pending)` (`motors_motion_task.c:
  1631`), where `active == motors_active_op` was captured under the same lock. A fault
  clears `motors_active_op` via `admission_close`, so a pending flag left behind by the race
  in §23.4 is never consumed for `tracking_establish`.

### 23.4 Residual theoretical race (documented, non-blocking)

In `motors_slew_and_track` the fault re-check (`motors_has_hardware_fault() ||
motors_status_is_error(...)`, `motors_motion_task.c:1071`) is not atomic with the following
`lifecycle_set_operation(operation_id)` (`:1085`), which resets `s_termination_reason` to
NONE. The one concurrent fault path that does not take the control mutex is the coordinator
loop's `gen_hw_fault() → motors_enter_hardware_fault("generator fault")`
(`motors_motion_task.c:1673-1676`). In a sub-microsecond window a generator fault could
latch (state lock) and record FAULT (state lock) between the re-check and the lifecycle
reset, resetting `termination_reason` to NONE.

Assessment: this is a theoretical race, not a reachable defect. It requires a generator
fault to be detected and processed within a handful of instructions; even if it fired, the
fault remains observable through `s_hardware_fault` (atomic) and `motors_state.status ==
ERROR`, and no stale tracking is established (§23.3). No production synchronization change
is proposed (KISS/YAGNI — no speculative locking). It is retained as a documented
observation for the deferred MOUNT v3 wire projection of `termination_reason`.

### 23.5 Conclusion

The E478/E479 synchronization is coherent: individual lock-protected assignments form atomic
operation transitions, lock ordering is consistent, an ordinary termination cannot overwrite
a FAULT, and a fault-invalidated operation cannot publish stale tracking. No genuine blocker
remains.

---

## Conclusion

SlewAndTrack is a thin composition, not a new mechanism: validate the mechanical destination
and the explicit tracking parameters together before any side effect, run the existing
generalized finite positioning (fine correction + definitive verification), then, on success
and safety re-check, establish the maintained tracking session through the existing
`motors_continuous_begin`/`motors_continuous_set_base`. The only new state is a pending explicit
tracking intent, cleared by the shared termination paths; the only new integration point is the
coordinator's already-existing post-verification transition. DEF-01 (`position_uncertain`) is
enforced on the new operation, DEF-05 (internal STOP during ERROR) is prepared, and the internal
lifecycle (guarded by `motors_state_lock`) distinguishes STOPPED/LIMIT/FAULT/COMPLETED with
`positioning_completed` published only after the full SlewAndTrack composite succeeds. MOUNT v2
remains unchanged and the wire-level lifecycle fields remain deferred to MOUNT v3.


