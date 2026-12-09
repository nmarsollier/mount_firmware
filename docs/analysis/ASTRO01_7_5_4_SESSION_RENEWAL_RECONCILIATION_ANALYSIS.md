# ASTRO01.7.5.4 — Session lifecycle, authorization renewal and reconciliation (analysis)

**Status:** **closed** — owner-validated Go development checkpoint (K.3.84). The A3
architecture is implemented and its deterministic regressions written; the owner confirms
`go build ./...`, `go vet ./...`, the focused race-enabled regression, `go test -race
./internal/...` and `go test ./internal/...` succeeded. That confirmation is **reported
owner execution, not independently inspected logs**; exact counts/durations/coverage are not
restated. A race-enabled pass does not establish exhaustive concurrency correctness, and a
Go pass does not establish physical CDC timing, integrated replay or real-device renewal
timing — those remain deferred to ASTRO01.7.5.5 and physical validation. The firmware is
frozen and unchanged.

**Scope.** The next increment must (a) schedule MoveAxis authorization renewal on the
gateway so manual continuous motion survives the firmware's 250 ms renewable
authorization lifetime, and (b) prevent obsolete application intent from issuing new
movement commands after it has been invalidated. This document is the final A3 design and
implementation record. Nothing here is presented as validated.

**Revision 3 (final design).** A3 is the selected direction; A1 and A2 are not reopened.
This revision resolves the owner's final design details: (1) the pending-STOP admission
policy (register invalidation at request, reject new movement while pending, allow only
after successful completion); (2) authorization publication *within* the transport
serialization boundary (removing `authWire`); (3) renewal admission against
pending-termination; (4) a monotonic no-catch-up worker schedule with no redundant
`inFlight` flag; (5) incompatible-composite interactions resolved by the firmware's D28
admission rather than a new gateway lock; (6) corrected failure/reconciliation accuracy
(`onSessionError` disconnects only on `handshake_required`; real MOUNT v3 result names);
(7) a completed deterministic regression plan.

**Revision 4 (implementation).** The A3 design is implemented in the Go gateway (§Implementation
record) with one mandatory correction to §2.3: the pending-STOP counter decrements on
**completion (success or explicit rejection)**, not only on success, so a failed STOP
never leaves a cumulative residue and a subsequent successful STOP leaves no residual —
the firmware's own latched-ERROR or closed-admission state is what refuses new motion
after a rejection, and the gateway surfaces the error rather than treating it as clean
termination.

**Revision 5 (independent review corrections).** An independent review of the written
implementation identified the following confirmed defects, all corrected here (recorded
in the audit K.3.81): (1) session isolation — authorization publication, clearing,
renewal application, pending-STOP decrement, renewal-worker start/kick and epoch
advancement now all verify the originating client under `m.mu`, so an obsolete session
cannot mutate a replacement session; (2) partial `MoveAxisSpeed` success — each accepted
nonzero axis now starts/kicks renewal independently; (3) responses are validated
(result ok, not malformed, correct arity and, for renewal, valid outcome fields) before
publication; (4) renewal outcome publication moved inside `reqMu` (the post-response
hook) with compare-and-apply; (5) renewal errors are classified — `handshake_required`
invalidates the logical session, a local veto is ignored, other failures follow the
existing session lifecycle; (6) `limitsMu` now also covers the reset-to-default path and
the from-current read-modify-write is session-bound; (7) the STOP-rejection claim is
corrected: `internal` = latched ERROR, `invalid_state` = closed admission without ERROR.
No new finding identifier was allocated — these are corrections to the unvalidated A3
implementation, not new product findings.

**Revision 6 (focused follow-up review).** A focused static review accepted the
session-identity checks, independent renewal startup, serialized renewal publication and
renewal `handshake_required` handling, and identified the following further corrections
(recorded in the audit K.3.82): (1) `MoveAxisSpeed` now processes the session-relevant
outcome of *both* executed requests before returning, so a second-axis `handshake_required`
is never masked by a first-axis ordinary domain rejection, and `isDomainRejection` no
longer classifies `handshake_required` as a benign per-axis rejection; (2) the async
renewal regressions use a command-aware transport seam so the prompt renewal worker cannot
misalign a fixed response sequence; (3) the renewal-outcome validation is consolidated
into `mountproto.RenewOutcomes` (a single authoritative path) and the mount no longer
carries a parallel parser; (4) `clearLimitsToDefault` binds its capability defaults to the
same captured session as the write; (5) session-isolation regressions exercise a genuine
replacement session, including a reused transaction id; (6) the `stop.go` rejection comment
is synchronized with the firmware result-code contract (`internal` = latched ERROR,
`invalid_state` = closed admission without ERROR). No new finding identifier was allocated.
Remaining limitation (reported, not resolved): the mount's publication hooks retain a
one-line structural guard (result ok, not malformed, arity) because a fully single-path
would require moving `mountproto`'s result classification into the transport's `reqMu`
section — a disproportionate change for a bounded guard.

**Revision 7 (focused test corrections only).** No production code changed. The
deterministic regressions were corrected so they do not assume a fixed transaction-id
order (a prompt renewal may consume an intermediate id), read shared session state through
`currentAuthIDs(c)`/`m.mu` rather than directly, establish a controlled replacement-session
renewal worker to verify obsolete `ensureRenewal`/`kickRenewal` are no-ops on its identity,
stop channel and kick channel, and verify — via the command-aware transport seam — that an
accepted partial-success authorization is actually submitted for renewal. Recorded in the
audit K.3.83. Remaining coverage limitations are unchanged and explicit: operation-level
interleavings (actual AbortSlew vs a global invalidator, timer no-catch-up, overlapping
STOP, delayed STOP from an obsolete session) and renewal-timing validation remain deferred
to owner execution; no exhaustive concurrency-correctness claim is made.

**Closure (ASTRO01.7.5.4 closed).** The owner confirms the Go validation commands
(`go build ./...`, `go vet ./...`, the focused race-enabled regression, `go test -race
./internal/...`, `go test ./internal/...`) completed successfully. This is owner-confirmed
execution, not independently inspected logs; exact counts/durations/coverage are not
restated. A race-enabled pass does not establish exhaustive concurrency correctness, and a
Go pass does not establish physical CDC timing, integrated replay, or real-device renewal
timing — those are deferred to ASTRO01.7.5.5 and physical validation (audit K.3.84). The
follow-on integrated-validation plan is
`docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md`.

**Deferred findings resolved by design (not implemented).** E484 (renewal scheduling),
E486 (integrated replay), E487 (session replacement). E530 is preserved; its remedy is A3
as refined here. D01–D37, REF02, AST-000, SAFE-002, PROTO01 and PERF01 are preserved. No
new finding identifier is allocated.

---

## 1. Source inventory (abridged — unchanged from revision 2)

Firmware: `proto_init.c` (DTR teardown + selective auth invalidation), `proto_dispatch.c`
(handshake gate, dispatch, collision), `proto_control.c:71-141` (MOVE_AXIS/RENEW),
`proto_action.c:21-55,156-229` (idempotency cache; STOP/SET_HOME/PARK/UNPARK/RESET),
`motors_motion_task.c:477-739` (authorize/renew/expire/invalidate), `motors_stop.c:126-171`
(STOP barrier). Gateway: `proto/csv.go:45-289` (`reqMu`, `roundTrip`, `beforeWrite`
under `reqMu`, `closed` guard, `c.fail()`); `events/writer.go:75-83` (audit hook blocks
on a bounded channel under `events.mu.RLock`); `mountproto/cmd.go` (command ids; result
codes `0 ok, 1 invalid_request, 2 handshake_required, 3 incompatible_protocol, 4 internal,
10 out_of_range, 11 invalid_state, 12 position_uncertain, 13 invalid_authorization`);
`mountproto/{control,action,client}.go`; `mount/{mount,slew,move_axis,tracking,stop,
guide,park,reset,limits,move_relative}.go`. `onSessionError` disconnects **only** on
`handshake_required` (`mount.go:297-303, 453-456`).

---

## 2. Application-intent model and the pending-STOP admission policy

### 2.1 Intent context and invalidation

A motion operation captures an **intent context** `{c, epoch}` at its **entry**, coherently
with its session capture under `m.mu.RLock`, before any observation. `intentEpoch` is the
monotonic generation of the current motion intent. A small set of **invalidators**
(§2.2) increments it; compatible base/manual/pulse (B+M+P) operations do **not** increment
it, so concurrent compatible operations proceed and are ordered by the firmware's D28
admission.

### 2.2 The pending-STOP policy (approved)

Global STOP is the only invalidator with a *pending* phase; PARK, RESET and tracking
disable have distinct semantics (§2.3). The policy:

1. **Register** the invalidation when STOP is *requested* (increment `intentEpoch` and set
   a pending flag).
2. **Invalidate** previously-captured incompatible motion intents (the epoch increment).
3. **Reject** new movement requests initiated while STOP remains pending — do **not**
   queue them for execution after STOP.
4. **Allow** genuinely new movement only after **successful** STOP completion, subject to
   the normal session and firmware admission.
5. **Do not** interpret an explicit rejection or an ambiguous STOP completion as
   successful termination.

### 2.3 Minimal mechanism: `stopPendingCount`

- `stopPendingCount int` under `m.mu` (a counter, not a state machine, not a command
  queue). It is a **gate on new movement**, not a permanent motion inhibit.
- `m.Stop()`: `stopPendingCount++` and `intentEpoch++` **atomically with a
  session-identity check** (`beginStop` returns false if the client is no longer current,
  so a STOP racing a session replacement cannot leak an increment), then `c.Stop()`.
- On **completion** — success (result `ok`) *or* explicit rejection (`internal`, etc.) —
  `stopPendingCount--`: the request is no longer pending. This is a "pending requests"
  counter, not a "termination confirmed" latch, so a rejected or failed STOP never leaves
  an accidental permanent increment and a subsequent successful STOP leaves no residual
  count. After a rejection the firmware either latched ERROR (`internal` ← HARDWARE_ERROR)
  or closed admission without latching ERROR (`invalid_state` ← NOT_READY, generator rest
  not confirmed); in both cases it refuses new motion independently, and the gateway
  surfaces the error rather than treating it as clean termination. (This is the mandatory
  correction of Revision 4 — the earlier "decrement only on success" would have become a
  cumulative failure latch.)
- On **ambiguous** completion (timeout/transport failure): `c.fail()` → `watch` →
  `disconnect` resets the counter; the session is dead, so the gate is moot.
- On `handshake_required`: `onSessionError` → `disconnect` resets the counter.
- `disconnect` always resets `stopPendingCount = 0`.

**Overlapping STOP requests.** Two concurrent STOPs each increment; each successful
completion decrements. The counter (not a boolean) ensures a new movement is rejected
while *any* STOP is still pending; a boolean cleared by the first completion would admit
movement while a second STOP was still draining.

**Distinct invalidator semantics.** PARK is synchronous — after `PARK` returns `ok` the
mount is PARKED and the firmware refuses motion, so PARK needs no pending gate (only the
epoch increment to invalidate concurrent composites). RESET disconnects. Tracking disable
(`SetTracking(false)`) terminates only the tracking component and does **not** gate new
manual/pulse motion (B+M+P preserved outside the termination boundary): it only increments
the epoch. Only global STOP has the pending-gate.

### 2.4 Admission predicate

The motion-operation predicate, checked inside `reqMu` before the write (§4), is:

```text
m.current(c) && !sessionDead(c) && intentEpoch.Load() == capturedEpoch && stopPendingCount == 0
```

The `stopPendingCount == 0` term is what rejects a new movement initiated while STOP is
pending (its epoch equals the post-increment epoch, so the epoch term alone would admit it).

---

## 3. Authorization publication — apply within the transport serialization boundary

### 3.1 The problem with a guarded post-response store

A delayed MOVE_AXIS outcome can overwrite later state: `MOVE_AXIS 125` succeeds, its
outcome is delayed, `STOP 126` succeeds and clears `authID`, then the delayed `125` is
applied. An `authWire` guard fixes this only if *every* authorization-affecting command
(including STOP and the internal TRACKING_STOP/STOP prerequisites that do not increment
the epoch) also advances the marker — which requires exposing the wire id of commands that
currently discard it (`Stop`, `TrackingStop` return `error` only). That is more durable
state and more signature churn than the problem warrants.

### 3.2 Recommended: publish inside `reqMu`

Give the transport's `roundTrip` an optional **post-response hook** invoked **inside
`reqMu`** after a successful (`ok`) response is received and parsed, and **before `reqMu`
is released**. The mount passes, for every authorization-affecting command, a closure that
updates the per-axis `authID` store under `m.mu`:

- `MOVE_AXIS` nonzero success → `authID[axis] = resp.ID` (the wire id **is** the
  authorization id, D30);
- `MOVE_AXIS` zero success → `authID[axis] = 0`;
- any command whose firmware effect terminates the continuous session (STOP, tracking
  termination, PARK, RESET, session reset — per the firmware termination matrix C.5)
  → clear both axes;
- `MOVE_AXIS_RENEW` → per-axis compare-and-apply (§3.3).

Because the store runs before `reqMu` is released, **store order equals admission order**:
a "delayed application" window cannot exist, and `authWire` (and any other additional
ordering state) is unnecessary. This is the minimum-sufficient state: the only durable
authorization state is `authID[2]` (plus the in-flight renewal's ephemeral sent ids in its
closure).

**Verified preconditions.**

- **`NextID` allocation order == wire admission order.** `NextID` is called inside
  `roundTrip` after `reqMu.Lock` (`csv.go:195-202`), so ids are allocated in `reqMu`
  order; the write follows in the same critical section. A request rejected after
  allocation (framing/`ctx`) consumes an id but is never written, so the *written* commands
  are a monotonic subsequence in the same order — monotonicity, not contiguity, is what
  matters.
- **Identifier rollover.** `NextID` wrap fails the session (`csv.go:94-100`); `authID` is
  session-scoped and cleared on `disconnect`, so rollover cannot collide within a session.
- **Lock order.** The hook introduces `reqMu → m.mu.Lock` (write). No path holds `m.mu`
  and then acquires `reqMu` (`loadState`/`readState`/`readConfig` release `m.mu` before any
  round-trip; `captureSession` never calls the transport; `disconnect` calls `c.Close()`,
  which does not take `reqMu`, `csv.go:102-113`). The admission predicate takes
  `m.mu.RLock` (before the write) and the hook takes `m.mu.Lock` (after the response) at
  disjoint points of the same critical section — sequential, not nested. Acyclic, no
  deadlock.

### 3.3 Renewal compare-and-apply (retained)

The renewal's *sent* ids are captured at tick time and can be stale by the time the
renewal is admitted (a cancel/replace completed while the renewal was queued on `reqMu`).
The post-response hook therefore still compares against the current id: on a per-axis
`13`, clear `authID[axis]` **only if** `authID[axis] == sentID[axis]`; otherwise the `13`
refers to an already-superseded id and is discarded. On `0` the valid axis is untouched.
This is a *different* race from delayed application (it is stale capture, not delayed
store) and is not removed by §3.2.

---

## 4. Renewal admission, cancellation, and the store

Distinguish three cases (all handled by the predicate + compare-and-apply):

1. **Authorization already superseded in firmware.** The renewal is admitted; the firmware
   returns `13` for that axis; the compare-and-apply clears `authID[axis]` only if it still
   equals the sent id. No resurrection.
2. **Authorization invalidated in Go while its terminating command is still pending.** The
   terminating command (e.g. `MOVE_AXIS(axis,0)`, or a STOP) has not yet been admitted, so
   the Go `authID[axis]` is not yet cleared. A renewal admitted before the terminator either
   extends the authorization (harmless — the terminator follows and clears it) or, admitted
   after, returns `13`. Safe by construction; no special handling.
3. **Authorization still valid on the unaffected axis.** Returns `0`; the axis continues to
   renew independently (D24/D30).

**Do not extend while a global termination is pending.** The renewal predicate is
session-only plus the pending gate:

```text
m.current(c) && !sessionDead(c) && stopPendingCount == 0
```

(no epoch term — renewal is not a motion intent). This avoids extending an authorization
whose global STOP is pending, and it never vetoes an unaffected axis. A stale axis's `13`
must never block the still-valid axis, and no expired/rejected authorization is ever
recreated by an automatic `MOVE_AXIS`.

---

## 5. Renewal worker — monotonic schedule and lifecycle

### 5.1 Schedule (no catch-up, no redundant flag)

A single goroutine performs one synchronous `MOVE_AXIS_RENEW` round-trip at a time — this
alone already prevents overlapping renewals, so **no `inFlight` flag is needed**.

`time.Ticker` is **not** used, because a tick that fires during a blocking round-trip
remains buffered and would be consumed immediately on the next iteration (an unintended
catch-up). Instead the worker uses a **relative-reschedule** rule:

- initial `nextAt = now`;
- on the initial kick (first authorization stored) issue a renewal immediately and set
  `nextAt = now + cadence`;
- otherwise sleep until `nextAt`, issue one renewal, then set `nextAt = now + cadence`.

Rescheduling relative to **completion** (`now + cadence`), never relative to the previous
start, guarantees at most one renewal in flight and no accumulated backlog; a slow
round-trip simply delays the next renewal. The nominal cadence is `cadence` (100 ms)
between completions; the firmware's 250 ms lifetime bounds the acceptable drift
(measured, §20). The initial kick and the periodic boundary share one schedule: a kick
fires the first renewal and re-anchors the timer, so prompt initial renewal and the 100 ms
cadence do not conflict.

### 5.2 Worker lifecycle fields (each justified)

| Field | Justification |
|---|---|
| `c *mountproto.Client` | session binding — every renewal and store re-checks `current(c)`/`sessionDead(c)` |
| `stopCh chan struct{}` | actual goroutine termination: closed on `disconnect` |
| `kickCh chan struct{}` (cap 1) | non-blocking prompt-initial-renewal signal (first-renewal latency) |
| `nextAt time.Time` | monotonic no-catch-up schedule (internal to the loop) |
| *(no `inFlight` flag)* | the single goroutine already serialises renewals |
| *(optional `doneCh`)* | observability only; never a precondition for reconnection |

### 5.3 Goroutine termination vs session isolation

- **Goroutine termination** = the worker's `select` returns (on `stopCh` or
  `sessionDead(c)`/`!current(c)`).
- **Session isolation** = the worker is bound to `c`; after `disconnect` closes `c`, its
  round-trips fail at the `closed` guard and its stores are gated by `current(c)` (false).
  An obsolete worker may therefore finish **asynchronously** only because it cannot issue a
  command that reaches the wire and cannot modify the new session's state.
- **Reconnection is not blocked**: a new session launches a new worker without waiting for
  the old worker's `doneCh`; per-session uniqueness is a `renewal` handle under `m.mu`, not
  a join. The old worker cannot affect the new session (§above).

---

## 6. Incompatible application operations

The epoch, incremented only by global invalidators, does not order every incompatible
composite against every other. **It does not need to**: the required guarantees come from
the existing contracts and firmware admission, not from a new gateway lock.

- **Concurrent GOTO (`SlewTo`) requests.** Both capture the same epoch; the firmware
  admits one and rejects the other with `invalid_state` (`SLEW_TO`/`SLEW_AND_TRACK` require
  REST — D28). No implicit replacement; the rejected request is surfaced to the caller.
- **`AbortSlew` concurrent with a new GOTO or tracking intent.** Their commands are
  serialized by `reqMu` and the firmware state machine; incompatible admissions return
  `invalid_state` (`TRACKING_START` requires REST; `SLEW_TO` requires REST). No stale
  motion: every terminal state (slewing/tracking/ready) is a valid state, and a restore
  after a LIMIT/FAULT/uncertain reference is refused by the firmware and by the D33 check.
- **Delayed internal STOP / TRACKING_STOP prerequisites.** They carry the composite's
  epoch predicate (§2.4), so an *obsolete* composite's prerequisite is vetoed; a *same-
  epoch* delayed prerequisite is ordered by `reqMu` and rejected by the firmware when it no
  longer applies (`TRACKING_STOP` requires TRACKING).
- **`SetTrackingRate`.** `TRACKING_UPDATE` carries the predicate; a concurrent STOP vetoes
  it; a concurrent rate change is a base-velocity update, not a motion start (last write
  wins, no safety impact).
- **Concurrent `SetLimits` read-modify-write.** `CONFIG_LIMITS` (a configuration mutation,
  requiring REST) carries the predicate in the from-current path so it is ordered against a
  concurrent invalidator; two same-epoch writers are resolved by the firmware's value
  validation and last-write-wins — a config-only concern, not motion.

**Conclusion:** no indiscriminate epoch increments and no broad composite-wide mutex are
introduced. The epoch + pending gate address only the *global-invalidator* obsolete-intent
window (E530); composite-vs-composite incompatibility is already governed by D28 and
surfaced as `invalid_state`.

---

## 7. Command and application-intent classification

**Invalidators** (increment `intentEpoch` at method entry; `STOP` also sets the pending
gate): `m.Stop()`, `m.SetTracking(false)`, `m.Park()`, `m.Reset()`, `disconnect`/session
replacement. **Motion operations** (capture `{c, epoch}`, every command carries the
predicate — motion-issuing *and* internal terminating steps): `SlewTo`, `SlewToTarget`,
`AbortSlew`, `MoveAxis`, `MoveAxisSpeed`, `MoveAxisBy`, `PulseGuide`, `FindHome`,
`SetTracking(true)`, `SetTrackingRate`. Internal terminating steps (`AbortSlew`'s
`cap.c.Stop()`, `SlewTo`'s `cap.c.TrackingStop()`) do **not** increment the epoch (no
self-invalidation) but carry the predicate. `MOVE_AXIS(axis,0)` cancels only its manual
component (no epoch increment; clears `authID[axis]`). **Reads**: `STATE`, `CAPS`,
`CONFIG_GET`. **Config/reference mutations**: `CONFIG_LIMITS` (mutation, predicate in the
from-current path), `SET_HOME` (reference; session-only; D25 + `position_uncertain`
guard), `UNPARK` (PARKED→REST; session-only, not an invalidator), `PARK`/`RESET`
(invalidators). No wire, command, result-code or field changes.

---

## 8. Failure and reconciliation accuracy

The gateway distinguishes three outcomes, using the real MOUNT v3 result names:

- **Success** — result `ok` (0).
- **Explicit protocol rejection** — a non-`ok` result code (`invalid_request`, `internal`,
  `out_of_range`, `invalid_state`, `position_uncertain`, `invalid_authorization`). Only
  `handshake_required` (2) triggers `onSessionError` → `disconnect`; the others are
  surfaced as errors with the session intact. This is the actual `onSessionError`
  behaviour (`mount.go:297-303`), **not** "every non-OK disconnects".
- **Terminal transport failure** — timeout, context cancellation, short write or read
  error → `c.fail()` → port closed → `watch(c)` sees `c.Done()` → `disconnect`. The
  command's effect is **ambiguous** (it may or may not have been processed before the port
  dropped).
- **Protocol error** — malformed response / arity mismatch / unknown result → `ProtocolError`,
  session intact.

For a STOP specifically, the relevant non-`ok` results are `invalid_request` (not produced
by a valid gateway), `internal` (HARDWARE_ERROR — ERROR latched or control-mutex failure),
`invalid_state` (NOT_READY — generator rest not confirmed, admission left closed **without**
latching ERROR), or `handshake_required` (session expired). Only `ok` is successful
termination; `stopPendingCount` is decremented on completion — success *or* explicit
rejection — because the request is then no longer pending, and either a latched ERROR or a
closed admission independently refuses new motion (§2.3).

The approved session establishment and recovery sequence is preserved unchanged:
detect→handshake→`Caps`; `watch`/`onSessionError`/`boot_id`-change all converge on
`disconnect`; reconnection is manual. Reconciliation **observes and establishes** actual
firmware state and never automatically replays movement requests, re-establishes
tracking/manual/guiding, or issues `SET_HOME`/`RESET`/`UNPARK`/clear-uncertain.

---

## 9. Ordering guarantee

Notation: `bump(I)` — `intentEpoch++` (and, for STOP, `stopPendingCount++`) before `I`'s
transport call; `admit(I)` — `I`'s write under `reqMu`; `check(C)`/`write(C)` — `C`'s
predicate and write in `C`'s single `reqMu` section; `store(C)` — `C`'s authorization
store in the post-response hook, still inside `reqMu`. All writes and stores are totally
ordered by `reqMu`; `bump(I)` precedes `admit(I)`; `check(C)` precedes `write(C)`; the
store follows the response in the same critical section.

**Safety (obsolete intent).** If an operation captured `e0` before `I` registered, then its
command is never written after `I` is admitted: `I`'s section before `C`'s ⇒ the bump is
visible to `check(C)` ⇒ veto; `C`'s section before `I`'s ⇒ `I` (later) terminates `C`;
concurrent bump/check reduces to the second case by atomicity.

**Pending-STOP rejection.** A new movement admitted after `I` registered but while the
gate is still set is rejected by the `stopPendingCount == 0` term, even though its epoch
matches. Only a *successful* STOP clears the gate.

**Authorization store.** `store(C)` is serialized with all other stores by `reqMu`, so a
delayed MOVE_AXIS outcome can neither overwrite a later authorization nor resurrect one
cleared by a later STOP/tracking termination. The renewal compare-and-apply is the
remaining per-axis guard against stale *capture*.

These are ordering guarantees, not latency guarantees: Go scheduling and USB CDC are not
real-time, and a transmitted command is not retractable (it is admitted while the session
and intent were current, and any later invalidator is ordered after it).

---

## 10. Lock order, latency, deadlock (corrected)

- **`reqMu → m.mu`** (predicate `RLock`; post-response store `Lock`) is acyclic: no path
  acquires `m.mu` and then `reqMu` (`loadState`/`readState`/`readConfig` release `m.mu`
  before round-trips; `captureSession` never calls the transport; `disconnect` calls
  `c.Close()`, which does not take `reqMu`).
- **`reqMu → events.mu.RLock`** is pre-existing (audit hook `beforeWrite` →
  `events.record` performs a blocking bounded-channel send under `reqMu`,
  `writer.go:75-83`); a full events channel can block the `reqMu` holder. This is a
  pre-existing latency contributor, not a deadlock, and it affects STOP latency as it does
  today.
- **STOP latency (no strict bound).** `reqMu` provides mutual exclusion, not priority,
  fairness or a wait bound; a STOP contends with an unbounded queue of waiters. A3 adds no
  composite-wide lock (unlike A1), so it does not add composite-wide STOP blocking beyond
  the status quo, but it establishes **no** strict latency bound, and it does not claim a
  transmitted STOP necessarily terminates (rejection/ambiguity are distinct, §8).

---

## 11. Cache and observation consistency (PERF01 preserved)

Renewal is not a movement admission; a successful `MOVE_AXIS_RENEW` changes no observable
STATE field, so no STATE invalidation. The `{authID, stopPendingCount}` store is not a
cache and does not touch the PERF01 generation. Freshnesses unchanged. The worker never
renews an obsolete authorization after replacement.

---

## 12. Findings

No new identifier is allocated.

| Id | Finding | Evidence | Classification | Safety | Status |
|---|---|---|---|---|---|
| E530 | Composite application operations have an obsolete-intent execution window: `SlewTo`, `AbortSlew`, `MoveAxisSpeed`, `MoveAxisBy`, `PulseGuide`, `SetLimits`-from-current observe a fresh state and later issue a motion command with no application-level serialization against a concurrent global STOP / tracking disable / PARK / RESET / session replacement. | `internal/mount/slew.go:42-105,122-219`; `internal/mount/move_axis.go:36-58`; `internal/mount/move_relative.go:7-34`; `internal/mount/guide.go:8-41`; `internal/mount/limits.go:43-68`; `internal/proto/csv.go:194-289` | confirmed (K.3.71 generalised) | high | remedy = A3 (final); implementation pending |
| E531 | `PROTO01_COMMON.md` carried the stale `proto=2`/v2 registry. | `docs/specifications/PROTO01_COMMON.md` | corrected (doc lag) | non-safety | corrected (K.3.73/K.3.76) |

E484/E486/E487 remain the deferred findings resolved by design. Firmware §18.9 residual is
out of scope.

---

## 13. Unverified hypotheses

H1 (renewal cadence under load, incl. first-renewal and two-axis budgets) — measurement.
H2 (firmware removal latency). H3 (ordering sufficiency — host tests + 7.5.5 CDC).
H4 (renewal needs no STATE invalidation) — confirmed by code.

---

## 14. Protocol traceability

No wire/protocol change. `MOVE_AXIS` `10,<id>,<axis>,<velocity>` → `10,<id>,0` (wire id =
authorization id, D30); `MOVE_AXIS_RENEW` `11,<id>,<ra>,<dec>` → `11,<id>,0,<ra>,<dec>`
(`0`/`13`); cached-write idempotency (E486); STATE 18 fields (D32/D33); session lifecycle
(PROTO01_COMMON §8). The only transport change is an internal Go post-response/admission
hook signature.

---

## 15. Implementation sequence (not authorised)

1. **Transport hooks.** Veto-capable admission predicate (under `reqMu`, before the write)
   and a post-response hook (under `reqMu`, after `ok`, before release); keep the audit
   hook separate.
2. **Intent state.** `intentEpoch` atomic + `stopPendingCount int` under `m.mu` +
   `authID[2] uint32` under `m.mu`; coherent `{c, epoch}` capture; `disconnect` bumps and
   resets under its `m.mu.Lock`.
3. **Invalidators.** `Stop` (bump + `stopPendingCount++`), `SetTracking(false)`, `Park`,
   `Reset`, `disconnect` (bump); decrement `stopPendingCount` only on successful STOP.
4. **Authorization store via post-response hook.** Apply MOVE_AXIS/termination outcomes
   inside `reqMu` (§3.2); clear on STOP/tracking termination per the firmware termination
   matrix; per-axis renewal compare-and-apply (§3.3).
5. **Renewal worker.** Single session-bound goroutine (§5): kick-on-first-authorization,
   relative-reschedule `now+cadence`, session-only + `stopPendingCount==0` predicate,
   per-axis compare-and-apply, stop on `disconnect`, no `inFlight` flag, no catch-up.
6. **Composites.** Pass the `{c, epoch}` predicate to every command (motion-issuing and
   internal terminating) of the motion operations; gate `CONFIG_LIMITS` in the
   from-current path.
7. **Reconciliation.** On reconnect clear stores, stop the worker, never auto-restore/
   auto-`SET_HOME`/`RESET`/`UNPARK`/clear-uncertain.
8. **Regression** per §16.

---

## 16. Deterministic regression plan (completed)

All tests assert **actual emitted command sequences and authorization identities**; for
prohibited-restoration cases they assert **no** movement command is emitted. Race-enabled
`go test -race`. Deterministic interleavings use the `fakePort`/`scriptedCSVPort` seams
extended with pause points at the admission boundary and at the post-response hook.

**Pending-STOP policy:**

1. Movement initiated while STOP is pending: rejected (not deferred), no command emitted.
2. New movement after successful STOP: normal admission.
3. Overlapping STOP requests: a movement between the first and second STOP completions is
   rejected (counter, not boolean).
4. Explicit STOP rejection (`internal`) vs ambiguous STOP (timeout): the former keeps the
   gate set and the session intact; the latter tears the session down; neither emits
   further motion.

**Authorization publication:**

5. Delayed MOVE_AXIS outcome after global termination: hold the post-response hook; STOP
   completes and clears; release — assert no resurrection (store serialized by `reqMu`).
6. Delayed MOVE_AXIS outcome after internal STOP / TRACKING_STOP prerequisite: same, for a
   composite's internal terminator.
7. Replacement MOVE_AXIS: a newer authorize is preserved; a delayed older outcome is not
   applied over it.

**Renewal:**

8. Cancellation and renewal interaction; renewal admitted before/after the cancel; assert
   `13` clears only the still-current id (compare-and-apply).
9. Unaffected-axis renewal preservation: a stale RA id returns `13` while DEC returns `0`
   and continues.
10. No catch-up renewal burst: a blocking round-trip does not produce a back-to-back
    renewal (relative-reschedule).
11. Worker termination and restart: `disconnect` stops the worker; a new session starts
    exactly one new worker; an obsolete worker cannot issue on the closed client or modify
    the new session.
12. Session replacement with an obsolete worker still terminating: reconnection proceeds
    without waiting; the obsolete worker's store is gated by `current(c)`.
13. Expired/rejected authorization: `13` clears and is never re-sent; no automatic
    MOVE_AXIS resurrection.
14. Firmware restart detection: `STATE.boot_id` change disconnects, stops the worker,
    clears stores, and does not re-issue movement.
15. Terminal transport failure: closing the port stops the worker and clears stores.

**Composite obsolete-intent (E530):**

16. Obsolete intent while waiting for admission: STOP bumps and is admitted; the composite
    is vetoed.
17. STOP between intent verification and transmission: never motion-after-STOP.
18. STOP interacting with an already admitted request: STOP emitted after and terminates.
19. AbortSlew restoration invalidation (K.3.71) and concurrent tracking-disable:
    `TRACKING_START` suppressed.
20. Incompatible composite interleavings: concurrent GOTO; AbortSlew vs new GOTO; delayed
    internal STOP/TRACKING_STOP prerequisite — assert the firmware `invalid_state`
    rejection surfaces and no unsafe terminal state is reached.
21. Obsolete composite prerequisite/cancellation: an obsolete SlewTo `TRACKING_STOP` and an
    obsolete AbortSlew `MOVE_AXIS(axis,0)` are vetoed and do not interfere with a newer
    unrelated operation.
22. Partial manual cancellation and subsequent STATE cache acquisition: both
    `MOVE_AXIS(0,0)` issued, error surfaced, STATE invalidated, stored id cleared, next
    STATE read acquires fresh.
23. Existing PERF01 regression preserved (acquisition counts, freshness, coalescing,
    selective invalidation, obsolete-session isolation, terminal closure).

Separate host-verifiable guarantees from integrated CDC measurements and physical
validation (owner executes all tests).

---

## 17. Owner decisions (genuinely unresolved)

1. **Transport hook shape** — confirm a veto-capable admission predicate and a
   post-response hook inside `roundTrip` (internal Go signatures; no wire change).
2. **Authorization store location** — confirm applying authorization outcomes inside
   `reqMu` (§3.2) rather than a guarded post-response `authWire`.
3. **`stopPendingCount` recovery** — confirm that a STOP rejected with `internal` leaves
   the gate set until RESET (mirroring the firmware's latched ERROR), i.e. that "no
   permanent inhibit" means "bounded by the firmware's own ERROR state", not "auto-clear on
   any rejection".
4. **Invalidating set / classification** — confirm §7 (STOP is the only pending-gate
   invalidator; PARK/RESET/tracking-disable are epoch-only; internal prerequisites carry
   the predicate without bumping).
5. **Measurement scope** — confirm §18 is the validation gate.

---

## 18. Owner-side measurements (validation gate)

1. End-to-end `MOVE_AXIS_RENEW` round-trip under concurrent Alpaca + UI polling.
2. Worst-case `reqMu` queueing delay for a renewal tick and for a STOP under load,
   including a blocked audit hook (full events channel).
3. Firmware admission→removal latency (250 ms + 50 ms coordinator poll).
4. First-renewal and two-axis budgets (§5): observed worst case vs
   `MOTORS_MOVE_AXIS_AUTH_MS`; surface before changing any D24 parameter.
5. Integrated admission-ordering check (7.5.5): a STOP during a composite's observation
   window is never followed by a composite-issued motion command; a movement initiated
   while STOP is pending is rejected; a movement after successful STOP is admitted.

---

## Implementation record (Revision 4 — written, not executed)

### Implemented mechanisms (Go gateway, `~/Dev/mount_panel`)

| Concern | Files |
|---|---|
| Transport admission predicate + post-response hook inside `reqMu`; local veto does not fail the connection | `internal/proto/csv.go` (`RoundTripRequest`, `roundTrip`) |
| `RequestHooks{Admit, OnResponse}` threaded through `request` and the motion/control/action command methods | `internal/mountproto/{client,control,action}.go` |
| Intent state (`intentEpoch`, `stopPendingCount`, `authID[2]`), coherent capture, admission hook, store/clear/compare-and-apply helpers, invalidator entry | `internal/mount/motion_intent.go`, `internal/mount/mount.go` |
| Renewal worker (single session-bound goroutine, relative-to-completion schedule, no `inFlight`, kick-on-first-auth) | `internal/mount/renewal.go` |
| Motion operations capture intent and pass predicates; internal prerequisites carry the predicate without bumping | `internal/mount/{move_axis,slew,tracking,stop,guide,park,reset,move_relative}.go` |
| `SetLimits`-from-current read-modify-write serialized by `limitsMu` (no lost update) | `internal/mount/{limits,mount}.go` |
| Deterministic regressions for the new mechanisms | `internal/mount/motion_intent_test.go` |

### Design corrections made during implementation

1. **Pending-STOP counter decrements on completion** (success *or* explicit rejection),
   not only on success — see §2.3. This satisfies "no cumulative failure latch" and "no
   residual after a subsequent successful STOP". A local admission veto is a plain error
   (`errIntentInvalidated`), never `handshake_required`, so it never tears down a valid
   session (`onSessionError` disconnects only on `handshake_required`).
2. **Authorization outcomes are applied inside `reqMu`** via the post-response hook, so a
   delayed MOVE_AXIS outcome cannot overwrite a later replacement or republish a
   terminated authorization; `authWire` is not present.
3. **The renewal worker has no `inFlight`/`doneCh`** and no per-axis workers: a single
   synchronous goroutine serialises renewals; the schedule is re-anchored to completion
   with a drained timer, so a blocking round-trip delays the next renewal rather than
   producing a catch-up burst. Goroutine termination (stopCh) is distinct from session
   isolation (bound to the closed client); reconnection never blocks on the old worker.

### Remaining limitations (unchanged)

- Ordering, not latency: Go scheduling and USB CDC are not real-time; a transmitted
  command is not retractable, and a transmitted STOP is not a guaranteed termination
  (rejection/ambiguity are distinct).
- The 100 ms cadence is a schedule, not a wire-cadence guarantee; round-trip and
  transport-wait time increase the effective interval between admitted renewals.
- Composite-vs-composite incompatibility (concurrent GOTO, AbortSlew vs GOTO) remains
  governed by the firmware's D28 `invalid_state` admission; the epoch addresses only the
  global-invalidator obsolete-intent window.

### Pending owner validation

The gateway implementation and deterministic regressions have been **written but not
executed**. Owner-side focused/full/race regression and build commands are enumerated in
the audit K.3.80. The §18 owner-side measurements remain the timing validation gate;
renewal timing is unvalidated and no timing guarantee is claimed before integrated
measurements. ASTRO01.7.5.5 (integrated CDC validation) is not begun.

## Verification statement

This document records analysis and a written-but-unexecuted gateway implementation. No
test, build, script, Git, SQL, flash, database or hardware operation has been performed;
the firmware is frozen and unchanged. D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01
and E484/E486/E487/E530/E531 are preserved; no finding identifier was added or removed.
A3 is the selected direction, implemented as `intentEpoch` + `stopPendingCount` +
`authID[2]` at the existing transport serialization boundary with a single session-bound
monotonic renewal worker. ASTRO01.7.5.4 remains open pending independent review and owner
validation; ASTRO01.7.5.5 is not begun.
