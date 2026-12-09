# ASTRO01 — MOUNT v3 command semantics vs real astronomical use cases

Temporary review (suspends the A3-replacement implementation). This document evaluates whether
D28 admission restrictions unnecessarily expose mechanical transitions to Go, and whether the
firmware should own more of the safe transition/admission. **No production change; owner approval
required.** Referenced from `ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md`.

## 1. Command inventory (18 commands, MOUNT v3)

| id | Command | Purpose | Current admission (source) |
|---|---|---|---|
| 0 | HANDSHAKE | session auth | always |
| 1 | CAPS | capabilities | always |
| 2 | STATE | mechanical state | always (read) |
| 3 | CONFIG_GET | limits + revision | always (read) |
| 4 | CONFIG_LIMITS | set operational limits | `motors_set_limits` (REST-only; see §4) |
| 5 | SLEW_TO | absolute finite positioning | REST only (D28) |
| 6 | TRACKING_START | start maintained base | REST only (`motors_tracking_start` returns BUSY when already TRACKING) |
| 7 | TRACKING_UPDATE | hot base-velocity update | TRACKING only |
| 8 | TRACKING_STOP | stop maintained base/session | TRACKING only (NOT_READY otherwise) |
| 9 | SLEW_AND_TRACK | absolute positioning + resume tracking | REST only |
| 10 | MOVE_AXIS | renewable manual correction | REST or TRACKING (D28) |
| 11 | MOVE_AXIS_RENEW | renew per-axis authorization | valid auth id |
| 12 | PULSE_GUIDE | timed correction | TRACKING only |
| 13 | STOP | global stop | always |
| 14 | SET_HOME | redefine HOME | REST, position-certain (safety) |
| 15 | PARK | park | REST/TRACKING (firmware owns the transition) |
| 16 | UNPARK | unpark | PARKED only |
| 17 | RESET | reboot | always |

## 2. Finite positioning — proposed: admit SLEW_TO / SLEW_AND_TRACK from TRACKING

**Use case.** GOTO while tracking, GOTO while a manual correction or guide pulse is active, and
re-issuing a GOTO to a new target during an existing slew. Today Go must call
`closeContinuousForFinite` (TRACKING_STOP first) — the source of E532/E533 when a caller (UI
`MoveAxisBy`, `FindHome`) forgets to. That "close first" sequence is Go-duplicated mechanical
preparation with no real benefit.

**Proposed.** The firmware admits SLEW_TO and SLEW_AND_TRACK from any non-parked, non-error state
(REST, TRACKING-maintained, TRACKING-manual-only, a pending guide pulse, or a finite slew in
progress). On admission the firmware itself:
1. validates the destination **before** disturbing the current motion (an invalid destination is
   rejected and the existing movement is untouched);
2. safely terminates the current motion (STOP / TRACKING_STOP / manual-cancel / pulse-cancel) and
   drains the generator to the exact transition;
3. executes the requested absolute destination (REF02 exact positioning, safe MRES).

A finite slew in progress is **replaced** by the new valid destination (not queued, not rejected
with BUSY) — matching the historical "latest absolute target wins" intent and eliminating the Go
"is it safe to re-slew?" dance.

**Removed in Go.** `closeContinuousForFinite` + the TRACKING_STOP/SLEW_AND_TRACK split; E532/E533
(consumer D28 defects); the `slewing`→`close`→`slew` compound. The `SlewTo` public method becomes a
single `SlewTo`/`SlewAndTrack` call.

**Safety.** Unchanged: mechanical limits, REF02, MRES selection, pulse generation, termination
reasons. The firmware keeps ownership of the safe transition. Go keeps astronomy (destination
planning) and arrival prediction (which reads fresh STATE).

## 3. Continuous motion

- **TRACKING_START idempotence.** START when maintained tracking is already active is a no-op
  (not BUSY). START during a MoveAxis-only session is admitted (add the base to the existing
  manual component) subject to velocity ceilings. START during a finite slew is rejected (still a
  finite op, D28), or — see §2 — superseded by a SLEW_AND_TRACK.
- **TRACKING_STOP semantics.** STOP the **base** velocity only, not the entire continuous session:
  cancelling tracking must leave an independent manual correction running (preserve B+M
  independence). A distinct "stop base" result is needed; terminating the whole session remains the
  global STOP's job. STOP when already REST is a no-op (idempotent), eliminating the current
  NOT_READY → Go reconciliation.
- **Tracking disable during pending SlewAndTrack.** A disable issued while a SLEW_AND_TRACK is
  positioning must be recorded so the completion does **not** resume tracking (drop the pending
  continuation), rather than the current Go behavior of surfacing NOT_READY.

**Removed in Go.** The `SetTracking` idempotence short-circuit + INVALID_STATE reconciliation
becomes firmware idempotence; the manual-only vs maintained distinction remains a firmware flag,
not a Go predicate.

## 4. Other operations

- **PARK / UNPARK idempotence.** PARK when already PARKED and UNPARK when already REST are no-ops
  (no error), removing Go's conditional `unpark`/`park` checks in cleanup.
- **CONFIG_LIMITS while PARKED.** Admitted (limits are configuration, not motion); the current
  REST-only restriction unnecessarily blocks pre-park limit setup. Safety limits still enforced at
  motion admission.
- **SET_HOME.** Unchanged: reference authority and the "never auto-recover position_uncertain"
  restriction remain firmware-owned.
- **STOP.** Unchanged: always available, global, idempotent, drains and keeps position exact.

## 5. Admission/transition matrix (current → proposed)

| Command | Current | Proposed | Rationale |
|---|---|---|---|
| SLEW_TO / SLEW_AND_TRACK | REST | REST, TRACKING, manual, pulse, or in-flight slew (replace) | firmware owns safe transition; kills E532/E533 |
| TRACKING_START | REST | REST, or TRACKING-manual (add base); no-op if already maintained; reject during slew | idempotence + B+M independence |
| TRACKING_STOP | TRACKING | TRACKING-maintained (stop base only); no-op if already no-base | base vs session distinction |
| MOVE_AXIS | REST/TRACKING | unchanged | already correct |
| PULSE_GUIDE | TRACKING | TRACKING (any continuous session) | unchanged |
| PARK / UNPARK | strict | idempotent no-op | cleanup simplification |
| CONFIG_LIMITS | REST | REST or PARKED | configuration, not motion |
| STOP / SET_HOME / RESET | — | unchanged | safety |

## 6. Go simplification summary

- Remove `closeContinuousForFinite` and the TRACKING_STOP/SLEW_AND_TRACK split (`slew.go`).
- Remove E532/E533 (consumer D28 defects) — no Go mechanical preparation.
- Remove the `SetTracking` idempotence + INVALID_STATE reconciliation (firmware idempotence).
- Remove the conditional `park`/`unpark` in Alpaca cleanup.

## 7. Protocol / compatibility

Wire format and command ids are preserved; only the **admission result** of existing commands
changes (BUSY/NOT_READY → success/no-op for the idempotent cases). This is a firmware-semantics
change requiring firmware implementation and host/CDC regression updates; it is **not** a protocol
version bump. Existing tests that assert the strict D28 rejection must be updated to the new
idempotent/transition semantics (not weakened — re-specified).

## 8. Required regression coverage

Firmware host/CDC: SLEW_TO from TRACKING (maintained, manual, pulse) with correct termination and
exact arrival; re-slew replacing an in-flight slew; invalid destination leaves existing motion
untouched; TRACKING_START/STOP idempotence; base-stop leaves manual running; tracking-disable drops
SlewAndTrack resume; PARK/UNPARK idempotence; CONFIG_LIMITS while parked. Go: remove the close-first
compound; verify a single SlewTo/SlewAndTrack call; verify SetTracking no longer reconciles.

---

## Revision 2 — consolidated functional contract (owner refinement)

> **Supersession note.** Revision 2 **supersedes** Revision 1 where they conflict. In particular,
> Revision 1 §2 proposed "an in-flight slew is replaced"; the owner's refined contract (§3 below)
> instead **rejects** SLEW_TO/SLEW_AND_TRACK during an existing finite positioning operation —
> changing an active GOTO requires STOP then a new GOTO, with **no** destination queue or trajectory
> replacement. The admission matrix in Revision 1 §5 is updated accordingly in §9–§13.

### 9. Unified TRACKING command

Replace `TRACKING_START(ra, dec, max_expected_dps)` + `TRACKING_UPDATE(ra, dec)` with one
`TRACKING(ra_velocity_dps, dec_velocity_dps)`: from REST it establishes maintained tracking; from
TRACKING it establishes/updates the base without interruption; identical requests do not
reconfigure. Validate the complete candidate before applying. Reject during finite positioning,
PARKED or ERROR. **Remove `max_expected_velocity_dps`** from the protocol. `SLEW_AND_TRACK` becomes
`SLEW_AND_TRACK(ra_deg, dec_deg, ra_velocity_dps, dec_velocity_dps)` — the firmware knows tracking
velocities but **not** astronomical tracking modes (sidereal/lunar/solar/custom are Go's).

### 10. Continuous-motion dimensioning (firmware-owned MRES)

Distinguish: maximum admitted continuous velocity **2.5 °/s**; maximum manual velocity **2 °/s**;
experimental MRES dimensioning velocity **3 °/s**; normal pulse budget **20,000 pulses/s per axis**;
physical MRES maximum **128** (not 256 — do not confuse REF02 canonical resolution with physical
microstepping). Pulse frequency = v × gear_ratio × MRES / full_step_deg.

| Profile | Motor | Reduction | Full-step | MRES | Microstep quantum | Pulse @3°/s |
|---|---|---|---|---|---|---|
| NRM-HA | 0.9° | 300:1 | 0.003° | 16 | 0.0001875° | 16,000/s |
| BFT | 0.9° | 500:1 | 0.0018° | 8 | 0.000225° | ~13,333/s |
| Monturita | 1.8° | 4:1 | 0.45° | 128 | 0.003515625° | ~853/s |

(Motor step angles and reductions from the firmware profiles: NRM 0.9°/300:1, BFT 0.9°/500:1,
Monturita 1.8°/4:1. Parameters stay configurable per profile. Physical optimization/resonance is
deferred — no accuracy claim without owner measurement.)

### 11. Tracking termination (TRACKING_STOP is explicit; TRACKING(0,0) is not termination)

`TRACKING(0,0)` is a **valid zero-base-velocity maintained tracking request**, not an implicit
STOP: a maintained tracking operation may temporarily carry zero base velocity. Only
`TRACKING_STOP` explicitly terminates the continuous movement; `STOP` remains the global
termination command. `TRACKING_STOP` matrix: REST → OK (no effect); TRACKING → terminate the
continuous session (manual + timed components); SLEWING → reject (including a pending SlewAndTrack
continuation — never report success while a continuation may later start tracking); PARKED → OK (no
effect); ERROR → reject and preserve the safety state. `STOP` remains the explicit interruption of
finite positioning.

### 12. MoveAxis / PulseGuide

Independent per-axis MoveAxis with renewable authorization; a new valid MoveAxis replaces that
axis's manual velocity; zero cancels that axis only. PulseGuide is rejected when either manual
MoveAxis is active or maintained tracking is absent (INVALID_STATE, never queued/deferred). The
**unresolved** transition — whether an active PulseGuide is cancelled immediately when MoveAxis
starts — is a remaining owner decision; the simplest coherent behavior is "MoveAxis admission
cancels the active pulse" (single transition owner, no pulse/manual coexistence), pending approval.

### 13. Renewal / PARK / UNPARK / reference

`MOVE_AXIS_RENEW` is authorization processing only — never creates movement, never recovers an
expired/cancelled/superseded authorization. **PARK is admitted from REST, TRACKING and SLEWING**: the
firmware safely terminates existing motion, cancels corrections and pending continuations,
invalidates manual authorizations, and establishes PARKED; repeated PARK is a no-op; ERROR is
preserved (PARK never hides an ERROR). Go must **not** issue STOP before PARK. UNPARK only from
PARKED. SET_HOME requires REST and explicit authorization; `position_uncertain` alone does **not**
prohibit an explicitly authorized reference establishment at mechanical rest (it is not
auto-recovery). CONFIG_LIMITS from REST or PARKED (no movement, no reference change). STOP available
in every state.

### 14. Protocol compatibility

**Target MOUNT protocol v4.** 17 active commands: **id 6 is retained for the unified `TRACKING`**;
id 7 (TRACKING_UPDATE) is **retired**; all other identifiers are preserved. `max_expected_velocity_dps`
is removed from the TRACKING payload, but `max_continuous_dps` remains in CAPS as a mechanical
capability. Because existing command payloads (TRACKING, SLEW_AND_TRACK) are no longer wire-compatible,
the protocol version bumps to **v4** — no dual-protocol implementations or compatibility shims; the Go
mirror and the specification are synchronized; accessory protocols are unchanged. Affected ADRs: D14,
D15, D17, D20, D22, D23, D25, D27, D28, D29, D37 (superseding decisions must be recorded, not silently
overwritten).

### 15. Centralized Go coordination (unchanged direction)

One `opMu` per mount above the transport; every firmware round-trip (motion, compound, renewal,
cache refresh, config, session replacement) under it; cache-only reads independent. Remove the A3
epoch/admission/stop-pending/reconciliation machinery and the now-obsolete `closeContinuousForFinite`
and `SetTracking` reconciliation (their guarantees become firmware admission + `opMu`). Preserve
PERF01 (800 ms TTL, coalescence, invalidation, session isolation), session identity, authorization
safety, and STOP. **No STOP or renewal latency is guaranteed**: the documented 5-second transport
timeout is not below the 250 ms authorization lifetime, so a degraded round-trip can exceed the
renewal deadline — this is a transport/firmware failure, not a coordination guarantee, and must be
evaluated through owner validation, not claimed.

### 16. Owner-approved decisions (final — supersede prior "pending")

All previously pending decisions are now **owner-approved** (recorded in K.3.132): (1) a valid
nonzero MoveAxis cancels active PulseGuide on both axes; (2) TRACKING_STOP terminates all continuous
movement — OK/no-op in REST and PARKED, reject in SLEWING and ERROR; (3) TRACKING during MoveAxis
establishes/updates the base while preserving manual movement; (4) MOVE_AXIS_RENEW processes
authorization ids in every state, never initiating movement; (5) PARK rejects and preserves ERROR;
(6) MOUNT protocol v4 (id 6 = TRACKING, id 7 retired, other ids preserved, `max_continuous_dps`
retained in CAPS); (7) max continuous 2.5 °/s, manual 2 °/s, MRES dimensioning 3 °/s, configurable
per profile; (8) firmware C first, Go later. The 12×5 = **60 baseline** state-command combinations
require explicit, traceable regression coverage.

### 17. Normative command admission / transition matrix (v4 target)

This is the single authoritative matrix. Historical D28 admission and Revision 1 recommendations are
**superseded** where they conflict.

| Command (v4) | Admission | Behavior |
|---|---|---|
| HANDSHAKE / CAPS / STATE / CONFIG_GET | always | reads/auth |
| CONFIG_LIMITS | REST, PARKED | validate + persist; no motion, no reference change |
| SLEW_TO | REST, TRACKING (maintained/manual/pulse) | reject during SLEWING; validate before terminating; safe terminate; exact arrival; rest |
| SLEW_AND_TRACK | REST, TRACKING (maintained/manual/pulse) | reject during SLEWING; validate; safe terminate; exact arrival; then start tracking velocities |
| TRACKING(ra_vel, dec_vel) | REST, TRACKING | establish/update base; zero base is valid; no-op on identical; reject during SLEWING/PARKED/ERROR |
| TRACKING_STOP | TRACKING | terminate continuous session (manual + timed); REST/PARKED OK; SLEWING reject; ERROR reject |
| MOVE_AXIS | REST, TRACKING | per-axis renewable manual; replace same-axis velocity; zero cancels that axis |
| MOVE_AXIS_RENEW | any (authorization) | never creates motion; never recovers expired/cancelled/superseded |
| PULSE_GUIDE | TRACKING (maintained, no manual) | timed correction; reject when manual active or no tracking; INVALID_STATE |
| STOP | every state | global terminate; drain; keep position exact |
| SET_HOME | REST + authorization | reference establish; not auto-recovery |
| PARK | REST, TRACKING, SLEWING | safe terminate + cancel + invalidate + PARKED; idempotent; ERROR preserved |
| UNPARK | PARKED | unpark |
| RESET | always | reboot |
