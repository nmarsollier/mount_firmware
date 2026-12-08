# ASTRO01.7.5.4 — Session lifecycle, authorization renewal and reconciliation (analysis)

**Status:** analysis and documentation only. No production code, test, build, script,
Git, flash, database or hardware operation has been performed. The firmware is frozen;
the gateway is at the ASTRO01.7.5.3 validated checkpoint.

**Scope.** The next increment must (a) schedule MoveAxis authorization renewal on the
gateway so manual continuous motion survives the firmware's 250 ms renewable
authorization lifetime, and (b) prevent obsolete application intent from issuing new
movement commands after it has been invalidated (the mandatory AbortSlew residual and
its generalization to every composite motion operation). This document is the source
analysis and architectural proposal required before any implementation. It does **not**
implement, and it does not authorise, production or test changes.

**Deferred findings this increment resolves by design (not yet implemented).** E484
(renewal scheduling), E486 (integrated replay), E487 (session replacement). Two new
findings are allocated below (E530, E531). D01–D37, REF02, AST-000, SAFE-002, PROTO01
and PERF01 are preserved.

---

## 1. Current source inventory

### 1.1 Firmware (`~/Dev/mount_firmware`, C)

**Transport / session / dispatch**

| Concern | Location |
|---|---|
| DTR-deassert teardown + selective auth invalidation | `main/proto/proto_init.c:12-27` (`proto_on_conn`) |
| Session reset (handshake gate + idempotency ring) | `main/proto/proto_session.c:94-101` (`proto_session_reset`) |
| Idempotency lookup / record | `main/proto/proto_session.c:114-192` |
| Handshake handler (proto gate, incompatible path) | `main/proto/proto_dispatch.c:11-46` |
| Dispatch + handshake-gate + cross-command collision | `main/proto/proto_dispatch.c:74-142` |
| MOVE_AXIS / MOVE_AXIS_RENEW handlers | `main/proto/proto_control.c:71-141` |
| STOP / SET_HOME / PARK / UNPARK / RESET handlers | `main/proto/proto_action.c:156-229` |
| STATE 18-field snapshot | `main/proto/proto_state.c:11-53` |
| Cached-write admit / finish | `main/proto/proto_action.c:21-55` |
| USB CDC line-state callback (DTR) | `main/usb_cdc/usb_cdc_init.c:27-39` |
| RX task (single task, drains FIFO → `proto_feed`) | `main/usb_cdc/usb_cdc_rx.c:39-69` |

**Motors — renewable authorization, continuous session, lifecycle**

| Concern | Location |
|---|---|
| `MOTORS_MOVE_AXIS_AUTH_MS = 250` | `main/motors/motors.h:92` |
| `MOTORS_MOVE_AXIS_MAX_DPS = 2.0` (functional ceiling) | `main/motors/motors.h:75` |
| `MOTORS_MOVE_AXIS_MRES_DPS = 3.0` (MRES dimensioning) | `main/motors/motors.h:83` |
| `MOTION_COORDINATOR_POLL_MS = 50` | `main/motors/motors_motion_task.c:28` |
| Per-axis auth record `s_auth[2]` (guarded by `motors_state_lock`) | `main/motors/motors_motion_task.c:252-254` |
| Authorize (ceiling, auth-id requirement, atomic establish) | `main/motors/motors_motion_task.c:477-586` |
| Renew (half-open `deadline_us > now`) | `main/motors/motors_motion_task.c:592-631` |
| Expire check (coordinator; removes expired manual component) | `main/motors/motors_motion_task.c:637-688` |
| Selective invalidation (DTR-deassert) | `main/motors/motors_motion_task.c:693-739` |
| Continuous begin / apply / reset | `main/motors/motors_motion_task.c:331-469` |
| Continuous start (atomic session + identity) | `main/motors/motors_motion_task.c:772-843` |
| Snapshot (coherent 18-field capture) | `main/motors/motors_motion_task.c:1368-1438` |
| Lifecycle set / mark termination (first-wins) | `main/motors/motors_motion_task.c:267-283, 1473-1483` |
| Coordinator loop (expire check → finalize) | `main/motors/motors_motion_task.c:2024-2044` |
| STOP barrier | `main/motors/motors_stop.c:126-171` |
| Fault latch (clears continuous session + auths) | `main/motors/motors_enter_error_state.c:43-70` |
| Control mutex (FreeRTOS mutex) | `main/motors/motors_stop.c:30-41` |

### 1.2 Gateway (`~/Dev/mount_panel`, Go)

**Transport (`internal/proto`)**

| Concern | Location |
|---|---|
| `CSVClient`; one outstanding request via `reqMu` | `internal/proto/csv.go:45-62` |
| `roundTrip` — `reqMu` across id alloc + write + wait | `internal/proto/csv.go:194-289` |
| `DefaultTimeout = 5 s`; timeout/`ctx`/write failure → `c.fail()` (session teardown) | `internal/proto/csv.go:20, 243-288, 164-175` |
| Correlation keyed on `(cmd, id)`; nonblocking duplicate discard | `internal/proto/csv.go:24-29, 141-162` |
| Id alloc monotonic; wrap = fail | `internal/proto/csv.go:94-100` |
| Detection (serialized scan, atomic port claim, handshake timeout 1500 ms) | `internal/proto/detect.go:42-89` |

**Mount protocol client (`internal/mountproto`)**

| Concern | Location |
|---|---|
| Command ids / result codes / arity | `internal/mountproto/cmd.go:4-87` |
| Handshake + identity (proto 3, device_type, boot_id) | `internal/mountproto/client.go:45-108` |
| `request` — audit + arity + result classification | `internal/mountproto/client.go:121-176` |
| `MoveAxis` returns originating `authID` (= wire id) | `internal/mountproto/control.go:51-69` |
| `MoveAxisRenew` combined per-axis outcomes | `internal/mountproto/control.go:76-108` |
| `SlewTo` / `SlewAndTrack` / `PulseGuide` / `Stop` / `SetHome` / `Park` / `Unpark` / `Reset` | `internal/mountproto/action.go:9-95` |
| `State` / `Caps` / `ConfigGet` / `ConfigLimits` | `internal/mountproto/{state,capabilities,config}.go` |

**Mount model (`internal/mount`)**

| Concern | Location |
|---|---|
| `Mount` struct: `mu`, `configMu`, `conn`, `bootID`, caches, `caps` | `internal/mount/mount.go:58-101` |
| Freshnesses (UI 800 ms, Alpaca 100 ms, pulse 50 ms, config 1000 ms) | `internal/mount/mount.go:22-27` |
| `Connect` / `tryConnect` / `watch` / `disconnect` | `internal/mount/mount.go:163-249` |
| `loadState` restart detection (`boot_id` change → disconnect) | `internal/mount/mount.go:339-365` |
| `onSessionError` (HANDSHAKE_REQUIRED → disconnect) | `internal/mount/mount.go:297-303` |
| `captureSession` / `current` / `sessionDead` / `readState` / `readConfig` | `internal/mount/mount.go:260-265, 367-504` |
| `MoveAxis` — **discards the authorization id** | `internal/mount/move_axis.go:13-28` |
| `MoveAxisSpeed` — two per-axis MOVE_AXIS, **discards both auth ids** | `internal/mount/move_axis.go:36-58` |
| `SetTracking` / `SetTrackingRate` | `internal/mount/tracking.go:6-58` |
| `SlewTo` (composite: pre-plan → TRACKING_STOP → loadState → SLEW_AND_TRACK/SLEW_TO) | `internal/mount/slew.go:42-105` |
| `AbortSlew` (composite) + `abortPreservingTracking` | `internal/mount/slew.go:122-219` |
| `Stop` | `internal/mount/stop.go:4-15` |
| `PulseGuide` / `FindHome` / `Park` / `Unpark` / `Reset` / `SetLimits` / `MoveAxisBy` | `internal/mount/{guide,park,reset,limits,move_relative}.go` |
| Snapshot cache (coalescing, generation invalidation) | `internal/statecache/cache.go` |

**Consumers.** `internal/mountaplaca/methods.go` (`putAbortSlew`, `putMoveAxis`),
`internal/mountaplaca/properties.go`, `internal/ui/app.go` (`MoveAxisSpeed`,
`MoveAxisBy`, `Stop`). Alpaca `MoveAxis` → `mount.MoveAxis`; UI joystick →
`mount.MoveAxisSpeed`.

---

## 2. Existing guarantees (mechanisms that already satisfy requirements)

These are the synchronization primitives, ownership, lock ordering and effective scope
already in place, which the design below reuses rather than replaces.

**Firmware**

- **Per-axis authorization ownership.** `s_auth[axis] = {id, deadline_us}` guarded by
  `motors_state_lock` (`motors_motion_task.c:252-254`). The deadline is firmware-owned
  monotonic time (`esp_timer_get_time()`), never gateway-derived. Renewal writes an
  absolute new deadline (`:626`); the validity interval is half-open (`deadline_us > now`,
  `:622`). An expired, cancelled, superseded or unknown id yields `INVALID_AUTHORIZATION`.
- **Authorization identity = originating transaction id (D30).** `proto_handle_move_axis`
  passes the wire `id` as the authorization id (`proto_control.c:92`); the gateway reuses
  it for `MOVE_AXIS_RENEW`. There is no independent generator.
- **No double-renew.** Renewal never modifies velocity, never creates a correction,
  never starts a session (`motors_move_axis_renew`, `:622-628`). A replayed
  `MOVE_AXIS_RENEW` re-emits the recorded `(ra_outcome, dec_outcome)` without
  re-executing (idempotency ring, `proto_action.c:21-34`, E486).
- **Expiry removes only the manual component.** `motors_move_axis_expire_check`
  (`:637-688`) is run by the coordinator every `MOTION_COORDINATOR_POLL_MS` (50 ms)
  before finalization (`:2035-2037`). A nonzero manual component with no renewable
  authorization (`id == 0`) is never expired (E461).
- **Selective invalidation on session replacement (E467/E487).**
  `motors_invalidate_move_axis_authorizations` (`:693-739`) removes only the renewable
  manual components + authorizations, preserving base tracking and unrelated timed
  corrections. It is invoked from `proto_on_conn(false)` on DTR-deassert
  (`proto_init.c:20-21`).
- **Fault/STOP/limit/tracking-termination invalidate.** `motors_continuous_reset_locked`
  clears `s_auth` (`:449-461`), called by the fault path (`motors_enter_error_state.c:58`),
  STOP (`motors_stop.c:144`), limit termination and session completion.
- **Lock order.** `control` (FreeRTOS mutex) → `state` (spinlock) → generator `s_lock`
  (spinlock). No blocking, persistence, logging or serialization inside a spinlock
  section (K.3.52). `motors_state_snapshot` holds `motors_state_lock` across the generator
  capture, the continuous components and the published state + lifecycle (E483).

**Gateway**

- **One outstanding request.** `CSVClient.roundTrip` holds `reqMu` across id allocation,
  audit, write and wait (`csv.go:194-289`); ids increase monotonically; correlation is
  keyed on `(cmd, id)`; duplicate responses are discarded nonblockingly.
- **Terminal-failure semantics.** A timeout (5 s), context cancellation, short write or
  read error invokes `c.fail()` which closes the port and tears the whole session down —
  a transport failure is never fabricated into a device response (`csv.go:164-175`). This
  is what makes "one request in flight" tractable: there is no retry, no queueing, and a
  stuck request cannot block forever without killing the session.
- **Obsolete-session rejection.** `disconnect`, `loadState`, `readState`, `readConfig`
  and `movementAppend` all re-verify `m.current(c)` / `sessionDead(c)`
  (`mount.go:237-249, 339-365, 402-422`). A client that is no longer the current session
  cannot publish into a replacement session.
- **Restart detection.** `loadState` compares `STATE.boot_id` to the stored `bootID` and,
  on mismatch, disconnects and returns `errNotConnected` (`mount.go:353-363`). HANDSHAKE
  already carries `boot_id`; `Disconnect`/`Reset` clear the caches.
- **Coalescing + generation invalidation (PERF01).** `statecache.Cache.Get` coalesces
  concurrent acquisitions on one loader and `Invalidate` bumps the generation so an
  in-flight acquisition can be neither stored nor returned (`statecache/cache.go:63-187`).
- **Coherent session-bound observation.** `captureSession` returns `{c, caps, stateCache,
  configCache, meridianFlip, name}` under `m.mu` (`mount.go:387-399`); `readState`/
  `readConfig` bind every acquisition to that session.

**What is *not* already guaranteed** (and is the subject of this increment):

- No gateway component ever calls `MOVE_AXIS_RENEW`; `MoveAxis`/`MoveAxisSpeed` discard
  the authorization id (`move_axis.go:13-58`). A nonzero manual correction therefore
  expires after `MOTORS_MOVE_AXIS_AUTH_MS` (250 ms) and the firmware removes it.
- `reqMu` serializes *individual* requests only; it does not make a multi-command
  composite application operation atomic against a concurrent global STOP, tracking
  disable, tracking-rate change, PARK, RESET or session replacement.

---

## 3. MoveAxis authorization lifecycle (complete)

### 3.1 Firmware

1. **Admission.** `proto_handle_move_axis` parses `{axis, velocity_dps}` and calls
   `motors_move_axis_authorize(axis, velocity_dps, id)` with the **wire id** as the
   authorization id (`proto_control.c:71-94`). Rejection order:
   ERROR → PARKED → invalid axis → non-finite/ceiling (`MOTORS_MOVE_AXIS_MAX_DPS`, 2.0)
   → `auth_id == 0` with nonzero velocity (`INVALID_AUTHORIZATION`) → active finite op
   (`BUSY`).
2. **Establish.** A nonzero velocity, on an inactive session, establishes a MoveAxis
   session via `motors_continuous_start(MOTORS_MOVE_AXIS_MRES_DPS, /*maintained=*/false,
   0, 0, manual_ra, manual_dec, auth_id)`; the principal `operation_id` is committed
   atomically inside it (`motors_motion_task.c:547-563, 772-843`). The authorization is
   then established under `motors_state_lock` with
   `deadline_us = now + MOTORS_MOVE_AXIS_AUTH_MS·1000` (`:579-581`). Within an already
   active session, a nonzero velocity only replaces the manual component
   (`motors_continuous_set_manual`) and re-establishes the authorization.
3. **Cancellation.** Zero velocity removes the manual component first, then invalidates
   the authorization (`:525-545`) — safe ordering (E469).
4. **Renewal.** `motors_move_axis_renew(axis, auth_id)` (`:592-631`): `auth_id == 0` →
   OK (no renewal); ERROR → `INVALID_AUTHORIZATION`; otherwise valid iff
   `s_auth[axis].id == auth_id && s_auth[axis].deadline_us > now` (half-open); a valid
   renewal writes a new absolute deadline and nothing else.
5. **Expiry.** `motors_move_axis_expire_check` (`:637-688`) removes the expired manual
   component (up to `MOTION_COORDINATOR_POLL_MS` = 50 ms after the deadline), then
   invalidates the authorization.
6. **Invalidation.** `motors_invalidate_move_axis_authorizations` (DTR-deassert) and
   `motors_continuous_reset_locked` (STOP/fault/limit/session-end) clear `s_auth`.

### 3.2 Gateway (current)

`mount.MoveAxis` / `mount.MoveAxisSpeed` issue `MOVE_AXIS` and **discard the returned
`authID`** (`move_axis.go:13-58`). There is no stored per-axis authorization identity, no
renewal ticker and no call to `mountproto.Client.MoveAxisRenew` anywhere in
`internal/mount`. Consequence: a nonzero manual correction is removed by the firmware
within ≈250–300 ms of the last MOVE_AXIS, so sustained joystick/manual motion is
impossible. This is the concrete manifestation of the deferred E484.

### 3.3 Preserved invariants for the design

- Independent RA and DEC authorization identities (two `s_auth` records; two auth ids).
- The original admitted MOVE_AXIS transaction id **is** the renewal authorization.
- One combined `MOVE_AXIS_RENEW {ra_authorization_id, dec_authorization_id}` per request
  with independent per-axis outcomes.
- `authorization_id == 0` = omitted axis (outcome 0, not 13).
- Firmware-owned deadlines; half-open interval; no restoration of an expired/
  cancelled/superseded authorization.
- A renewal transaction id is **not** a replacement authorization identity; renewal
  never starts a movement.

---

## 4. Renewal scheduling and transport contention

### 4.1 Timing budget

- Authorization lifetime: `MOTORS_MOVE_AXIS_AUTH_MS` = **250 ms**.
- Nominal renewal cadence (D24): **100 ms** → nominal headroom **150 ms**.
- Firmware expiry latency: up to `MOTION_COORDINATOR_POLL_MS` = **50 ms** after the
  deadline, plus the publication time of the manual-component removal.
- Effective renewal deadline on the wire: a `MOVE_AXIS_RENEW` must reach the firmware
  while `now < deadline_us` (i.e. < 250 ms after the previous renewal/admission),
  otherwise the firmware returns `INVALID_AUTHORIZATION` and the component is removed.

The 150 ms nominal difference is **not** a guaranteed scheduling or transport latency
budget. It is consumed by: Go scheduler delay (including process suspension and the
renewal goroutine not being scheduled exactly on the tick), time spent waiting for
`reqMu` behind other serialized requests (STATE/CAPS reads, Alpaca polling, UI polling,
other motion commands), the request execution duration itself (framing, USB CDC
transmission at 115200 baud, firmware RX-task drain → dispatch → `motors_control_lock`
acquisition → `motors_move_axis_renew`), and the firmware's own admission latency.

### 4.2 What the current transport can and cannot promise

`reqMu` guarantees that at most one request is in flight and that requests are strictly
ordered. It does **not** guarantee that a renewal issued at tick *t* is admitted before
`t + 250 ms`. A renewal can be queued behind a slow consumer; the worst case is a
consumer that holds `reqMu` until the 5 s timeout, but that timeout tears the session
down (so the renewal fails terminally rather than silently dropping the authorization).

Under expected load the cadence is comfortable: Alpaca operational STATE reads at
100 ms (`alpacaFreshness`) and UI STATE at 800 ms (`uiFreshness`) are short round-trips
over a 115200-baud link (≈ tens of bytes each way); the renewal request is 2 numeric
fields. The quantitative question — whether a 100 ms ticker with `reqMu` contention stays
safely below 250 ms in the worst observed case — is an **owner-side measurement**, not a
claim. Required measurements are listed in §11 and §17.

### 4.3 Required scheduling shape (design, not implemented)

- **One renewal loop per mount**, not per axis: a combined `MOVE_AXIS_RENEW` carries both
  axes (D30 already makes the wire one request). Avoid independent per-axis workers.
- **Ticker, not a self-rescheduling `time.After` loop:** a 100 ms ticker that issues at
  most one outstanding renewal and skips a tick when the previous renewal is still
  pending (no catch-up burst). Because the transport is one-request-in-flight, the ticker
  must not enqueue; it must drop or coalesce an overdue tick.
- **Bound the lifetime of the loop to the authorizations:** start when the first
  authorization is established; stop (and clear local auth ids) when none remain, on
  cancellation/replacement, on a terminal/ambiguous failure, or on disconnect.
- **Never renew an obsolete authorization:** before each renewal re-check
  `m.current(c)` and `sessionDead(c)`; a per-axis `13` (`INVALID_AUTHORIZATION`) clears
  that axis's stored id and must not be retried; a terminal/ambiguous outcome stops the
  loop and clears both.

---

## 5. Application-level operation consistency (composite obsolete-intent windows)

### 5.1 The distinction

- An **individual serialized request** is one `roundTrip` under `reqMu`; it is atomic in
  itself but establishes no atomicity across multiple requests.
- A **composite application operation** is a sequence of protocol requests that together
  implement one user intent (SlewTo, AbortSlew, MoveAxisSpeed, SetLimits-with-motion).
- The **currently valid application intent** is the last thing the user asked for.
- The **active firmware principal operation** is `STATE.operation_id` +
  `positioning_completed` + `termination_reason` (D33).
- The **per-axis manual authorization identity** is the originating MOVE_AXIS id (D30).

The gateway must preserve the distinction: `reqMu` orders requests; it does not make the
*intent* atomic, and it does not give the gateway authority over firmware execution.
The firmware remains the execution authority; the gateway only decides *whether* to
issue the next command of a composite.

### 5.2 Composite operations and their obsolete-intent windows

Every composite below reads a fresh observation and later issues a motion command. The
window between the observation and the final command is where a concurrent global STOP,
tracking disable, tracking-rate change, PARK, RESET, cancellation of application intent,
or session replacement can invalidate the intent while the composite still proceeds.

1. **`SlewTo`** (`slew.go:42-105`): `readState`/`readConfig` → `planDestination` (pre) →
   `TRACKING_STOP` (if tracking) → `loadState` → `planDestination` (final) →
   `SLEW_AND_TRACK`/`SLEW_TO`. A concurrent STOP or tracking-disable between the final
   `loadState` and the `SLEW_AND_TRACK` leaves the mount REST, and the firmware admits the
   slew — motion after the user asked to stop.
2. **`AbortSlew`** (`slew.go:122-219`): `loadState` → `STOP` → `loadState` →
   `TRACKING_START`. The mandatory residual (K.3.71): a concurrent global STOP completes
   after the post-STOP observation but before `TRACKING_START`, and the firmware's
   REST-only admission accepts the stale restoration.
3. **`MoveAxisSpeed`** (`move_axis.go:36-58`): two `MOVE_AXIS`. A concurrent STOP between
   them leaves the second axis moving after the STOP.
4. **`SetLimits` set-from-current** (`limits.go:43-68`): `fetchState` → `Limits` →
   `ConfigLimits`. `ConfigLimits` requires REST; the interleaving risk is a rejection
   (not stale motion), but the read-modify-write is not atomic against a concurrent
   limit change.

### 5.3 Minimum mechanism (direction, not a parallel state machine)

The requirement is narrow: prevent an invalidated application operation from
subsequently issuing new motion commands. The smallest mechanism compatible with the
existing code is an **application-level motion-operation mutex** that serialises
composite motion operations and the terminating/safety operations (global STOP, tracking
disable, PARK, RESET, session replacement) against each other, combined with the
**existing** obsolete-session checks and D33 lifecycle verification. It introduces no
parallel motion state machine, no command queue, no duplicated firmware state and no
operation history. Full alternatives, lock order and cancellation are in §9–§10.

---

## 6. Mandatory AbortSlew residual (analysis against current source)

Confirmed against the current source. `abortPreservingTracking` (`slew.go:191-219`)
does: `Stop()` → `invalidateState` → `loadState` (fresh) → check
`state == "ready" && !PositionUncertain && Power && OperationID == s.OperationID &&
TerminationReason == "stopped"` → `TrackingStart(...)`. Each of the three calls is a
separate `reqMu` round-trip; nothing serialises the whole sequence against a concurrent
`m.Stop()` (a different goroutine servicing an Alpaca/UI STOP), `SetTracking(false)`,
`SetTrackingRate`, `Park`, `Reset`, or a session replacement.

The interleaving recorded in K.3.71 remains:

1. `AbortSlew` issues `STOP`.
2. `AbortSlew` observes `STATE` with the expected `operation_id`, `STOPPED`, REST.
3. A concurrent application-level global STOP completes.
4. `AbortSlew` issues `TRACKING_START` from its earlier observation.
5. Firmware REST-only admission accepts it.

Neither the REST-only `TRACKING_START` admission nor the D33 principal-lifecycle check
prevents a change that occurs **after** the verification. The firmware's REST-only
admission is genuinely insufficient here, so the fix must be established in Go.

Also analysed (all share the same root cause):

- **Concurrent tracking disable** (`SetTracking(false)` → `TRACKING_STOP`): between the
  post-STOP `loadState` and `TRACKING_START`, the disable completes; `TRACKING_START`
  then re-establishes tracking the user just disabled.
- **Concurrent tracking-rate change** (`SetTrackingRate` → `TRACKING_UPDATE`): the
  restoration uses `m.currentTrackingRaRateDps()` at issue time, so a rate change landing
  after the observation is picked up; the residual is that a change landing between the
  `loadState` and the `TRACKING_START` is superseded — benign but observable.
- **PARK / RESET / session replacement / terminal transport closure / cancellation of
  intent**: any of these, landing in the window, either (a) leaves the mount in a state
  where `TRACKING_START` is refused (PARKED, disconnected, ERROR) or (b) is superseded
  by the subsequent `TRACKING_START`. Case (b) is the same stale-restoration defect.
- **Partial manual cancellation** (`slew.go:166-180`): already invalidates STATE on
  partial success (K.3.70 item 3). The renewal design (§4.3) must additionally clear the
  cancelled axis's stored authorization id so the loop does not keep renewing it.

The owner-approved AbortSlew policy (maintain tracking when safe; never restore after
LIMIT, FAULT, uncertain reference, ambiguous completion or invalidated intent) is
preserved; the fix prevents the invalidated-intent window, it does **not** remove the
restoration feature.

---

## 7. Session replacement and reconciliation

The three identities are distinct and must remain so:

- **Host transport session** — the `CSVClient` (open port + reader goroutine + pending
  map). Closed by `c.fail()`/`c.Close()`.
- **Firmware logical session** — `handshake_done` + the idempotency ring; reset on
  DTR-deassert (`proto_session_reset`) and invalidated on any failed/malformed handshake.
- **Firmware boot identity** — `boot_id` (`proto_boot_id()`), drawn once per boot;
  change ⇒ restart.

Normative firmware behaviour (PROTO01_COMMON §8, PROTO01_SPECIFICATION §12):

- DTR-deassert is the single logical-session-replacement boundary. It clears the ring,
  drops `handshake_done`, and **selectively** invalidates renewable MoveAxis
  authorizations (`proto_init.c:20-21`; `motors_invalidate_move_axis_authorizations`).
  Base tracking and unrelated timed corrections survive.
- Ordinary communication loss is **not** a replacement: finite moves may complete (D02),
  base tracking continues subject to safety (D03), manual authorizations expire by
  deadline (D24). No global watchdog.
- A repeated handshake on the same session is not a replacement (§18.7 of the migration
  analysis); reboot clears all RAM state and is detected by a `boot_id` change.

Gateway reconciliation (D.4) observes and establishes actual state; it is **not**
automatic motion recovery. The gateway must not replay ambiguous movement requests and
must not restore previously requested tracking/manual/guiding after reconnection. The
design must not automatically `SET_HOME`, `RESET`, `UNPARK` or clear an uncertain
reference. E486 (integrated replay) and E487 (session replacement) remain deferred to
7.5.5 for integrated CDC validation; this increment only specifies the gateway-side
reconciliation contract the renewal loop and composite serialization must honour.

---

## 8. Cache and observation consistency (PERF01 preserved)

- Renewal is **not** a new movement admission: a successful `MOVE_AXIS_RENEW` does not
  change any externally observable STATE field (no velocity, no session, no `operation_id`
  change). Therefore a successful renewal does **not** require STATE invalidation.
- The 800 ms UI / 100 ms Alpaca / 50 ms pulse / 1000 ms config freshnesses are unchanged.
- No periodic STATE request is introduced solely to "watch" deadlines: deadlines are
  firmware-owned; the renewal loop owns only the *issuance* of renewals.
- No second cache or poller is introduced.
- The renewal loop must not renew an obsolete authorization after a session replacement;
  it re-checks `m.current(c)`/`sessionDead(c)` and clears its stored ids on disconnect.

---

## 9. Safety and lock-order analysis

### 9.1 Existing lock inventory and ordering

**Firmware.** `motors_control_lock` (FreeRTOS mutex) → `motors_state_lock` (spinlock) →
generator `s_lock`. Fault path: `state → s_lock`. Continuous path: `control → state`.
Snapshot: `control → state → s_lock`. No inversion. STOP (`motors_stop.c:126`) takes
`control`; the fault path (`motors_enter_error_state.c:43`) takes `state` without
`control` and clears the continuous session + auths.

**Gateway.** `m.mu` (RWMutex) guards `conn`, `caps`, `bootID`, site/time, caches,
`connected`; `configMu` (Mutex) guards config read-modify-write-and-persist, with lock
order **`configMu → mu`** (`mount.go:64`). The transport owns `reqMu` (one request),
`pendingMu` (pending map), `failMu` (fail error). There is no application-level mutex
that serialises composites.

### 9.2 Proposed mechanism and its lock order

Two additions, each minimal:

**(A) Authorization state + renewal loop.** Store `{raAuthID, decAuthID}` (the two
originating transaction ids) under `m.mu`, alongside a `renewal` handle (cancel/stop
channel). A single renewal goroutine, started when the first id becomes nonzero and
stopped when both are zero or the session is replaced. It ticks at 100 ms and issues one
combined `MOVE_AXIS_RENEW`; it does not hold any application lock while blocked in the
transport, so it cannot deadlock against `reqMu`.

**(B) Motion-operation serialization.** A single `motionMu sync.Mutex` serialising
composite motion operations and the terminating/safety operations. Ordering:
`motionMu` → (as needed) `configMu` → `mu` → transport `reqMu`. `motionMu` is held only
across a bounded sequence of round-trips (each bounded by the transport timeout); it is
never held across `configMu`/`mu` acquisition in reverse order, and it is never held
while waiting on a condition that requires the transport reader to make progress without
the transport itself.

### 9.3 Guarantees vs assumptions (per alternative)

**Alternative 1 — single `motionMu` serialising composites + terminating operations
(total order).**

- *Ownership:* one goroutine at a time holds `motionMu`; the same goroutine performs the
  composite's round-trips.
- *Lock order:* `motionMu → (configMu) → mu → reqMu`. No inversion.
- *STOP precedence:* a global STOP blocks on `motionMu` while a composite holds it. The
  delay is bounded by the composite's round-trips, each bounded by the 5 s transport
  timeout; a timeout tears the session down and releases the mutex via `defer`. STOP is
  never *prevented* from reaching the firmware; it is only delayed by a bounded amount.
  This is the key trade-off and must be called out, not assumed away.
- *Cancellation/failure:* the mutex is released on any return path (defer); a terminal
  failure tears the session, and all subsequent operations fail with `errNotConnected`.
- *Deadlock:* none — a single mutex with a fixed order and no lock held across blocking
  I/O other than the transport itself (which never re-enters `motionMu`).
- *Stale-command window:* eliminated **because** every terminating operation is ordered
  before or after the composite. A concurrent STOP either completes fully before the
  composite's observation (so the composite's fresh `loadState` reflects it and
  suppresses the restore) or fully after (so it stops whatever the composite restored).
  In both cases the final observable state is "stopped", never "tracking after STOP".

**Alternative 2 — `motionMu` for composites only + intent epoch bumped by
terminating operations (STOP non-blocking).**

- Terminating operations (STOP/PARK/RESET/disable) do **not** take `motionMu`; they take
  `reqMu` directly and increment an `intentEpoch` (guarded by `mu`). Composites capture
  the epoch at start and re-check it (and `m.current(c)`) under `motionMu` immediately
  before each motion command; a changed epoch aborts the composite without issuing the
  command.
- *STOP precedence:* STOP never waits for a composite.
- *Cost:* one extra field and one re-check per command; the re-check is itself still a
  check-then-act, but because the epoch is monotonic and the firmware admission is the
  final authority, the window is narrowed to "epoch read → `reqMu` send" which, combined
  with a final firmware-admission refusal, is the strongest guarantee obtainable without
  blocking STOP.

**What neither alternative changes:** the firmware remains the execution authority.
Neither a mutex nor an epoch can prevent a STOP that the firmware itself races with a
fault; both rely on the firmware's ERROR/limit/STOP admission as the final safety
backstop. Neither provides real-time guarantees — Go scheduling and USB CDC are not
real-time; renewal latency is best-effort (see §4).

### 9.4 Interaction with renewal

The renewal loop's `MOVE_AXIS_RENEW` is non-destructive and can interleave with any
composite: the firmware serialises renew vs cancel on `motors_control_lock`, and a
cancel (`MOVE_AXIS 0`) always wins eventually because it is issued after any in-flight
renewal and invalidates the authorization. The only requirement is that the *gateway*
clears its stored id on cancel/replacement so the loop does not keep renewing a dead id.
Under Alternative 1 the loop may hold `motionMu` briefly if it is folded into the same
ordering; simpler is to leave the loop outside `motionMu` (it only reads id state and
issues `MOVE_AXIS_RENEW`) and let the id-state transitions be guarded by `m.mu`.

---

## 10. Alternatives and recommendation

| Criterion | A1: single `motionMu` total order | A2: `motionMu` + intent epoch | A0: firmware-admission only (status quo) |
|---|---|---|---|
| Safety (no stale motion after STOP) | ✓ (total order) | ✓ (epoch + firmware backstop) | ✗ (K.3.71 residual) |
| Correctness | ✓ | ✓ (slightly racier, firmware-backed) | ✗ |
| Protocol compliance | ✓ (no wire change) | ✓ | ✓ |
| Session isolation | ✓ (reuses `current`/`sessionDead`) | ✓ | ✓ |
| Renewal latency | unaffected (loop outside `motionMu`) | unaffected | n/a (no loop) |
| STOP responsiveness | bounded delay (≤ composite, ≤ transport timeout) | non-blocking | immediate |
| PERF01 preservation | ✓ | ✓ | ✓ |
| Implementation complexity | lowest (one mutex + reorder) | moderate (epoch + checks) | none |
| Testability | high (deterministic ordering) | high | — |
| Maintainability | simple | more moving parts | — |

**Recommendation: A1** — one application-level `motionMu` serialising composite motion
operations and terminating/safety operations, plus the per-axis authorization state and
a single 100 ms renewal loop. Rationale: it is the smallest mechanism that closes the
obsolete-intent window, it reuses the existing obsolete-session and D33 lifecycle
verification, it adds no state machine/queue/history, and its STOP-latency trade-off is
explicit and bounded (each composite is a few round-trips, each bounded by the transport
timeout which, on expiry, tears the session down). A2 is the fallback if the owner
requires non-blocking STOP; it is rejected as the *default* only because it adds an
epoch field and a check-then-act that the firmware admission must still backstop, which
is more machinery for the same end state under KISS/YAGNI.

**Renewal design (applies to both):** store `{raAuthID, decAuthID}`; one loop; 100 ms
ticker; at most one outstanding renewal; skip-if-pending; per-axis `13` clears that id;
terminal/ambiguous failure stops and clears both; re-check `m.current(c)`/`sessionDead(c)`
before each renewal; no STATE invalidation on success.

---

## 11. Findings

Continuing the audit sequence after E529. No existing finding is duplicated.

| Id | Finding | Contract | Evidence | Classification | Safety | Status |
|---|---|---|---|---|---|---|
| E530 | Composite application operations have an obsolete-intent execution window: `SlewTo`, `AbortSlew`, `MoveAxisSpeed` and `SetLimits`-from-current each observe a fresh state and later issue a motion command with no application-level serialization against a concurrent global STOP, tracking disable/rate change, PARK, RESET or session replacement. | D07/D18/D24/D33; PROTO01_COMMON §8 | `internal/mount/slew.go:42-105,122-219`; `internal/mount/move_axis.go:36-58`; `internal/mount/limits.go:43-68`; `internal/mount/stop.go:4-15`; `internal/proto/csv.go:194-289` (`reqMu` serialises requests, not composites) | confirmed (source-level risk; K.3.71 generalised) | high | analysis complete; implementation pending |
| E531 | `PROTO01_COMMON.md` §2 states "the mount is `2`" and §11 still lists the v2 command/result registry, contradicting the normative MOUNT v3 contract (`proto=3`, 18-command catalog, result codes 0/1/2/3/4/10/11/12/13). | PROTO01_SPECIFICATION §2/§5/§8 | `docs/specifications/PROTO01_COMMON.md:73-76, 400-456` | confirmed (documentation lag, not a wire defect) | non-safety | analysis complete; owner authorization required before any edit |

E484 (renewal scheduling), E486 (integrated replay) and E487 (session replacement) are
the deferred findings this increment resolves by design; they are analysed in §3–§9 and
are not renumbered. The firmware-side §18.9 residual (sub-microsecond fault-ordering
race) is unchanged and out of scope here.

---

## 12. Unverified hypotheses

1. **Renewal cadence under load (H1).** That a 100 ms ticker issuing one combined
   `MOVE_AXIS_RENEW` through `reqMu`, under concurrent Alpaca (100 ms) + UI (800 ms)
   STATE polling and occasional motion commands, stays below 250 ms in the worst
   observed case. Requires owner-side measurement; see §17.
2. **Firmware removal latency (H2).** That `MOTION_COORDINATOR_POLL_MS` = 50 ms is the
   dominant post-deadline removal latency and that a renewal near the 250 ms boundary is
   rejected by the half-open check before the coordinator removes the component. The
   code supports this, but the end-to-end admission→removal latency is not measured.
3. **A1 bounded-STOP-delay acceptability (H3).** That a STOP blocked on `motionMu` for at
   most a composite's round-trips (each ≤ 5 s timeout, and a timeout tears the session)
   is operationally acceptable. This is a product judgement, not a code fact.
4. **Renewal does not need STATE invalidation (H4).** That a successful renewal changes
   no externally observable STATE field. Confirmed by the code (`motors_move_axis_renew`
   writes only `deadline_us`), but the assumption that the gateway will never need to
   observe the deadline itself should be re-checked if a diagnostic is ever added.

---

## 13. Protocol traceability

- **MOVE_AXIS** `10,<id>,<axis>,<velocity_dps>` → `10,<id>,0`; the wire `id` is the
  originating authorization id (D30). Gateway: `mountproto/control.go:51-69`.
- **MOVE_AXIS_RENEW** `11,<id>,<ra_auth_id>,<dec_auth_id>` →
  `11,<id>,0,<ra_outcome>,<dec_outcome>` with each outcome `0` or `13`; command-level
  `INTERNAL` (4) on an internal failure, never a per-axis `13` (E492). Gateway:
  `mountproto/control.go:76-108`. Firmware: `proto_control.c:98-141`.
- **Idempotency** of MOVE_AXIS_RENEW: cached complete response replays without
  re-executing, so a duplicate never extends a deadline twice (E486).
  `proto_session.c:114-192`.
- **STATE** 18 fields incl. `operation_id`, `positioning_completed`, `termination_reason`,
  `boot_id`, `move_axis_*_active` (D32/D33). `proto_state.c:11-53`.
- **Session lifecycle** (handshake gate, DTR-deassert teardown, `boot_id` restart
  detection, stale-response discard): PROTO01_COMMON §8; firmware `proto_init.c`,
  `proto_session.c`; gateway `mount.go:339-365`, `csv.go`.

---

## 14. Proposed implementation sequence (not authorised)

1. **Authorization identity capture.** Record the returned `authID` from
   `mountproto.Client.MoveAxis` in `Mount` per axis; clear on zero/cancel/terminal
   failure/session replacement (reuse the existing `disconnect`/`invalidateState` paths).
2. **Renewal loop.** One goroutine, 100 ms ticker, at most one outstanding
   `MOVE_AXIS_RENEW`, skip-if-pending, per-axis `13` → clear that id, terminal/ambiguous
   → stop + clear both; `m.current(c)`/`sessionDead(c)` re-check each tick.
3. **`motionMu`.** Add the mutex; wrap the composite operations (`SlewTo`, `AbortSlew`,
   `MoveAxisSpeed`, `SetLimits`-from-current) and the terminating operations (`Stop`,
   `SetTracking`, `Park`, `Reset`) with the fixed `motionMu → (configMu) → mu → reqMu`
   order; release on every path via `defer`.
4. **Re-verify intent at the final command.** Inside each composite, immediately before
   the final motion command, re-confirm `m.current(c)`, `sessionDead(c)` and (for
   restorations) the D33 `operation_id`/`termination_reason` — now authoritative under
   `motionMu`.
5. **Reconciliation contract.** On reconnect/replacement, clear stored auth ids and stop
   the renewal loop; never auto-restore tracking/manual/guiding, never auto `SET_HOME`/
   `RESET`/`UNPARK`/clear-uncertain.
6. **Regression** per §15, reusing `scriptedPort`, `delayedPort`, `queuePort` and the
   abort-slew fixtures.

---

## 15. Regression and validation plan (host-side, deterministic where possible)

All tests assert **actual emitted command sequences and authorization identities**; for
prohibited-restoration cases they assert **no** movement command is emitted. Race-enabled
`go test -race` over the mount package.

1. Single-axis renewal: one `MOVE_AXIS` → renewals carry only that axis's id; other is 0.
2. Both-axis combined renewal: `MoveAxisSpeed` establishes both; renewals carry both ids.
3. Independent per-axis rejection: a `MOVE_AXIS_RENEW` with one stale id returns
   `{0, 13}` and clears only the stale axis.
4. Authorization replacement: a second nonzero `MOVE_AXIS` replaces the id; the next
   renewal uses the new id (old id is never re-sent).
5. Cancellation concurrent with renewal: `MOVE_AXIS(axis,0)` clears the stored id and the
   loop stops; no renewal is issued after.
6. Expired-authorization handling: a `13` clears the id and is never re-sent (no
   resurrection).
7. No automatic movement resurrection: after an ambiguous `MOVE_AXIS`/`MOVE_AXIS_RENEW`
   outcome, no new `MOVE_AXIS` is issued.
8. Delayed transport responses: a `delayedPort` holds a renewal; a second tick does not
   enqueue a second request (one outstanding).
9. Renewal contention with STATE consumers: a scripted STATE read holds `reqMu`; the
   renewal waits, then proceeds (assert ordering, not dropped).
10. Terminal transport failure: closing the port stops the loop and clears ids.
11. Session replacement during renewal: `m.conn` swapped mid-renewal; the loop
    re-checks `current` and stops.
12. Firmware restart detection: a `STATE.boot_id` change disconnects and stops the loop.
13. Composite operation invalidation: under `motionMu`, a concurrent STOP is ordered
    before or after the composite; assert the final emitted sequence never ends with a
    movement command after STOP.
14. AbortSlew concurrent with global STOP (the K.3.71 interleaving): with `motionMu`,
    assert `TRACKING_START` is either suppressed (STOP first) or followed by STOP (STOP
    second); never tracking-after-STOP.
15. AbortSlew concurrent with tracking disable: same assertion with `SetTracking(false)`.
16. AbortSlew session replacement: `loadState` obsolete-client check suppresses
    restoration.
17. Partial manual cancellation cache invalidation: both `MOVE_AXIS(0,0)` issued, error
    surfaced, STATE invalidated, stored id cleared.
18. Existing PERF01 regression preserved: acquisition counts, freshness, coalescing,
    selective invalidation, obsolete-session isolation, terminal closure (the 38-function
    historical harness).

Separate host-verifiable guarantees from integrated CDC measurements and physical
validation (owner executes all tests): the host suite proves the Go side; CDC/bench
proves renewal timing and the firmware half-open semantics end-to-end.

---

## 16. Owner decisions required before implementation

1. **Renewal scheduling** (E484): approve the single-loop / 100 ms / combined-request /
   skip-if-pending design, and the rule that a per-axis `13` clears that axis with no
   resurrection. D24's 250 ms/100 ms timing parameters are **not** changed here.
2. **Composite serialization mechanism**: approve **A1** (single `motionMu` with total
   order, bounded STOP delay) or **A2** (intent epoch, non-blocking STOP). A1 is
   recommended; A2 is the fallback if non-blocking STOP is required.
3. **STOP-latency acceptability** (H3): confirm the bounded STOP delay under A1 is
   acceptable given each composite is a few round-trips bounded by the transport timeout.
4. **E531 documentation correction**: authorise the `PROTO01_COMMON.md` §2/§11 edit to
   remove the stale `proto=2` and v2 catalog (documentation only; no wire change). This
   is deferred, not required for the motion work, and needs owner authorization per the
   documentation governance rules.
5. **Measurement scope** (H1/H2): confirm the owner-side measurements listed below are
   the validation gate for renewal timing.

---

## 17. Owner-side measurements (timing validation gate)

1. End-to-end `MOVE_AXIS_RENEW` round-trip time (issue → `{ra_outcome, dec_outcome}`)
   under concurrent Alpaca + UI polling.
2. Worst-case `reqMu` queueing delay observed by a renewal tick under load (STATE reads,
   motion commands, config reads).
3. Firmware admission→removal latency: the interval from the 250 ms deadline to the
   manual-component removal under `MOTION_COORDINATOR_POLL_MS` (50 ms).
4. Margin: confirm the 100 ms cadence plus observed queueing stays below
   `MOTORS_MOVE_AXIS_AUTH_MS` (250 ms) in the worst observed case; if not, surface the
   numbers before changing any D24 timing parameter (which requires explicit approval).

---

## Verification statement

This document is analysis and proposal only. No production, test, firmware, build,
script, Git, flash, database or hardware change has been made. D01–D37, REF02, AST-000,
SAFE-002, PROTO01, PERF01 and E484/E486/E487 are preserved; E530 and E531 are new
findings. ASTRO01.7.5.4 remains open pending owner review and explicit implementation
authorization; ASTRO01.7.5.5 is not begun.
