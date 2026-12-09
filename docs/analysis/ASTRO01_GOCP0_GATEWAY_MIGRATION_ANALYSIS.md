# ASTRO01 — MOUNT v4 Gateway Migration (GO-CP0): analysis

**Status:** analysis and documentation only. No production firmware or gateway code has been
modified, and no compile, test, build, hardware, flash, Git or SQL operation was performed.
This document is the single ongoing analysis for the MOUNT v4 gateway migration; it supersedes the
planning portions of `ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md` §28 (the single-operation-lock
proposal) and `ASTRO01_COMMAND_SEMANTICS_REVIEW.md` where they concern the gateway implementation, and
is the design reference for the GO-CP1…GO-CP5 implementation checkpoints. It does **not** authorise
implementation.

**Baseline.** The firmware CP1–CP6 are owner-accepted; the MOUNT v4 mechanical controller is complete
and its production C is frozen (`docs/audit/ASTRO01_AUDIT.md` K.3.132–K.3.141). The gateway
(`~/Dev/mount_panel`) is at the ASTRO01.7.5.4 validated Go checkpoint and still speaks **MOUNT v3**
(`internal/mountproto/cmd.go` `ProtoVersion = 3`). Physical validation and ASTRO01.7.7 (obsolete C
astronomy cleanup) remain pending; ASTRO01.7.5.5 remains open.

---

## 1. Architectural boundaries (approved, not reopened)

- **Firmware owns:** mechanical command admission, mechanical state transitions, angular movement
  execution, component composition (base + manual + timed), limits and safety, authorization expiry,
  and the mechanical operation lifecycle.
- **Go owns:** astronomical transformation and planning, public operation intent, the Alpaca and Wails
  interfaces, protocol communication, session management, authorization renewal, and local
  configuration/persistence.

The gateway must **not** duplicate firmware business rules. In particular, MOUNT v4 makes the firmware
the single owner of safe mechanical transitions (SLEW_TO/SLEW_AND_TRACK from TRACKING; unified
TRACKING; TRACKING_STOP admission), so the gateway-side "close-then-move" and "check-then-command"
machinery that re-implements those transitions becomes redundant.

---

## 2. Current implementation inventory (source-verified)

### 2.1 Gateway A3 coordination (`internal/mount/`)

`Mount` struct (`mount.go:59-119`): `mu sync.RWMutex` (session/state), `configMu sync.Mutex`
(config read-modify-write-persist, order `configMu → mu`), `limitsMu sync.Mutex` (SetLimits
read-modify-write), `conn *mountproto.Client`, `connecting bool`, `movement`, `stateCache`,
`configCache`, `caps`, `intentEpoch atomic.Uint64`, `stopPendingCount int`, `authID [2]uint32`,
`renewal *renewalWorker`.

Optimistic-veto machinery (`motion_intent.go`):
- `captureMotionIntent` (`:23-41`) — captures `{conn, epoch, caps, caches}` under one `mu.RLock`,
  gating on `conn == nil` and `stopPendingCount > 0`.
- `admissionHook` (`:47-57`) / `motionHooks` (`:59-64`) — an `Admit` predicate re-run under transport
  `reqMu` before the write: `sessionDead(c)`, `current(c)`, `epoch unchanged`, `!stopPending()`.
- `beginInvalidation` (`:79-87`) — epoch++ (session-bound), used by `SetTracking(false)`, `Park`, `Reset`.
- `beginStop` (`:94-103`) / `finishStop` (`:113-119`) / `stopPending` (`:68-72`) — the global-STOP gate.
- `errIntentInvalidated` (`:15`) — the local admission veto.
- Authorization publication: `storeAuth` (`:128-145`), `clearAuth` (`:152-165`), `currentAuthIDs`
  (`:169-176`), `applyRenewalOutcome` (`:186-206`) — all session-bound (`m.conn == c`).
- `captureSession` (`mount.go:422-434`) — the same capture without the STOP gate (read/observation).

Renewal worker (`renewal.go`): one goroutine per session, `renewalCadence = 100 ms` re-anchored to
completion (not a fixed tick); `ensureRenewal` (`:30-45`), `kickRenewal` (`:50-62`), `renew`
(`:97-125`) issues one combined `MoveAxisRenew` with `Admit` (session/epoch/stop re-check) and
`OnResponse` (`applyRenewalOutcome`); `stop` (`:66-72`).

Transport serialization (`internal/proto/csv.go`): `reqMu` (`:49`) held across the whole `roundTrip`
(`:207-313`) — id allocation, framing, `admit`, audit, pending registration, write, response wait, and
`onResponse`. `pending` map (`:50-51`) under `pendingMu`; `nextID` atomic (`:52`). The `Admit` and
`OnResponse` hooks run **under `reqMu`** and re-acquire `mu`.

Session lifecycle (`mount.go`): `Connect` (`:181-202`), `tryConnect` (`:227-251`), `watch`
(`:216-224`), `disconnect` (`:256-279`). `disconnect` closes the client, then under `mu` (if still
current) nils `conn`, advances `intentEpoch`, resets `stopPendingCount`, zeroes `authID`, stops+nils
the renewal worker, and resets the caches — so session replacement is itself an invalidator, and stale
operations/workers are vetoed by their own `conn != c` / epoch checks.

### 2.2 Gateway protocol client (`internal/mountproto/`) — currently MOUNT v3

- `ProtoVersion = 3` (`cmd.go:26`); handshake send `client.go:46`; equality check `client.go:80`;
  incompatible-arity `client.go:54-63` (expects exactly 1 reported field).
- Command-id constants `cmd.go:4-23` (0–17, including `CmdTrackingStart = 6`, `CmdTrackingUpdate = 7`).
- `TrackingStart(ra, dec, maxExpectedDps)` `control.go:14` — **3 fields** (max_expected_velocity_dps).
- `TrackingUpdate(ra, dec)` `control.go:30` — 2 fields.
- `SlewAndTrack(ra, dec, tra, tdec, maxExpectedDps)` `action.go:25` — **5 fields**.
- `responseArity` map `cmd.go:68-87`; `MoveAxisRenew` per-axis `13` handling `control.go:97-107`.
- `parseState` (18 fields) `state.go:45-72`, `parseCaps` (15) `capabilities.go:53-85`, `parseConfig`
  (5) `config.go:29-43`.

### 2.3 Gateway consumers (`internal/mount/`, `mountaplaca/`, `ui/`)

Alpaca handlers and Wails bindings **delegate** to the mount model; none re-implement motion/state
logic. The model's operation entry points and their multi-command sequences are tabulated in §6.

---

## 3. Target architecture

One `opMu sync.Mutex` per mount. **Every actual firmware communication is serialized at the
device-operation layer under `opMu`**: public commands, authorization renewal, fresh STATE/CONFIG_GET/
CAPS acquisitions, and connection/session replacement. `opMu` is acquired once per logical device
operation for the command round-trip (session capture → write → response → outcome publication),
released before returning. Physical movement completion is never awaited under `opMu` (movement is
asynchronous; the gateway polls STATE through the PERF01 cache). `opMu` serializes whole logical
operations, which eliminates the "capture-outside / admit-inside" window that A3's epoch machinery was
built to close.

The layer placement: `opMu` lives in `internal/mount` (the device model), **above** the `mountproto`
transport and **below** the `mountaplaca`/`ui` public interfaces. A **valid cache hit** does not acquire
`opMu` and is served from the session-bound snapshot cache; only an **explicit fresh acquisition** (or a
cache miss) acquires `opMu` to issue the read round-trip (§4.2). Session and authorization identities
are captured **after** acquiring `opMu`, never from a pre-lock snapshot.

---

## 4. opMu locking and call hierarchy

### 4.1 Command-path inventory (who acquires `opMu`)

Every firmware round-trip is under `opMu`. Valid cache hits are the only path that does not acquire it.

| Path | `opMu` | Notes |
|---|---|---|
| `SlewTo`/`SlewToTarget`/`SlewToCoordinates` (GOTO) | yes | plan + (no close-first) + SLEW_TO/SLEW_AND_TRACK under one `opMu` |
| `FindHome` (HOME) | yes | SLEW_TO(0,0), no close-first (E533 resolved) |
| `MoveAxisBy` (relative) | yes | SLEW_TO, no close-first (E532 resolved); behaviour otherwise unchanged |
| `MoveAxis` / `MoveAxisSpeed` | yes | manual correction + `ensureRenewal` under `opMu` |
| `SetTracking` / `SetTrackingRate` | yes | unified TRACKING; idempotence now firmware-owned |
| `PulseGuide` | yes | |
| `AbortSlew` | yes | internal `…Locked` variants (no re-acquire); distinct intentions preserved (§6) |
| `Stop` | yes | invalidator serialized with motion |
| `Park` / `Unpark` | yes | |
| `SetHome` / `ConfigLimits` / `SetLimits` | yes | reference/limits mutation |
| `Reset` | yes | + disconnect |
| `MoveAxisRenew` (renewal worker) | **yes** | every firmware communication is serialized, renewal included |
| STATE / CONFIG_GET / CAPS — fresh acquisition (miss/stale) | **yes** | the read round-trip is a device operation |
| STATE / CONFIG_GET / CAPS — valid cache hit | **no** | served from the snapshot cache; never blocks on `opMu` |
| `Connect` / `Disconnect` | yes | session replacement is a whole-operation boundary |

**Nested public calls must not re-acquire `opMu`** (a non-reentrant mutex deadlocks). `AbortSlew`'s
internal `Stop`/`MoveAxis`/`TrackingStart` become private `…Locked` variants that assume the caller
holds `opMu`. Ownership rule: *one public entry point acquires `opMu` once; its internals use
`…Locked`.*

**Session and authorization capture after `opMu`.** Each opMu-protected operation reads `m.conn` and
`m.authID` under `mu` **after** acquiring `opMu`, then issues the request from those captured
identities. No request is issued from an identity captured before `opMu` was acquired, so a concurrent
session replacement cannot interleave between capture and transmit.

### 4.2 Lock responsibilities, ordering and lifecycle invariants

Three distinct responsibilities, three distinct locks (plus the existing config/limits locks):

1. **Operation serialization — `opMu`.** Serializes every wire round-trip (public commands, renewal,
   fresh reads, connect/disconnect). One logical device operation at a time.
2. **Transport integrity — `reqMu` (and `pendingMu`/`nextID` in `proto`).** id allocation, the
   `pending` response-routing map, framing, and the write/response-wait; plus serialization of the
   accessory device models (eaf/fan/amb) that have no `opMu`. For the mount, `opMu` subsumes `reqMu`'s
   *coordination* role; `reqMu` remains only for transport-internal thread safety between the
   round-trip goroutine and the independent read-loop goroutine. It is **not** a second coordination
   lock for the mount.
3. **Shared-data protection — `mu` (session/state), `configMu`, `limitsMu`.** Session identity
   (`m.conn`), capabilities, cache pointers, `authID`, the renewal worker pointer, and the config/limits
   read-modify-write state.

**Lock order (single total order, no cycle):**

- Normal command, renewal, fresh read: **`opMu → reqMu → mu`** — `opMu` acquired first; the transport
  round-trip acquires `reqMu`; session/auth reads and the outcome publication acquire `mu`.
- Connect/Disconnect and session-error teardown: **`opMu → mu`** — swap `m.conn`, stop+nil the renewal
  worker, reset caches under `mu`, all while holding `opMu` (no transport round-trip on this path except
  the handshake/close, which follow the `opMu → reqMu → mu` order).
- Cache hit: **no `opMu`** (a brief cache-internal read lock only).
- `configMu → mu` and `limitsMu` retain their existing order, nested under `opMu` for the config/limits
  mutation paths that also issue commands.

**Cache refresh and fresh-read design (recursion/coalescing safe).** The snapshot cache exposes two
paths: `get()` — a valid hit returns the cached snapshot without `opMu`; `getFresh()` — used on a miss
or an explicit fresh request, it acquires `opMu`, **re-checks freshness under the cache lock**
(double-checked locking), and if the snapshot is still stale issues the STATE/CONFIG_GET/CAPS
round-trip under `opMu`, updates the cache, then releases. Coalescing (PERF01 requirement 6) is
therefore preserved by `opMu` + double-check: the first `opMu` holder refreshes; every concurrent
holder blocks on `opMu`, re-checks, and returns the now-fresh snapshot without a second round-trip.
The cache's internal single-flight becomes redundant and may be removed. **No path waits under `opMu`
for a cache refresh or worker that itself requires `opMu`** — the refresh is performed *by* the `opMu`
holder, never awaited by it; the renewal worker *blocks on* `opMu`, but no `opMu` holder waits for the
worker.

**Lifecycle invariants.**

- Session and authorization identities are captured **after** `opMu` (never before); an obsolete worker
  therefore can neither issue a command nor publish an outcome against a replacement session, because
  it cannot acquire `opMu` until the replacement has swapped `m.conn`, and its captured `c` fails the
  `m.conn == c` check.
- `disconnect` (session replacement) runs under `opMu` and, together with the `m.conn == c` guard,
  isolates stale operations and workers.
- The authorization publication is a direct, session-bound write under `opMu` (not a transport hook);
  the `m.conn == c` check remains the obsolete-outcome guard.
- **Session-error teardown does not re-acquire `opMu`.** `onSessionError` is invoked from within an
  `opMu`-held command, so the `disconnect` it triggers must be a `disconnectLocked` variant (assumes
  `opMu` held) or the teardown must be deferred until after `opMu` is released; a public `Disconnect`
  is the only path that acquires `opMu` to swap the session. The background `watch` goroutine, which
  observes the transport's `Done` and calls `disconnect`, acquires `opMu` without holding `mu` — no
  inversion.

### 4.3 STOP, renewal timing, disconnect/reconnect, ambiguous failures

- **STOP**: a single serial command; the movement is autonomous, so the gateway enqueues `Stop` on
  `opMu`. During compound preparation the compound holds `opMu`, so STOP waits; during a blocked
  transport transaction it waits for `roundTrip` (bounded by the transport read timeout). There is **no
  STOP priority, no mutex-fairness guarantee, and no queue/epoch** — Go `sync.Mutex` does not guarantee
  FIFO acquisition, so STOP may wait behind queued operations; this is accepted (the firmware remains
  the safety authority and refuses motion on its own admission).
- **`opMu` hold duration is not bounded to milliseconds.** A compound operation (e.g. a GOTO that
  re-plans and re-observes before its final SLEW_AND_TRACK) holds `opMu` across every constituent
  round-trip, and each round-trip can block up to the transport read timeout (default 5 s; the
  handshake path uses 1.5 s). The worst-case `opMu` hold is therefore the compound's constituent
  round-trips plus their timeouts, **not** "a few ms". This is the cost of centralizing serialization
  and is accepted; it is not a latency guarantee.
- **Renewal**: the worker acquires `opMu` for each `MoveAxisRenew`, re-anchoring to `now+cadence` after
  completion, so contention delays (not bursts) the next renewal. The **experimental 100 ms cadence and
  the 250 ms firmware authorization lifetime are preserved as configuration, not as guarantees** — no
  claim is made that `opMu` serialization alone maintains either under load or transport latency; both
  remain to be measured.
- **Disconnect/reconnect**: `Connect`/`Disconnect` take `opMu`, swap `m.conn`, stop the worker; the
  session-identity check remains for the authorization publication.
- **Ambiguous failures**: an ambiguous (timeout) command result invalidates the cache (PERF01
  requirement 8) and, when it is `handshake_required`, tears the session down via `onSessionError` —
  unchanged; `opMu` does not add recovery beyond serialization.

### 4.4 A3 mechanisms to remove (redundant under `opMu`)

**Removed — the optimistic-veto machinery**, whose guarantee (no interleaving between a composite's
observation and its final command) is now provided by `opMu`: `intentEpoch`, `stopPendingCount`,
`beginInvalidation`, `beginStop`, `finishStop`, `stopPending`, `admissionHook`, `motionHooks`,
`errIntentInvalidated`, and the `captureMotionIntent` epoch/stop-pending gate (reduced to a client
capture under `opMu`). The `reconcileTrackingEnable` / `reconcileTrackingDisable` `INVALID_STATE`
re-read loops (`tracking.go:102-144`) disappear with the firmware-owned idempotence.

**Removed — the transport `Admit`/`OnResponse` hook plumbing.** The `Admit` predicate (epoch/stop gate)
is fully subsumed by `opMu`; the `OnResponse` authorization publication (`storeAuth`/`clearAuth`/
`applyRenewalOutcome`) becomes a **direct, session-bound write under `opMu`** (the `m.conn == c`
guard remains the obsolete-outcome check), not a transport hook. No redundant coordination mechanism
is retained.

**Retained:** `reqMu` (transport integrity + accessory serialization, §4.2), `mu` (state), the session
identity and `disconnect` reset contract, the authorization publication (as a direct write), the
renewal worker (now under `opMu`), `configMu`, `limitsMu`.

---

## 5. Protocol migration inventory (v3 → v4)

Firmware reference: `PROTO01_SPECIFICATION.md` (v4) and `main/proto/`. Gateway changes (all in
`internal/mountproto/`):

1. `ProtoVersion` 3 → 4 (`cmd.go:26`); handshake send `client.go:46`, equality `client.go:80`,
   mismatch message `client.go:63`.
2. Rename `CmdTrackingStart` (6) → `CmdTracking` (6); retire `CmdTrackingUpdate` (7) — remove the
   constant, its `responseArity` entry, its `commandFamily` entry (`audit.go`), and the `TrackingUpdate`
   builder (`control.go:30`).
3. `TrackingStart` → `Tracking(ra, dec)` (`control.go:14`): drop `maxExpectedDps` (3 fields → 2) and
   the `MaxExpectedDps` audit payload field.
4. `SlewAndTrack(ra, dec, tra, tdec)` (`action.go:25`): drop `maxExpectedDps` (5 → 4) and the payload
   field.
5. `responseArity` (`cmd.go:68-87`) and the error-arity special-case list (`client.go:163-170`) —
   unchanged unless v4 alters a response shape (it does not).
6. Result codes (`cmd.go:29-39`) and `resultNames` (`cmd.go:41-51`) — unchanged semantics; the
   `MoveAxisRenew` per-axis `13` handling (`control.go:97-107`) is unchanged.
7. `parseState`/`parseCaps`/`parseConfig` field sequences — unchanged (CAPS/STATE/CONFIG_GET layouts
   are unchanged).
8. Retired id 7: the mount model must not call `TrackingUpdate`; `SetTrackingRate` re-targets the
   unified `Tracking`.

**No v3 compatibility, fallback or translation.** The temporary v4-firmware / v3-gateway
incompatibility is intentional during development and must not be operationally deployed before
ASTRO01.7.6.

---

## 6. Consumer simplification inventory

MOUNT v4 moves the following multi-command sequences out of the gateway (firmware owns the
transition):

1. **`closeContinuousForFinite` + TRACKING_STOP/SLEW_AND_TRACK split** (`slew.go:38-63`, called at
   `slew.go:108`): GOTO collapses to a single `SlewTo`/`SlewAndTrack` (SLEW_TO/SLEW_AND_TRACK admitted
   from TRACKING). Removes the "TRACKING_STOP → fresh re-observe → SLEW_AND_TRACK/SLEW_TO" compound.
2. **`MoveAxisBy` (`move_relative.go:29`)** — E532: issues SLEW_TO without closing; becomes a plain
   `SlewTo` (firmware admits SLEW_TO from TRACKING).
3. **`FindHome` (`park.go:47`)** — E533: issues SLEW_TO(0,0) without closing; becomes a plain
   `SlewTo(0,0)`.
4. **`SetTracking` idempotence + reconciliation** (`tracking.go:44-77`, `reconcileTrackingDisable`
   `:102-120`, `reconcileTrackingEnable` `:127-144`): the fresh-`loadState` short-circuits and
   INVALID_STATE re-reads move into firmware admission (unified TRACKING idempotence).
5. **`SetTrackingRate`** (`tracking.go:183-189`): `TrackingUpdate` → unified `Tracking`.
6. **`SlewTo` double-plan / pre-validate-then-interrupt** (`slew.go:99-103`, `:115`): the firmware
   validates the destination before disturbing motion; the Go-side pre-plan and post-close re-plan
   collapse to one plan + one command.
7. **`AbortSlew` — the distinct intentions are preserved, not collapsed.** The approved behavior
   (`slew.go:150-261`) is retained and re-expressed under `opMu` + the v4 commands; it is **not**
   replaced by an unconditional TRACKING_STOP then TRACKING:
   - base-only maintained tracking → no motion command (no-op);
   - manual corrections → cancel the active manual axes (per-axis `MoveAxis(_,0)`) **without destroying
     the maintained base**;
   - timed guiding → the approved conditional STOP + tracking-restoration (`abortPreservingTracking`,
     safety-gated);
   - finite positioning → cancel positioning and any pending continuation, **without** implicit tracking
     restoration;
   - never restore tracking after LIMIT, FAULT, session replacement or uncertain position.
   The `TrackingStart` restore call becomes the unified `Tracking`; nothing else changes.
8. **Relative positioning (`MoveAxisBy`) is unchanged in behaviour.** E532 is resolved by dropping the
   close-first prerequisite (SLEW_TO is admitted from TRACKING), not by changing the relative→absolute
   transformation; the "relative SLEW preserves maintained tracking" question (§18.3) is **not** pursued
   unless a separate owner-approved decision supersedes it.

**Preserved (firmware-owned, not duplicated):** astronomical destination planning, reachability,
side-of-pier, site/time capture, and safety-intent handling (STOP, AbortSlew tracking preservation).
**Public property semantics (§5 of the owner decision):** `Slewing` is true during finite positioning
or while either manual MoveAxis component is active; maintained base tracking alone and PulseGuide
alone do not imply `Slewing`. `Tracking` remains derived from `tracking_maintained`.

---

## 7. Confirmed defects vs potential risks

- **E530 — obsolete-intent window (confirmed, remedied by A3, superseded by opMu).** Composite ops
  observe state then issue motion with no serialization. A3's epoch/admission closed it; `opMu` removes
  the need for the epoch entirely.
- **E531 — stale proto registry (confirmed, corrected; documentation only).** No gateway code change.
- **E532 — `MoveAxisBy` SLEW_TO without close (confirmed, open).** Resolved by GO-CP1 + GO-CP3 (SLEW_TO
  from TRACKING); no close-first needed.
- **E533 — `FindHome` SLEW_TO(0,0) without close (confirmed, open).** Same resolution.
- **E534 — public `Slewing` false during MoveAxis (confirmed, open; predicate established).** The
  predicate is **already decided** (not reopened): public `Slewing` is true during finite positioning
  (`State == "slewing"`) **or** while either manual MoveAxis component is active
  (`move_axis_ra_active || move_axis_dec_active`); maintained base tracking alone and PulseGuide alone
  do **not** imply `Slewing`. Root cause is the derivation `slewingState(s) = s.State == "slewing"`
  (`state.go:15-17`, `:183-189`); the fix is a **public-property derivation change** (a gateway-side
  predicate), not a firmware change, and is **not** implied by the mechanical command change. It is a
  distinct GO-CP3 work item with its own regression.

**Not assumed resolved by the migration:** E534's public `Slewing` predicate (a distinct GO-CP3 change,
not implied by the mechanical command change); the experimental 100 ms renewal interval and 250 ms
authorization lifetime (measured, not asserted); the owner-observed movement-during-tracking
regressions (joystick/GOTO/HOME) traced in 7.5.5 §21 — they become firmware-admitted paths under v4
and must be re-verified end-to-end, not assumed fixed. Relative positioning (`MoveAxisBy`) behaviour is
unchanged unless a separate owner-approved decision supersedes it.

---

## 8. Regression traceability (GOV-006)

- **Retain:** `mountproto` literal-wire tests (re-expressed for v4: TRACKING 2-arg, SLEW_AND_TRACK
  4-arg, retired id 7); the mount-model deterministic regressions (tracking idempotence, motion intent,
  abort slew, config/persistence, geometry); the PERF01 cache/session harness (coalescing, freshness,
  selective invalidation, obsolete-session isolation, terminal closure); the renewal/authorization
  regressions.
- **Re-express:** epoch/admission-specific tests become `opMu`-serialization tests.
- **Add (strictly required):** concurrent-identical-operation tests (two `MoveAxis`, two
  `SetTracking`, GOTO+STOP) asserting serialization and no interleaved wire writes — this is also the
  explicit regression that verifies `opMu` closes **E530** (a concurrent STOP/invalidator can no longer
  interleave a composite's observation and final command); E532/E533 command-sequence tests (single
  SLEW_TO, no TRACKING_STOP); the E534 public-`Slewing` regression
  (`Slewing == true` iff finite positioning or either manual axis active); v4 handshake (incompatible
  v3 rejection); AbortSlew intent-preservation cases (base-only no-op, manual-cancel-preserves-base,
  timed-guide conditional restore, finite-positioning cancel, never-restore-after-LIMIT/FAULT/replacement/
  uncertain).
- **Distinct responsibilities:** protocol (mountproto), mechanical (firmware host suite), astronomical
  (mount model geometry/planning), public API/UI (Alpaca + Wails). The historical functional
  integration coverage migrates into Go per the approved plan (7.5.5 §22), preserving GOV-006
  traceability.
- **Not proof of coverage:** a passing count is not business-rule coverage; each of the 60 mechanical
  baseline combinations maps to firmware host coverage (owner-accepted), while the gateway's
  protocol/admission rows map to mountproto + mount-model tests, and CDC/physical cells remain pending.

---

## 9. Implementation checkpoint plan (proposed GO-CP1…GO-CP5)

The proposed sequence is dependency-driven and each checkpoint is independently compilable and
testable:

- **GO-CP1 — Protocol migration (v3 → v4).** `internal/mountproto` + `internal/proto`: version 4,
  `Tracking` (id 6, 2-arg), retire id 7, `SlewAndTrack` (4-arg), drop `max_expected_velocity_dps`;
  update literal-wire fixtures and the handshake/incompatible tests. Includes the **indispensable
  consumer signature adjustments** needed to keep the tree compiling — the mount model's call sites for
  the changed builders (`TrackingStart`→`Tracking`, drop the `max_expected_dps` argument,
  `TrackingUpdate`→`Tracking`, `SlewAndTrack` 4-arg) — **without** the consumer redesign of GO-CP3 and
  **without** compatibility wrappers. Keeps A3 intact. *Each change carries its directly relevant
  regressions; this checkpoint is independently compilable and testable.*
- **GO-CP2 — Replace A3 with `opMu`.** Introduce `opMu` (public commands, renewal, fresh reads, and
  connect/disconnect all serialized; valid cache hits exempt); delete `intentEpoch`/`stopPendingCount`/
  `beginInvalidation`/`beginStop`/`finishStop`/`admissionHook`/`motionHooks`/`errIntentInvalidated` and
  the `captureMotionIntent` epoch gate; collapse the `OnResponse` authorization publication to a direct
  session-bound write under `opMu`; convert internal compound calls to `…Locked`; re-express the
  epoch/admission tests as serialization tests, and add the concurrent-serialization (E530) regression.
  `reqMu` is demoted to transport integrity. *Independent of GO-CP1 in principle; do after GO-CP1 to
  avoid overlapping edits.*
- **GO-CP3 — Consumer simplification + E532/E533/E534.** Remove `closeContinuousForFinite` and the
  SetTracking/SetTrackingRate reconciliation; `MoveAxisBy`/`FindHome` become single SLEW_TO (behaviour
  otherwise unchanged); fix the public `Slewing` derivation to the established predicate (E534:
  finite positioning or either manual axis active). Preserve AbortSlew's distinct intentions (§6).
  Depends on GO-CP1 (firmware owns transitions) and GO-CP2 (no epoch/admission to unwind). *Re-verify
  the §21 movement-during-tracking regressions end-to-end here; each defect carries its own regression.*
- **GO-CP4 — Integration coverage consolidation.** Migrate the historical functional integration
  coverage into Go; complete Alpaca + CDC + frontend coverage. GO-CP4 **consolidates** the
  already-written per-checkpoint correctness tests into integration form; it does **not** postpone
  essential correctness regressions — those are delivered in GO-CP1–GO-CP3.
- **GO-CP5 — Final acceptance.** Coordinated firmware+gateway activation readiness; physical/bench
  validation gating; owner full-regression execution; documentation consolidation (ASTRO01.7.6/7.7
  sequencing).

**Sequence evaluation (recommendation):** keep GO-CP1 → GO-CP2 → GO-CP3 → GO-CP4 → GO-CP5. GO-CP1
must precede GO-CP3 (consumer simplification depends on v4 admission); GO-CP2 should follow GO-CP1
(shared command-path edits) but its only hard dependency is the `opMu` design, so it could in principle
be parallelized only at the cost of merge churn — sequential is cheaper. GO-CP4 is a dedicated
integration-consolidation pass (its tests are written per checkpoint in GO-CP1–GO-CP3, then assembled
into the integration form); it is **not** a place to postpone correctness tests. **No adjustment to the
checkpoint count is required; the order is the recommendation.**

---

## 10. Dependencies, acceptance criteria, remaining prerequisites

- **Dependencies:** firmware v4 frozen (done); gateway at 7.5.4 (done); `opMu` design (this document).
  The E534 `Slewing` predicate is **established** (§7) and is not a dependency; relative positioning is
  unchanged and the §18.3 "relative SLEW preserves maintained tracking" question is **not** pursued
  unless separately owner-approved.
- **Acceptance criteria (per checkpoint):** compile + directly relevant focused tests green
  (incremental policy, NRM-HA firmware host default, no full suite until owner acceptance); each defect
  regression (E532/E533/E534, concurrent serialization closing E530) passes; GOV-006 traceability
  updated.
- **Remaining integration prerequisites:** ASTRO01.7.6 coordinated operational deployment is the only
  point at which the v4 gateway may be used against a live mount; physical validation (REF02 integral,
  MA04 drift, MA05 under-load, the continuous ceiling and authorization timing) remains pending and
  gates final acceptance; ASTRO01.7.7 (obsolete C astronomy cleanup) is a later stage and must not be
  done in GO-CP0…GO-CP5.
- **Explicit non-goals:** no v3 compatibility/fallback/translation; no queues/actors/schedulers/epochs/
  generic device abstractions; no firmware or accessory protocol changes; no premature astronomy
  removal.

---

## References

- `docs/audit/ASTRO01_AUDIT.md` K.3.132–K.3.141 (firmware checkpoints, owner-accepted).
- `docs/specifications/PROTO01_SPECIFICATION.md` (v4), `PROTO01_COMMON.md`, `PERF01.md`.
- `docs/analysis/ASTRO01_COMMAND_SEMANTICS_REVIEW.md` §17 (normative v4 admission matrix).
- `docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md` §28 (opMu proposal), §20–§22
  (E532/E533/E534).
- Gateway source: `internal/mount/` (model), `internal/mountproto/` (v3 client), `internal/proto/csv.go`
  (transport), `internal/mountaplaca/`, `internal/ui/`, `internal/statecache/`.
