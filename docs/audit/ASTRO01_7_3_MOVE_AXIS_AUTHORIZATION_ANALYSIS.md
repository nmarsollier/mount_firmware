# ASTRO01.7.3 — Renewable MoveAxis authorization: implementation analysis

**Status:** analysis and planning only — no production code or test change.
**Reference date:** 2026-12-07.
**Parent:** `ASTRO01_AUDIT.md`, `docs/PRODUCT_AND_ARCHITECTURE.md`, D24/D30.

This document prepares the renewable, time-limited MoveAxis authorization (D24/D30) on
top of the ASTRO01.7.2 unified continuous-motion mechanism. It distinguishes **approved
contracts** (D24/D30), **confirmed current implementation behavior** (source on disk) and
**implementation proposals**. It does not implement anything.

---

## 1. Baseline verification

ASTRO01.7.2 delivered the unified continuous-motion mechanism: independent signed base
and manual components, generator-owned timed corrections, four-combination D22 admission,
and maintained versus non-maintained (D23) session lifecycle. The owner confirms all
executed regression tests pass after the ASTRO01.7.2 implementation and test corrections.

**Direct dependencies of renewable authorization, and their status:**

- **E456 — atomic initial admission.** `motors_continuous_start(max_expected_dps,
  maintained, manual_ra, manual_dec)` validates the complete initial candidate before any
  side effect (`motors_motion_task.c`). Resolved.
- **E456 — D23 session lifecycle.** `s_continuous_active`/`s_continuous_maintained` and the
  coordinator's non-maintained termination branch (`coordinator_finalize`) are in place.
  Resolved.
- **E459 — admission/publication numerical consistency.** The effective velocity is summed
  in double in both admission and publication. Resolved.

No remaining E456/E458/E459 issue blocks ASTRO01.7.3. The authorization mechanism reuses
the manual component (`s_manual_ra_dps/dec_dps`, `motors_motion_task.c:245`), the control
mutex (`motors_control_lock`, `motors_stop.c`), the coordinator loop
(`motors_motion_task_run`, `motors_motion_task.c:1201`), and `motors_continuous_reset`
(`motors_motion_task.c:366`).

**Confirmed: renewable authorization is not implemented.** `grep` over `main/` finds no
`operation_id`, `authorization id`, `renew`, or `MOVE_AXIS_RENEW` in the firmware. The wire
transaction id is consumed only by the idempotency cache (`proto_session.c`); it is never
propagated to the mount/motors layer (`proto_control.c::proto_handle_move_axis` /
`proto_handle_move_axis_both` ignore `id` beyond correlation). D33 `operation_id` is also
unimplemented (a MOUNT v3 concept).

---

## 2. Approved authorization contract (D24/D30)

From `ASTRO01_AUDIT.md` §D.2 (quoted verbatim, owner-approved):

> Duration 250 ms, renewal 100 ms (experimental; not proven). Firmware monotonic time;
> per-axis. `MoveAxis {axis, velocity_dps}` creates/replaces the authorization; zero
> velocity cancels and invalidates it. `MoveAxisRenew {ra_authorization_id,
> dec_authorization_id}` reuses the originating MoveAxis transaction id as the
> authorization id (no independent generator); id `0` = no renewal (→ outcome `0`, not
> `13`); nonzero valid → `0`; nonzero invalid/expired/cancelled/superseded → `13`. Each
> axis evaluated independently; renewal never modifies velocity or creates a correction;
> renewal does not require an active TRACKING state (E381). Expired/cancelled/replaced
> authorizations cannot be reactivated; duplicate renewals must not extend more than once.
> Invalidate on cancellation/expiration/replacement/tracking-termination/STOP/fault/limit/
> session-replacement. `boot_id` alone does not identify session replacement. No watchdog,
> no external-client monitoring.

Supporting contract detail from `ASTRO01_AUDIT.md` §C.4 (D28) and §C.5:

- `MOVE_AXIS` requires `REST` or `TRACKING`; `MOVE_AXIS_RENEW` is admitted in **any** state
  (per-axis outcome; no active session required — E381).
- Termination matrix authorization column: MoveAxis cancellation (zero) → that axis's auth;
  MoveAxis authorization expiration → (expired); explicit tracking termination / global
  STOP / unexpected limit / safety fault / communication-session replacement → **all** auths
  invalidated. PulseGuide expiration does **not** touch authorizations.

The `100 ms` renewal interval is a **gateway** scheduling value (the gateway sends a renewal
every ~100 ms); the firmware only extends the deadline by the `250 ms` validity on each
accepted renewal. It is not a firmware timer.

---

## 3. Existing mechanisms to reuse

| Need | Reused mechanism | Source |
|---|---|---|
| Authoritative manual component | `s_manual_ra_dps/dec_dps` (admitted, signed) | `motors_motion_task.c:245` |
| Per-component update without MRES/chopper change | `motors_continuous_set_manual` / `motors_continuous_apply` | `motors_motion_task.c` |
| Session cleanup (STOP/fault/limit/manual-finish/recovery) | `motors_continuous_reset` | `motors_motion_task.c:366` |
| Serialization of commands vs coordinator | `motors_control_lock` (FreeRTOS mutex) | `motors_stop.c` |
| Monotonic time source | `esp_timer_get_time()` (int64 µs) | used in `motors_motion_task.c:1093` |
| Deadline checking cadence | coordinator poll `MOTION_COORDINATOR_POLL_MS = 50` | `motors_motion_task.c:28,1216` |
| Communication-session teardown | `proto_on_conn(false)` → `proto_session_reset` | `proto_init.c:12-23` |
| Transaction identifier | wire `id` (u32), idempotency cache | `proto_session.c` |
| D22 removal safety | the four-combination admission already validates B, B+P (and B+M, B+M+P), so removing a manual component always leaves an already-admitted combination | `continuous_combinations_fit` |

No new generator, planner, timer, task, or state machine is required. The coordinator's
existing 50 ms poll is the expiry authority.

---

## 4. Minimal required authorization state and ownership

**Proposed state (per axis), owned by the motors layer, guarded by `motors_control_lock`:**

```c
/* Per-axis MoveAxis authorization (D24/D30).  Guarded by motors_control_lock. */
typedef struct {
    uint32_t id;          /* originating transaction id; 0 = no authorization */
    int64_t deadline_us;  /* monotonic deadline (esp_timer_get_time, µs) */
} motors_move_axis_auth_t;
static motors_move_axis_auth_t s_auth[2];   /* [AXIS_RA], [AXIS_DEC] */
```

- **Single source of truth:** the authorization is the *only* place an authorization id and
  deadline live. The manual component (`s_manual_*_dps`) remains the authoritative velocity;
  the authorization annotates *which transaction authorized that component* and *until
  when*. No second velocity copy is introduced.
- **Placement:** co-located with `s_manual_ra_dps/dec_dps` in `motors_motion_task.c`, so
  `motors_continuous_reset` clears both together and the control-lock contract already held
  by those fields covers the authorization too (no new lock).
- **Cleared by `motors_continuous_reset`** (add two lines) → automatic invalidation on
  explicit STOP, park, manual finish (cancellation), both coordinator limit branches,
  hardware-fault recovery, and explicit tracking termination.

The authorization id is an **opaque u32** from the motors layer's perspective. The proto
layer maps the wire transaction id onto it; no new identifier scheme is introduced.

---

## 5. Deadline and renewal semantics

**Establishment / replacement** — on MoveAxis admission of a nonzero manual velocity on an
axis, the originating transaction id becomes that axis's authorization id and the deadline
is set to `esp_timer_get_time() + 250000` (250 ms). A new nonzero MoveAxis on the same axis
replaces both (a "replacement invalidates the previous authorization").

**Renewal** — `motors_move_axis_renew(axis, auth_id)`:

1. If `auth_id == 0` → outcome `OK` (no renewal), no state change.
2. If the motors are in ERROR → `INVALID_AUTHORIZATION` (a fault invalidated the
   authorizations, D24).
3. If `s_auth[axis].id != auth_id` or `s_auth[axis].deadline_us <= now` (the deadline has
   elapsed, checked against the actual monotonic time) → `INVALID_AUTHORIZATION`, **no state
   change** (E460).
4. Else → `s_auth[axis].deadline_us = now + 250000` (a new **absolute** deadline). No
   velocity republish, no session restart, no MRES/chopper change, no generator touch.

**E462 correction — absolute deadline is not a duplicate-renewal guard.** The earlier
analysis claimed the absolute `now + 250 ms` form makes duplicate transactions harmless;
this is **wrong**. Processing the same transaction id at different times recomputes
`now + 250 ms` and therefore extends the deadline repeatedly. End-to-end duplicate-renewal
protection (a retried `MOVE_AXIS_RENEW` must not extend twice) is provided by the PROTO01
transaction idempotency and complete-response-replay mechanism, which is a **MOUNT v3
activation dependency** — the motors layer deliberately adds no separate replay cache. The
motors renewal command transaction id is distinct from the originating MoveAxis
authorization id.

**Expiry boundary (E460)** — the authorization is valid on the half-open interval
`[established, established + 250 ms)`; it expires at `esp_timer_get_time() >= deadline_us`.
The renewal checks the actual monotonic time under the control mutex, so a matching id whose
deadline has elapsed is rejected even before the coordinator has processed the expiry. The
coordinator's expiry check uses the same `>=` comparison, so the boundary is consistent.

**Invalid renewal** must not alter `s_auth`, the velocity, or any other admitted component
— it is a pure read-and-reject (or read-and-extend).

---

## 6. Coordinator integration and timing

Add one step to the motion-task loop (`motors_motion_task_run`), before `coordinator_finalize`:

```c
while (true) {
    if (gen_hw_fault()) { ... }
    motors_move_axis_expire_check();   /* NEW: remove expired manual components */
    coordinator_finalize();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MOTION_COORDINATOR_POLL_MS));
}
```

`motors_move_axis_expire_check()` takes `motors_control_lock`, and for each axis where
`esp_timer_get_time() >= s_auth[axis].deadline_us && s_manual_axis_dps != 0`, removes only
that axis's manual component via `motors_continuous_set_manual` (preserving the other
axis's manual, the base, and the timed correction), and clears `s_auth[axis]`. The
subsequent `coordinator_finalize()` then runs the D23 non-maintained termination if the
session's last correction just ended.

- **No dedicated timer/task/watchdog.** The 50 ms poll is the expiry check cadence. It is
  **not** a guaranteed worst-case bound (E464): the actual expiry-detection latency is one
  poll interval plus control-mutex contention plus scheduling and processing, and the
  physical STEP cessation is later still by the in-flight pulse + DIR hold (≤ a few µs, per
  REF02 `GEN_MIN_LOW_US`/`GEN_DIR_HOLD_US`). The analysis does not assume zero scheduling,
  critical-section, or FLASH latency.
- **Nominal vs actual:** the 250 ms is the *authorization* lifetime (deadline). Distinct from
  it are (1) expiry *detection* (first coordinator tick after the deadline), (2) *publication*
  of the manual-component removal, and (3) the *actual executed motion response* (physical
  STEP cessation). The 50 ms poll is accepted as the initial implementation for the
  experimental parameters; it is not changed absent a measured limitation.
- **Deadline arithmetic:** `esp_timer_get_time()` is int64 µs and does not wrap in practice;
  a plain `now >= deadline` comparison is used. Adding `250000` to a monotonic µs timestamp
  cannot overflow int64.

**Host timing (E465 correction):** the earlier analysis suggested using `host_advance_us()`
to fast-forward the deadline. That is **wrong** for authorization tests: `host_advance_us()`
advances the virtual clock without corresponding generator progression and, for jumps beyond
`GEN_MAX_RECOVERY_TICKS` (5 ms), triggers `GEN_FAULT_EMISSION_DELAY`. The deadline tests
therefore use normal simulated time progression (the gptimer mock's natural advancement),
bounded polling, and a read-only `host_time_now_us()` clock accessor + the authorization
deadline accessor to busy-wait precisely to a boundary. No safety threshold is changed, no
generator fault is suppressed, and no test timeout is increased.

---

## 7. Atomicity and synchronization

All authorization reads/writes are under `motors_control_lock`, which already serializes
the coordinator (`coordinator_finalize`), STOP/PARK/limits (`motors_stop`/`motors_park`),
and every continuous-motion entry point. Consequences:

- **Renewal vs expiry** — serialized by the mutex: a renewal either extends the deadline
  before the expiry check, or is rejected because the check already cleared the auth.
- **Replacement vs late renewal** — a replacement overwrites `s_auth.id`; a late renewal
  carrying the old id mismatches and is rejected.
- **Independent RA/DEC renewals** — per-axis state; one axis's renewal cannot touch the
  other.
- **Manual cancellation vs renewal** — cancellation clears `s_auth` (via
  `motors_continuous_reset`); a subsequent renewal mismatches (`id == 0`).
- **STOP / limit / fault vs renewal** — all clear `s_auth` (via `motors_continuous_reset`
  or the coordinator branches); a subsequent renewal mismatches.
- **Guide expiry vs manual expiry** — independent; the timed correction is generator-owned
  and untouched by authorization expiry.

**D22 removal invariant (no new admission rule):** the four-combination admission
(`continuous_combinations_fit`) already validates `B`, `B+M`, `B+P`, `B+M+P`. Removing one
manual component changes the effective velocity to `B+P` (or `B+M'` with a smaller `M'`),
which was already admitted. Therefore expiry/cancellation can never introduce a newly
invalid combination; no additional admission check is required.

**Late/invalid renewal cannot re-establish motion:** the renewal path only ever extends an
existing, still-valid authorization. Once `s_auth[axis].id` is cleared (expiry,
cancellation, STOP, limit, fault, session replacement, tracking termination), no renewal id
matches, so motion cannot be resurrected.

---

## 8. Safe expiry and cancellation

- **RA authorization expires** → remove only the RA manual component
  (`motors_continuous_set_manual(0.0f, s_manual_dec_dps)`); preserve the DEC manual + its
  authorization, the base tracking on both axes, and any active timed correction.
- **DEC** is symmetric.
- **Maintained session** (tracking): expiry of manual authorization leaves base tracking
  active; the session survives.
- **Non-maintained session**: expiry of the *final* manual authorization must not cancel an
  independently active timed correction. The existing D23 branch
  (`coordinator_finalize`, `motors_motion_task.c:1067`) already terminates a non-maintained
  session only when `s_manual == 0 && !guide_active && safe rest`, so it composes correctly
  with the new expiry step.
- **Cancellation** (zero MoveAxis) and **replacement** (new nonzero MoveAxis) are unchanged
  in behavior; they clear/replace the authorization as a side effect of the existing
  manual-component update.

---

## 9. Communication-session ownership

The approved contract distinguishes (from §C.5 / D.1):

- **Ordinary communication loss** — no session teardown (no DTR event in the firmware);
  manual correction continues and is removed only by its 250 ms authorization expiry; base
  tracking and finite movement are preserved. **No global communication watchdog.**
- **Authorization expiry** — removes only the manual component (base/timed preserved).
- **Communication-session replacement** — DTR deassert (port close) then a new session.
  Manual component + authorization are terminated; base tracking, an active timed
  correction (to expiry), pending SlewAndTrack, and an in-progress finite move are
  preserved; all authorizations invalidated; the gateway reconciles (issues STOP).
- **Explicit STOP / hardware fault** — unchanged, via the existing paths.

**Proposed firmware behavior:** on session replacement the firmware invalidates the manual
authorizations. The motors layer exposes `motors_invalidate_move_axis_authorizations()`
(remove the manual components, preserving base + timed, and clear `s_auth`). The *actual*
trigger is a proto-layer concern (§10): in MOUNT v3 the DTR-deassert path
(`proto_on_conn(false)` in `proto_init.c:12-17`) would call it. The `boot_id` is **not**
used to identify session replacement (it identifies a firmware reboot); the DTR event is
the signal.

The precise *firmware* trigger point (DTR-deassert hook versus relying on the gateway's
reconciliation STOP) is flagged as a genuine unresolved decision in §13, because §C.5's
"reconcile (issues STOP)" can be read either way and §D.2 lists "session-replacement" as a
distinct invalidation event.

---

## 10. Transitional MOUNT v2 compatibility and MOUNT v3 activation

- **MOUNT v2 is unchanged** in this increment: `MOVE_AXIS`/`MOVE_AXIS_BOTH` keep their
  current handlers, layout, manual-release, and tracking-restoration semantics
  (`proto_control.c`, `motors_move_axis_speed.c`, `motors_stop.c::motors_manual_finish`).
  The internal authorization mechanism is **not** wired into the v2 MoveAxis flow, so v2
  manual movement remains indefinite until zero/STOP (no premature renewable semantics).
- The internal mechanism is exercised only through the production motors functions via a
  **host surface** (see §11) and later through MOUNT v3.

**Minimal internal integration to support later MOUNT v3 activation** (all in this
increment, none exposed on the v2 wire):

1. Motors: `s_auth[2]`, `motors_move_axis_renew`, `motors_move_axis_expire_check`,
   `motors_invalidate_move_axis_authorizations`, plus clearing `s_auth` in
   `motors_continuous_reset`.
2. The MoveAxis admission already performs the manual-component update; the v3 activation
   only needs to (a) pass the wire `id` as the authorization id, and (b) record the
   deadline at admission.

**Deferred to the coordinated MOUNT v3 migration (not this increment):**
- `MOVE_AXIS_RENEW` command dispatch and the `13 INVALID_AUTHORIZATION` wire mapping.
- `MOVE_AXIS`/`MOVE_AXIS_BOTH` passing the transaction id to the motors layer.
- The DTR-deassert → `motors_invalidate_move_axis_authorizations` hook.
- `operation_id`/`positioning_completed`/`termination_reason` (D33/E368/E375) in STATE.
- Gateway renewal scheduling (100 ms cadence).
- mount_panel changes (none in this increment).

---

## 11. Required regression coverage (test plan)

All tests run against the production motors functions through the host surface (no
production behavior duplicated in wrappers). Proposed `test_move_axis_authorization.py`:

1. **Initial authorization + valid renewal** — authorize RA, renew with the correct id
   before expiry, verify velocity and MRES/chopper unchanged and motion continues.
2. **Renewal extends deadline without changing motion/configuration** — renew mid-flight;
   assert executed displacement continuity and unchanged MRES/chopper.
3. **Independent RA/DEC deadlines** — different velocities/deadlines; one axis expires
   independently.
4. **Expiry removes only the corresponding manual component** — RA expires; assert DEC
   manual (and its authorization) survives, base + timed survive.
5. **Base tracking and timed corrections preserved after expiry** — a maintained session
   with an active guide; expiry removes manual but keeps base + guide.
6. **Rejection of stale/incorrect/expired identifiers** — renew with a wrong id, a replaced
   id, and an already-expired id → all rejected with no state change.
7. **Replacement invalidates the previous authorization** — new MoveAxis on the axis; the
   old id is rejected.
8. **Renewal near the expiry boundary** — renew just before the deadline is accepted; at/after
   it is rejected (half-open interval; the renewal checks the actual monotonic time).
9. **Late renewal does not resurrect expired motion** — after expiry removed the manual,
   a late renewal is rejected and the axis stays stationary.
10. **Explicit cancellation invalidates** — zero MoveAxis; a renewal is rejected.
11. **STOP / limits / hardware fault invalidate** — after each, a renewal is rejected.
12. **Session replacement invalidates** — call
    `motors_invalidate_move_axis_authorizations()`; a renewal is rejected and the manual
    component is removed with base/timed preserved.
13. **Maintained session survives manual authorization expiry** — status stays TRACKING,
    base tracking continues.
14. **Non-maintained session ends after its final correction terminates** — manual
    authorization expiry on the last correction; a surviving timed correction keeps the
    session alive until it ends, then safe rest.
15. **MOUNT v2 unchanged** — the existing `test_unified_tracking.py` and the v2 manual/
    tracking-restoration regressions remain green.

Determinism (E465): the tests use normal simulated time progression (the gptimer mock's
natural clock advancement) and bounded polling, plus a read-only `host_time_now_us()` clock
accessor and the authorization deadline accessor to busy-wait precisely to a boundary.
`host_advance_us()` is **not** used for deadline tests (it fast-forwards the clock without
generator progression and, beyond 5 ms, triggers `GEN_FAULT_EMISSION_DELAY`). Verify executed
positions / stopped positions where applicable, not only flags.

---

## 12. Proposed affected files

- `main/motors/motors_internal.h` — declare `motors_move_axis_renew`,
  `motors_move_axis_expire_check`, `motors_invalidate_move_axis_authorizations`; the
  authorization validity constant (e.g. `MOTORS_MOVE_AXIS_AUTH_MS 250`).
- `main/motors/motors_motion_task.c` — `s_auth[2]`, the three functions, clear `s_auth` in
  `motors_continuous_reset`, and the loop call to `motors_move_axis_expire_check`.
- `test/host/host_main.c` + `test/host/harness.py` — host surface
  `host_move_axis_authorize` / `host_move_axis_renew` / `host_move_axis_invalidate_auths`
  / `host_move_axis_auth_*` accessors.
- `test/host/test_move_axis_authorization.py` — the §11 regression suite.
- `docs/audit/ASTRO01_AUDIT.md` (record the increment), this document.

No generator, `motors_step_generator*.c`, `tmc/*`, `mount_panel`, or profile change.

---

## 13. Genuine unresolved decisions (require owner input)

1. **Session-replacement invalidation trigger.** §D.2 lists "session-replacement" as a
   distinct invalidation event, while §C.5's recovery column says "reconcile (issues STOP)".
   These support two different firmware behaviors:
   (a) the firmware invalidates on the DTR-deassert event itself, or
   (b) the firmware relies on the gateway's reconciliation STOP.
   The analysis proposes (a) — a DTR-deassert hook calling
   `motors_invalidate_move_axis_authorizations()` — but this is a genuine contract
   ambiguity that needs an explicit owner decision before the v3 hook is wired.
2. **Expiry boundary precision.** The contract does not specify whether the deadline instant
   is "still valid" or "already expired." The analysis proposes `now >= deadline` = expired
   (a renewal at the exact instant is a late renewal). Sub-µs and therefore operationally
   immaterial, but worth a one-line owner confirmation.
3. **MOVE_AXIS_RENEW idempotency (E462).** §D.2 says "duplicate renewals must not extend more
   than once"; §PROTO01 §7 does not list `MOVE_AXIS_RENEW` among the cached action commands.
   The absolute-deadline renewal does **not** make retried renewals harmless (a retried
   transaction extends the deadline again at the later time). Whether `MOVE_AXIS_RENEW` must
   be added to the PROTO01 idempotency cache (for exact outcome replay) is a MOUNT v3 protocol
   decision, recorded as an activation dependency; no separate motors-layer replay cache is
   introduced.

The StealthChop admissible-velocity domain remains the open contract question from
ASTRO01.7.2 (audit G.2); it is unrelated to authorization and not reopened here.

---

## 14. Minimal implementation sequence (proposal, after owner approval)

1. Add `s_auth[2]` and clear it in `motors_continuous_reset`.
2. Add `motors_move_axis_renew` (pure read-and-extend / read-and-reject).
3. Add `motors_move_axis_expire_check` and call it from the motion-task loop before
   `coordinator_finalize`.
4. Add `motors_invalidate_move_axis_authorizations` (session-replacement path).
5. Add the host surface and the §11 regression suite.
6. Run the host suite (all profiles) + existing regressions; keep MOUNT v2 behavior green.

---

## 15. Implementation record (E460–E469)

Implemented as proposed, with the concrete corrections below. Each item is source-level
verification only; **no test or build has been executed** — the owner performs all
execution manually. Test implementation, source-level review, and owner-confirmed execution
are distinct and are reported as such.

- **E460 — deadline validation on renewal.** `motors_move_axis_renew` checks the actual
  `esp_timer_get_time()` under the control mutex: `auth_id == 0` is a no-op `OK`; a matching
  id whose `deadline_us <= now` is rejected `INVALID_AUTHORIZATION` even before the
  coordinator processes the expiry; a valid renewal sets `now + 250 ms`. The validity
  interval is half-open.
- **E461 — preserve MOUNT v2 manual movement.** `motors_move_axis_expire_check` requires a
  nonzero authorization id (`s_auth[axis].id != 0`) before treating a manual component as
  expired; a nonzero manual with no renewable authorization is never expired. The v2
  `MOVE_AXIS` handlers are unchanged and not wired to the authorization.
- **E462 — renewal idempotency.** The absolute-deadline claim was corrected; end-to-end
  duplicate-renewal protection is a MOUNT v3 dependency on the PROTO01 idempotency/replay
  cache. No separate motors replay cache is introduced. The renewal command transaction id
  is distinct from the originating authorization id.
- **E463 — atomic initial authorization and replacement.** `motors_move_axis_authorize`
  serializes admission, manual-component publication and authorization establishment under
  the control mutex, reusing `motors_continuous_start` for the atomic initial session and
  `motors_continuous_set_manual` for updates; the authorization is established only after
  successful admission + publication. A rejected request preserves the previous manual,
  authorization ids/deadlines, base/timed, session and configuration. A zero velocity
  cancels only that axis.
- **E464 — coordinator integration and timing.** `motors_move_axis_expire_check` is called
  from the existing motion-task loop before `coordinator_finalize`, on the existing 50 ms
  poll and monotonic time source (no new timer/task/watchdog). It removes only the expired
  axis's manual component (single candidate update when both expire together), preserves the
  other axis and base/timed, and invalidates the affected authorization only after a
  successful removal (a failed publication latches a hardware fault, never silently
  ignored). D22 and D23 are preserved. The 50 ms poll is not described as a worst-case
  bound.
- **E465 — deterministic test timing.** Deadline tests use normal simulated time progression
  (the gptimer mock), a bounded `_wait_time()` helper (a bounded wall-clock deadline, not an
  unbounded busy-wait, so a stalled simulated clock fails the test), and a read-only
  `host_time_now_us()` clock accessor plus `motors_move_axis_auth_deadline` to approach a
  boundary precisely. `host_advance_us` is not used for deadline tests (it fast-forwards the
  clock without generator progression and, beyond 5 ms, triggers `GEN_FAULT_EMISSION_DELAY`).
  The exact `now == deadline` instant is not asserted — only the at-or-after observation — and
  no clock-freeze test seam is introduced.
- **E466 — reject unauthorized nonzero MoveAxis.** `motors_move_axis_authorize` rejects a
  nonzero velocity with `auth_id == 0` as `INVALID_AUTHORIZATION` before any movement,
  session, configuration or authorization side effect (D30). Zero-velocity cancellation and
  the zero-id no-op renewal are unchanged.
- **E467 — selective session invalidation.** `motors_invalidate_move_axis_authorizations`
  determines which axes hold renewable authorizations first, removes only their associated
  manual components (a single candidate update), and is a no-operation when neither axis has
  one; unrelated manual components, base and timed components are preserved.
- **E468 — locking contract.** The four authorization entry points acquire the control mutex
  internally (the header now states this explicitly); no recursive acquisition is possible
  (their callees — `motors_continuous_start`/`motors_continuous_set_manual`/`motors_continuous_apply`
  — require the caller to hold it and do not re-acquire it, and the fault path takes the
  state lock, not the control mutex). The renewal reads the ERROR status under `motors_state_lock`
  so an authorization cannot be renewed after a fault has invalidated the session.
- **E469 — cancellation and invalidation ordering.** Cancellation and session invalidation now
  remove the manual component first and invalidate the authorization only after successful
  publication, matching the expiry path; an authorization never disappears while its manual
  component remains admitted and executing, and a failed publication uses the existing global
  fault-termination path.
- **E470 — renewal deadline test clock progression.** Owner-executed `make -C test/host
  test-all` (NRM-HA) reported 264 executed, 263 passed, 1 failed; the single failure was
  `test_valid_renewal_extends_deadline` at `assertGreater` with `75049487 not greater than
  75049487`. **Root cause (confirmed, test-side):** `esp_timer_get_time()` is the deterministic
  virtual clock advanced only by the gptimer mock's ISR (a background pthread), not by wall
  clock. The test renewed immediately after admission, before any ISR advanced the clock, so
  admission and renewal read the same `now` and the production contract `deadline = now +
  250000` legitimately produced equal deadlines. **Correction (test-only):** the test now
  waits ~100 ms of normal simulated time (bounded `_wait_time`), asserts it is still before the
  original deadline, renews, then asserts the new deadline is strictly greater. **E470 passed
  in the latest owner execution** (all 25 authorization tests passed); the fixed 5000 µs
  tolerance was then replaced by bounding the new deadline within `[before, after] + 250 ms`
  around the renewal (no arbitrary tolerance). Production code is unchanged; `assertGreater`
  was not weakened.
- **E471 — intermittent emission-delay test admission failure (test/harness, confirmed;**
  **validation pending).** Owner-executed `make -C test/host test-all` (NRM-HA) reported 264
  executed, 263 passed, 1 failed; the single failure was
  `test_emission_delay.EmissionDelayTests.test_at_boundary_no_fault`, whose initial
  `host_enqueue_slew(5.0, 0.0, 4.0)` returned 0 (not 1), following `test_above_recovery_ceiling_fault`.
  **Root cause (confirmed at source level):** the coordinator (a background pthread) re-observes
  `gen_hw_fault()` on every poll and re-latches the fault via `motors_enter_hardware_fault`
  (status → ERROR), racing `host_reset()`; the reset previously set `status = READY` *before*
  clearing the generator fault latch, so a stale re-latch left status ERROR and
  `motors_admission_open()` refused — the next test's slew admission then failed. This is a
  test/harness isolation race, not a REF02 recovery-ceiling defect. **Correction (harness):**
  `host_reset()` now clears the generator fault latch *before* waking the coordinator, and
  re-asserts `READY` after all fault/error clearing before reopening admission. The emission
  tests also report `state_summary()` on slew-admission failure (using the E444 active-latch vs
  historical-reason distinction). Production code is unchanged. E471 is **not** marked resolved
  until the owner re-runs the suite.

**Files modified:** `main/motors/motors.h`, `main/motors/motors_internal.h`,
`main/motors/motors_motion_task.c`, `test/host/host_main.c`, `test/host/harness.py`,
`test/host/test_move_axis_authorization.py` (new), `test/host/test_emission_delay.py`,
this document, `docs/audit/ASTRO01_AUDIT.md`.

**Remaining limitations / contract blockers:**
1. §13.1 (session-replacement invalidation trigger) and §13.2 (expiry-boundary precision)
   remain owner-acceptance items; the implementation follows the instruction's half-open
   semantics and firmware-owned `motors_invalidate_move_axis_authorizations`.
2. End-to-end duplicate-renewal protection and the wire mapping are MOUNT v3 activation
   dependencies (E462), not implemented here.

---

## Conclusion

Renewable MoveAxis authorization is implemented as a small, well-bounded addition to the
ASTRO01.7.2 mechanism: per-axis `{authorization_id, deadline}` state owned by the motors
layer under the existing control mutex, a coordinator-driven expiry check on the existing
50 ms poll, an absolute `now + 250 ms` half-open deadline, and invalidation folded into
`motors_continuous_reset` (STOP/park/manual-finish/limit/recovery/reboot) plus a fault check
in the renewal. No new movement engine, planner, state machine, timer, task, or watchdog is
introduced. The internal mechanism is implemented at source level and left un-wired on the
MOUNT v2 wire; no host test has been executed by this analysis. The §13 items and the E462
MOUNT v3 dependencies remain open pending owner review and validation. ASTRO01.7.3 stays
open.
