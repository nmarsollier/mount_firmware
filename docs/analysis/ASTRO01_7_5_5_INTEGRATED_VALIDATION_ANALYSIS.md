# ASTRO01.7.5.5 — Integrated gateway↔firmware validation (analysis)

**Status:** integrated-validation planning **and focused test implementation** only.
No production firmware or production Go code has been modified, and no test, build,
script, Git, SQL, flash, database or hardware operation has been performed. The focused
gateway CDC integration tests are now **written** (not executed); the firmware is frozen
and the gateway is at the ASTRO01.7.5.4 validated Go checkpoint (K.3.84). The validation
matrix and documentation corrections of the review are applied (§15, §16). This document
does **not** authorise execution.

**Scope.** Validate the Go gateway (the `mountproto` client, the `mount` model, the A3
session/renewal/reconciliation architecture, and the Alpaca bridge) against the actual
MOUNT v3 firmware over USB CDC-ACM, on the three profiles, without introducing new
production functionality or a parallel test framework. ASTRO01.7.6 (astronomical
activation) is **not** begun.

---

## 1. Source and test infrastructure inventory (reusable)

**Firmware (`~/Dev/mount_firmware`)**

| Asset | Role | Hardware |
|---|---|---|
| `test/host/` (`make -C test test-host`) | production C with RTOS/GPTimer/GPIO mocked; STEP observability | none |
| `test/proto/` (`make -C test test-cdc NRM_TEST_PROFILE=…`) | CDC serial acceptance suite (pytest) against a live mount; capability-driven selection | live mount |
| `test/proto/test_man.py` | `MOVE_AXIS` + `MOVE_AXIS_RENEW` renewable authorization | live mount |
| `test/proto/test_session.py` | long mixed mechanical session lifecycle | live mount |
| `test/proto/test_nvs_write.py` | NVS/FLASH write (opt-in) | live mount |

**Gateway (`~/Dev/mount_panel`)**

| Asset | Role | Hardware |
|---|---|---|
| `internal/mountproto/*_test.go`, `internal/proto/csv_test.go` | literal-wire MOUNT v3 encoding/decoding, correlation, transport | none |
| `internal/mount/motion_intent_test.go` (and the wider `internal/mount` suite) | the A3 session/renewal/reconciliation mechanisms (deterministic + race-enabled) | none |
| `test/alpaca/*` (build tag `integration`) | Alpaca bridge against a live mount via HTTP (faithful port of the firmware pytest Alpaca suite) | live mount + `go run .` |
| `internal/events` SQLite log | records every mount command/response with timestamps (the audit hook) | none (an existing timing facility) |

**The gap.** The firmware CDC suite validates the firmware through its own Python
`client.py`; the gateway Alpaca suite validates the gateway through the Alpaca HTTP layer.
Neither directly exercises the gateway's **`mountproto` client → CDC** behaviours that are
the subject of E484/E486/E487/E530 — the raw transport resilience, the session boundary,
the A3 renewal worker against the firmware's 250 ms authorization, and replay interaction —
at the protocol/CDC level.

---

## 2. Existing validation evidence (not re-run here)

- Firmware: host-validated (mathematical core, admission, tracking, authorization),
  proto-validated (framing/handshake/idempotency/session), CDC-functional-validated on
  NRM-HA/BFT/Monturita (owner-confirmed at 7.5.2/7.5.3). See `docs/VALIDATION.md` and the
  audit K.3.x.
- Gateway: Go unit + race-enabled regression **owner-confirmed at 7.5.4** (build, vet,
  focused race regression, full race regression, full regression); `mountproto` literal-wire,
  PERF01 cache/session, config persistence, SQLite event, and Alpaca unit validation are
  recorded in `mount_panel/docs/VALIDATION.md`.
- A race-enabled pass does **not** establish exhaustive concurrency correctness; a Go pass
  does **not** establish physical CDC timing or real-device behaviour.

---

## 3. Remaining integrated requirements (the increment's purpose)

1. **Protocol encoding/decoding on the wire** — every MOUNT v3 command and response through
   the gateway's `mountproto` client against the real firmware (not only against the
   literal-wire fixtures).
2. **Session lifecycle** — handshake, DTR session boundary, reconnection, firmware restart,
   `handshake_required`, ambiguous transport failure, stale/duplicate responses, transaction
   id reuse across sessions.
3. **Authorization renewal (E484 functional)** — the A3 worker against the firmware 250 ms
   lifetime: nominal cadence, combined request, independent per-axis outcomes, partial
   success, natural expiration, explicit cancellation, no automatic reauthorization, no
   timer catch-up burst.
4. **Replay (E486 integrated)** — the firmware idempotency ring vs the gateway's non-retrying
   transport: repeated ids, identical replay, collisions, `SLEW_AND_TRACK` and
   `MOVE_AXIS_RENEW` replay, session-replacement boundaries, no duplicate physical effect.
5. **Obsolete-intent isolation (E530 integrated)** — the admission predicate and
   session-identity checks against a live mount under real concurrency.
6. **Alpaca end-to-end on the current v3 protocol** — NRM-HA/BFT were exercised on an earlier
   protocol; Monturita Alpaca integration is pending.

---

## 4. Protocol validation matrix (the 18 commands, ids 0–17)

"Existing" = already unit/literal-wire or firmware-CDC covered. "Integrated" = what 7.5.5
must add at the CDC/gateway level. All rows require a live mount and a firmware built for
the applicable profile; the HOME-preservation rules of CLAUDE.md apply throughout. PARK and
UNPARK are individually traceable (ids 15 and 16).

| ID | Command | Existing coverage | Integrated coverage needed |
|---|---|---|---|
| I-HS | HANDSHAKE | gateway literal-wire; firmware CDC | incompatible-version path, boot_id captured, DTR re-handshake |
| I-CAPS | CAPS | gateway literal-wire decode; firmware CDC | profile identity + caps consumed by the `mount` model |
| I-STATE | STATE | gateway decode; firmware CDC 18-field | 18-field coherence while motion/renewal runs; cache invalidation |
| I-CFG | CONFIG_GET | gateway decode; firmware CDC | config revision + cache freshness |
| I-LIM | CONFIG_LIMITS | firmware CDC (apply/restore/reject/enforcement) | gateway `SetLimits` from-current read-modify-write + reset-to-default session consistency |
| I-SLEW | SLEW_TO | firmware CDC (admission/completion); gateway unit | gateway `SlewTo` composite (plan→TRACKING_STOP→SLEW) against live admission |
| I-TSTART | TRACKING_START | firmware CDC | gateway `SetTracking(true)` rate + ceiling |
| I-TUPD | TRACKING_UPDATE | firmware CDC | gateway `SetTrackingRate` hot-update |
| I-TSTOP | TRACKING_STOP | firmware CDC | gateway `SetTracking(false)` + authorization clearing (C.5) |
| I-SAT | SLEW_AND_TRACK | firmware CDC | gateway maintained-tracking composite (pre-plan → SLEW_AND_TRACK) |
| I-MAX | MOVE_AXIS | firmware CDC (`test_man.py`) | gateway `MoveAxis`/`MoveAxisSpeed`, authorization id = wire id, partial success |
| I-REN | MOVE_AXIS_RENEW | firmware CDC (`test_man.py`) | gateway A3 worker: combined, independent outcomes, no resurrection |
| I-GUI | PULSE_GUIDE | firmware CDC (`test_gui.py`, `test_guide_effect.py`) | gateway `PulseGuide` direction transform + admission |
| I-STOP | STOP | firmware CDC (`test_stp.py`); gateway unit | gateway global STOP + pending gate + termination/rejection/ambiguity |
| I-HOME | SET_HOME | firmware CDC (`test_ref.py`) | gateway `SetLimits("set_home")`; HOME-preservation rules |
| I-PARK | PARK | firmware CDC (`test_prk.py`) | gateway `Park` + epoch invalidation + authorization clearing (C.5) |
| I-UNPARK | UNPARK | firmware CDC (`test_prk.py`) | gateway `Unpark` (PARKED→REST; not an invalidator, no authorization clearing) |
| I-RESET | RESET | firmware CDC | gateway `Reset` → disconnect → boot_id detection |

---

## 5. Session and reconnection validation scenarios

Distinguish deterministic (gateway-host) from real-device (CDC) scenarios. No automatic
movement restore, no automatic retries for ambiguous commands, and no redefinition of
firmware session semantics.

| ID | Scenario | Mode | Expected result (contract) |
|---|---|---|---|
| S-CONN | initial connect (detect → handshake → CAPS) | CDC | session established; caps/boot_id captured |
| S-DISC | normal disconnect (port close) | CDC | `watch` → `disconnect`; caches reset |
| S-DTR | DTR-deassert session boundary | CDC | firmware selective authorization invalidation (C.5); gateway reconnects/reconciles |
| S-RECONN | reconnection | CDC | no auto replay of movement/tracking/manual |
| S-RESTART | firmware restart (boot_id change) | CDC | `loadState` detects → disconnect |
| S-HSREQ | HANDSHAKE_REQUIRED | CDC | `onSessionError` → disconnect |
| S-AMBIG | ambiguous transport failure (timeout/read error) | CDC | `c.fail()` → session teardown; no fabricated response |
| S-STALE | stale/duplicate response (out-of-order id) | CDC | correlation discards; no mis-correlation |
| S-IDREUSE | transaction id reuse across sessions | CDC | a reused id in a new session never collides with the old session's (cleared) ring |
| S-DISC-MAN | disconnect while manual motion active | CDC | authorization expires by deadline; no gateway resurrection |
| S-DISC-TRK | disconnect while base tracking active | CDC | base tracking continues subject to safety (D03) |
| S-DISC-REN | disconnect during an outstanding renewal | CDC | renewal fails terminally; store reset; worker stops |
| S-STOP-ADM | STOP concurrent with motion admission | CDC | no stale motion after STOP (E530 integrated) |
| S-STOP-REN | STOP concurrent with renewal | CDC | renewal not extended while STOP pending; STOP wins |
| S-OVLP | overlapping termination operations | CDC | pending-STOP counter; no cumulative latch |

---

## 6. Real-device authorization and renewal validation (E484)

**Distinguish nominal scheduling from measured wire timing.** The gateway's renewal
schedule is relative-to-completion (`now + cadence`); `100 ms` is a nominal cadence, not a
wire-cadence guarantee. The firmware's authorization lifetime is `MOTORS_MOVE_AXIS_AUTH_MS`
= 250 ms, half-open (`deadline_us > now`), with expiry removal deferred to the coordinator
(`MOTION_COORDINATOR_POLL_MS` = 50 ms).

Scenarios (live CDC, one mount, `test/proto/test_man.py`-style MoveAxis + RENEW plus the
gateway worker):

| ID | Scenario | Expected (observable boundary) |
|---|---|---|
| R-CAD | renewal inter-arrival | MOVE_AXIS_RENEW emitted; interval ≈ cadence + transport/round-trip (measured, not asserted = 100 ms) |
| R-IND | independent per-axis outcomes | one stale id → `13`, other → `0`; unaffected axis survives |
| R-PART | partial authorization success | accepted axis renewed; rejected axis never reauthorized |
| R-EXP | natural expiration (stop renewing) | manual component removed within ~`250 ms` + coordinator poll, **not** "exactly 250 ms" |
| R-CANCEL | explicit cancellation (`MOVE_AXIS 0`) | that axis cleared; no resurrection |
| R-START | worker startup/termination | starts on first nonzero auth; stops on session end; no overlap |
| R-NOBURST | no timer catch-up burst | a blocking round-trip delays, never bursts |

---

## 7. Replay validation (E486)

The firmware's idempotency ring replays a recorded complete response for a repeated
`(id, cmd, args)` and rejects a reused id under a different command/args. The gateway
transport does **not** retry. Integrated validation must confirm:

- Repeated transaction identifiers are not produced by the gateway within a session
  (`NextID` monotonic; wrap fails the session).
- Identical-request replay at the firmware (ring) replays the recorded response without a
  duplicate physical effect.
- Transaction id collisions (reused id, different command) are rejected.
- `SLEW_AND_TRACK` and `MOVE_AXIS_RENEW` replay never double-execute.
- Session-replacement boundaries clear the ring (DTR) and the gateway's store. Transaction
  identifiers **may be legitimately reused across separate sessions** (a new client restarts
  `NextID`); the guarantee is **session isolation**, not global id uniqueness — a reused id
  in a new session never collides with the old session's cleared ring or store.

This is transport/firmware replay validation, **not** automatic gateway retries.

---

## 8. Motion and safety validation

Preserve the approved mechanical contracts and the distinction between the functional
MoveAxis ceiling (`MOTORS_MOVE_AXIS_MAX_DPS`), the profile continuous ceiling
(`max_continuous_dps`), the slew ceiling (`max_slew_dps`), and the internal generator
dimensioning (`MOTORS_MOVE_AXIS_MRES_DPS`). Integrated scenarios:

- Base tracking, manual motion, pulse guiding, and compatible concurrent components.
- Signed velocities and independent axis behaviour.
- Operation identity / positioning completion / termination reasons (D33) as observed by
  the gateway.
- Position uncertainty, operational limits, STOP, HOME, PARK/UNPARK, fault handling.
- The A3 obsolete-intent guarantee (E530) against a live mount.

No astronomical responsibility is introduced into firmware; HOME and mechanical-reference
semantics are not redefined.

---

## 9. Profiles and physical validation

- **NRM-HA** (German equatorial), **BFT** (fork), **Monturita** (bench German equatorial).
- Communication-only and gateway-integration scenarios are largely **profile-independent**
  (wire, session, renewal, replay, transport resilience) and can be validated once; the
  mechanical scenarios (limits, flip, guide-direction, HOME exactness) require the relevant
  profile. Any reduction in physical regression coverage must be justified; none is proposed
  here — the full firmware CDC suite already runs per profile, and the gateway CDC scenarios
  should run on all three where they touch profile-specific behaviour.
- Separate: communication-only tests (no motor movement), gateway integration tests, real
  CDC tests, tests requiring motor movement, and tests requiring physical observation.
- The owner performs all hardware operations.

---

## 10. Required test additions (indispensable, not implemented)

The reusable firmware CDC suite and gateway Alpaca suite do not directly exercise the
gateway's `mountproto`/`mount` A3 behaviours at the CDC level. A single focused addition is
proposed (authorisation required before implementation):

- **A gateway CDC integration test** (build tag `integration`, following the existing
  `test/alpaca` pattern) that connects a `mountproto.Client` to a live mount and exercises,
  deterministically where possible: handshake/caps, the A3 renewal worker against the 250 ms
  lifetime (cadence, combined renewal, independent outcomes, expiration, cancellation), the
  session/reconnection/replay scenarios, and the obsolete-intent/STOP scenarios. It reuses
  `mountproto`/`mount`/`events`, and does **not** introduce a second protocol implementation.

This is the only proposed new test surface; all other coverage is reusable.

---

## 11. Timing measurement methodology

The direct CDC test construction path (`mount.NewForTest` + `mountproto.Detect`) does **not**
call `events.Init`, so it produces **no persistent audit records**. The `events` SQLite log
(which timestamps every `MOVE_AXIS_RENEW`) is written only by the **full gateway** (`go run .`,
which initialises `events`). Therefore the direct CDC tests are **functional only**; the
timing observations are collected through the full gateway.

**Available observations per environment:**

| Observation | Direct CDC test | Full gateway (`events`) |
|---|---|---|
| Continued active authorization | fresh STATE `move_axis_*_active` (sampled functional continuity) | same, plus cache-invalidated reads |
| Reported manual velocity / position | fresh STATE `ra/dec_velocity_dps`, `ra/dec_deg` | same |
| Authorization request identity (wire id) | not exposed through `mount` (internal `authID`) | `events` `correlation_id` / `event_mount_command.msg_id` |
| First renewal / renewal intervals | not observable | `events` `mount.command` timestamps |
| Round-trip latency | not observable | `events` command→response timestamps |
| Per-axis renewal outcomes (0/13) | **not directly observable** — only the sampled flag continuity | **not recorded** — `event_mount_response` stores only the command-level `ok`/`error`, not the per-axis outcomes |
| Audit timestamp semantics | n/a | timestamp is the **pre-write audit hook**, not firmware acceptance |

The gateway audit timestamp runs **before** the actual transport write and must not be
represented as the firmware acceptance time; a sampled STATE flag is a functional
continuity observation, not the exact per-axis result of each renewal, and not the physical
motor-stop time.

**Owner-side collection procedure (full gateway):**

1. Run the full gateway with `events` (default `events.db`) and a live mount.
2. Drive a sustained `MoveAxis` through the Alpaca API (`putMoveAxis`) or the UI.
3. After the run, query the `events` table for `mount.command` rows whose subject is the
   `MOVE_AXIS_RENEW` family; the inter-arrival of their timestamps is the **gateway-side**
   renewal cadence (an audit-time cadence, not a wire-time guarantee).
4. Confirm **firmware-side** continuity by polling fresh STATE `move_axis_*_active` (a
   gateway-side interval below 250 ms is useful evidence but is not, by itself, proof that
   every renewal was accepted before expiry — verify the renewal outcomes and continued
   activity).

Do not infer exact physical motor-stop time from a sampled STATE flag; distinguish natural
expiration from explicit cancellation and from DTR-triggered invalidation; and do not use
port closure as the sole proof of natural lease expiration (the session boundary itself
cancels the authorization). No permanent production diagnostics are added.

**Exact extraction (schema v3, WAL allows external readers).** Both `MOVE_AXIS` and
`MOVE_AXIS_RENEW` audit under `subject = "control"`; they are distinguished by their detail
columns (`axis` is set only for `MOVE_AXIS`; `ra_auth_id`/`dec_auth_id` only for
`MOVE_AXIS_RENEW`). `ts` is milliseconds since the Unix epoch; the **command** `ts` is the
pre-write audit hook time, and the **response** `ts` is the post-receive audit time.

```sql
-- MOVE_AXIS commands (authorization establishment); msg_id IS the authorization id (D30)
SELECT e.ts, e.correlation_id, c.msg_id, c.axis, c.velocity_dps
FROM events e JOIN event_mount_command c ON e.id = c.event_id
WHERE e.subject = 'control' AND c.axis IS NOT NULL
ORDER BY e.ts;

-- MOVE_AXIS_RENEW commands; ra_auth_id / dec_auth_id are the renewed identities
SELECT e.ts, e.correlation_id, c.msg_id, c.ra_auth_id, c.dec_auth_id
FROM events e JOIN event_mount_command c ON e.id = c.event_id
WHERE e.subject = 'control' AND (c.ra_auth_id IS NOT NULL OR c.dec_auth_id IS NOT NULL)
ORDER BY e.ts;

-- command-level responses (ok / error), matched to commands by correlation_id
SELECT e.ts, e.correlation_id, r.msg_id, r.ok, r.error
FROM events e JOIN event_mount_response r ON e.id = r.event_id
WHERE e.subject = 'control'
ORDER BY e.ts;
```

Derived quantities: first authorization→renewal interval = first `MOVE_AXIS_RENEW.ts` −
`MOVE_AXIS.ts`; subsequent renewal intervals = consecutive `MOVE_AXIS_RENEW.ts` diffs;
round-trip latency = response `ts` − matching command `ts`. Report sample count, min, max
and a distribution summary; a command-level `ok` **does not** establish that both axes
renewed (see the limitation below).

**Recorded limitation:** the audit `event_mount_response` stores only the command-level
result (`ok`/`error`), **not** the per-axis `MOVE_AXIS_RENEW` outcomes (`ra_outcome`/
`dec_outcome` = 0/13). Per-axis outcome evidence must therefore be observed from fresh
STATE `move_axis_*_active` flags (a rejected axis whose authorization lapses is removed by
the firmware), not from the event log. This is a recorded limitation, not a production
change.

---

## 12. Physical validation prerequisites (owner-side)

- One connected mount per run (flashing policy); auto-detected serial port.
- Establish HOME by explicit user action before any mechanical scenario; never redefine it
  automatically; abort on lost position certainty.
- Safe bench conditions for scenarios involving motor movement.

---

## 13. Owner-side validation commands (proposed)

Firmware (per profile):

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh
idf.py -B build/<profile> -D MOUNT_PROFILE=<profile> build
make -C test test-host
make -C test test-proto
make -C test test-cdc NRM_TEST_PROFILE=<profile>     # nrm_ha / bft / monturita
```

Gateway (from `~/Dev/mount_panel`):

```sh
go build ./...
go vet ./...
go test -race ./internal/...
go test -tags integration ./test/alpaca/...            # requires a live mount + `go run .`
```

The proposed gateway CDC integration test (once authorised) would run under the same
`integration` tag against a live mount.

---

## 14. Acceptance criteria

1. All three firmware profiles build; the host, proto and CDC suites pass per profile.
2. The gateway build/vet/race regression passes, and the Alpaca integration suite passes
   against a live mount on the current v3 protocol (Monturita included).
3. The A3 renewal worker sustains a manual correction across many 250 ms deadlines with no
   spurious expiration, and the correction expires after renewals cease within the
   firmware's deadline + poll window.
4. Independent per-axis outcomes, partial success, no automatic reauthorization, and no
   catch-up burst are observed on the wire.
5. Session/reconnection/replay scenarios behave per the approved contracts with no automatic
   movement restoration.
6. The E530 obsolete-intent guarantee is observed against a live mount (no stale motion
   after a concurrent STOP/invalidator).

---

## 15. Deferred responsibilities and unresolved decisions

**Deferred findings and their remaining acceptance:**

| Finding | Status after 7.5.5 (proposed) | Remaining (not 7.5.5) |
|---|---|---|
| E484 (renewal scheduling) | **open** — functional renewal observable now; the timing margin under load remains unproven | bench/physical timing margin |
| E486 (integrated replay) | **open** — unit-verified replay/collision; integrated replay evidence **not yet collected** (requires a deliberate test-only repeated-id mechanism) | integrated replay evidence |
| E487 (session replacement) | firmware boundary already closed (DTR-deassert is the sole session-replacement boundary, K.3.41); only the **gateway** reconciliation integration remains | gateway reconciliation evidence |
| E530 (obsolete-intent window) | **open** — Go-validated at the unit level; integrated concurrency evidence **not yet collected** | integrated concurrency evidence |
| E531 (documentation) | already corrected | — |

Do not close any deferred finding merely because the Go regression suite passes; do not
reopen closed firmware defects without new concrete evidence. E484/E486/E487/E530 remain
**open** wherever their required integrated evidence is still absent.

**Not in 7.5.5 (preserved):** astronomical activation (ASTRO01.7.6), obsolete C astronomy
removal (ASTRO01.7.7), equivalence/safety (ASTRO01.8), REF02 integral physical validation,
MA04 drift, MA05 mechanical-under-load, the experimental `max_continuous_dps` and
250 ms/100 ms timing as *demonstrated* guarantees.

**Unresolved decisions requiring owner approval:**

1. Authorise the single gateway CDC integration test addition (build tag `integration`),
   or accept validation solely through the existing firmware CDC + gateway Alpaca suites.
2. Confirm the timing-measurement methodology (events-log cadence + STATE expiration) as the
   acceptance gate for E484's functional renewal, with the timing *margin* deferred to bench.
3. Confirm the profile reduction (communication/session/renewal/replay scenarios
   profile-independent and validated once; mechanical scenarios per profile).

---

## 16. Test implementation record (written, not executed)

The focused gateway CDC integration tests are implemented under
`mount_panel/test/cdc/` (build tag `integration`), reusing the production
`mountproto` client, the production `mount` model (and its A3 renewal worker), and the
production detection path — no parallel protocol client, no alternative scheduler, no
new production architecture.

| File | Coverage |
|---|---|
| `test/cdc/setup_test.go` | detection, `mount.NewForTest` construction, `CDC_MOTION` opt-in gate, safe-state precondition, fresh-STATE polling |
| `test/cdc/client_test.go` | direct client: handshake identity, CAPS contract, fresh STATE/CONFIG_GET coherence, disconnect/reconnect (DTR boundary) |
| `test/cdc/renewal_test.go` | A3 worker (motion opt-in): sustained RA renewal across lifetimes + cancellation, independent per-axis outcomes, STOP clears manual |

**Design decisions (per the review):** the tests are functional (they assert continued
`move_axis_*_active` flags and removal on cancel/STOP), not timing assertions; the timing
measurement (cadence, latency, distribution) remains owner-side via the `events` SQLite log
and fresh STATE flags, per §11. Real movement is gated behind `CDC_MOTION=1` and a clean
mechanical state; HOME is never redefined. The direct CDC suite and the Alpaca integration
suite are documented to run in separate phases (shared serial port).

**Safety corrections (per the review):** movement tests register `registerMotionCleanup`
before the first movement (explicit STOP → confirm fresh-STATE REST → report failure as
operator intervention), and `requireSafeState` requires REST with no maintained tracking,
no manual and no pulse-guide component, certain position and a `safeMarginDeg` limit
margin. `detectMount` distinguishes an optional hardware suite (skip when `CDC_REQUIRE`
unset) from an explicitly requested one (`CDC_REQUIRE=1` fails on detection error), and
`NRM_TEST_PROFILE` fails on a profile mismatch.

**Not covered by these tests (reused or deferred):** the full mechanical command surface
(SLEW_TO, TRACKING_*, SLEW_AND_TRACK, PULSE_GUIDE, SET_HOME, PARK/UNPARK, RESET,
CONFIG_LIMITS writes) reuses the firmware CDC suite (`test/proto`) and the gateway Alpaca
suite; replay/transport-fault injection, DTR session replacement, firmware restart and
physical timing remain deferred to the owner-side execution matrix (§4–§10).

---

## 17. Remaining scenario disposition (the review matrix, item 7)

Each scenario below is one of: **implemented** (a `test/cdc` test), **existing** (sufficient
existing coverage, with a concrete reference), **procedure** (an explicit owner-side
validation procedure), or **deferred** (reason + remaining acceptance criteria). This does
not classify requirements as "owner-side" without an executable procedure.

| Scenario | Disposition |
|---|---|
| Sustained renewal, cancellation, independent axes, STOP clears manual | **implemented** — `test/cdc/renewal_test.go` |
| Handshake/CAPS/STATE/CONFIG_GET coherence, disconnect/reconnect | **implemented** — `test/cdc/client_test.go` |
| Natural authorization expiration (no DTR) | **existing** — firmware CDC `test/proto/test_man.py` exercises expiry; the gateway's "stop renewing → expire" is the inverse of the sustained-renewal test |
| Partial authorization success vs real firmware | **procedure** — owner issues `MoveAxisSpeed` with one axis beyond the MoveAxis ceiling (`MOTORS_MOVE_AXIS_MAX_DPS` = 2.0) and observes `move_axis_*_active` for the accepted axis only; the rejection path is unit-tested (`TestMoveAxisSpeedPartialSuccess*`) |
| Disconnect during active manual motion | **procedure** — issue `MoveAxis`, then `m.Disconnect()`; observe firmware `move_axis_*_active` and confirm no gateway reauthorization (the authorization is not recreated; DTR invalidates it) |
| Gateway session reconciliation | **procedure** — reconnect through the gateway `mount` model (not the direct client), read fresh STATE, and confirm it observes (does not replay) actual firmware state. `TestSessionReconnect` is a **direct-client** re-handshake with unchanged `boot_id`; it is not, by itself, evidence for the gateway model's session establishment/reconciliation (E487's gateway portion) |
| Firmware restart (`boot_id` change) | **procedure** — issue `RESET` (or power-cycle), observe the `boot_id` change and `disconnect`; covered unit-level by `loadState` restart detection. A plain reconnect (unchanged `boot_id`) is asserted by `TestSessionReconnect`; a `boot_id` change across it fails |
| Integrated replay (E486) | **deferred** — the firmware idempotency ring and gateway transport correlation are unit-tested, but real-device repeated-id/collision injection requires a deliberate test-only mechanism that is **not implemented**; remaining acceptance = integrated replay evidence (no duplicate physical effect) |
| STOP concurrent with renewal | **procedure** — sustain `MoveAxis`, issue global `STOP`, observe both flags go false and the worker stop (no renewal while STOP pending) |
| Compatible base/manual/pulse components | **existing** — firmware CDC `test_trk_preserve.py`; gateway composite admission is unit-tested |
| Existing Alpaca suite compatibility (v2→v3) | **procedure** — run `go test -tags integration ./test/alpaca/...` against a live mount; report any migration-assumption skips separately (astronomical cases remain deferred to ASTRO01.7.6) |

---

## 18. Finite motion during maintained tracking (confirmed consumer defects)

The owner reports that SLEW and GOTO requests do not work while the mount is tracking.
Independent source inspection distinguishes two **confirmed consumer defects** from the
astronomical GOTO path, which is already correct.

### 18.1 Confirmed defects (D28 — SLEW_TO requires REST; no implicit replacement)

- **E532** — `MoveAxisBy` (`internal/mount/move_relative.go:29`) issues `SLEW_TO` directly
  without closing an active continuous session. Under TRACKING the firmware rejects
  `SLEW_TO` with `INVALID_STATE`. The frontend angular SLEW controls use this path.
- **E533** — `FindHome` (`internal/mount/park.go:47`) issues `SLEW_TO(0,0)` directly without
  the REST-only transition. Same D28 violation.

These are **consumer** defects, not evidence that the firmware admission contract is
incorrect.

### 18.2 Astronomical GOTO (SlewTo) — correct in source, failure is not the same root cause

`SlewTo` (`internal/mount/slew.go`) already validates coordinates/site, captures the intent,
pre-validates reachability, issues `TRACKING_STOP` when `STATE == "tracking"` (with the
captured-epoch predicate and `clearAuth`, and **without** `beginInvalidation`), invalidates
STATE, re-observes fresh, re-plans, and issues `SLEW_AND_TRACK` when tracking was previously
maintained. This path is correct. The GOTO failure therefore requires diagnosis; the
following are **unverified hypotheses**, not confirmed defects:

- **H1 — site not configured.** `SlewTo` returns `errSiteNotConfigured` before any motion
  when latitude/longitude are unset (D08). This fails GOTO regardless of tracking.
- **H2 — unreachable target.** `planDestination` returns `!ok` → `ResultOutOfRange`.
- **H3 — stale cached STATE.** The initial observation uses the STATE cache
  (`alpacaFreshness` = 100 ms); a stale "ready" snapshot could skip `TRACKING_STOP`, so
  `SLEW_TO` is issued against a still-tracking mount → `INVALID_STATE`.
- **H4 — `TRACKING_STOP` outcome.** A `TRACKING_STOP` rejected (`INVALID_STATE`/error) aborts
  the composite.
- **H5 — concurrent invalidator.** An epoch bump (global STOP / tracking disable) vetoes the
  prerequisite admission.

**Required diagnostic evidence (owner):** the exact Alpaca/UI error (`ErrorNumber` and
message), the STATE at the time (`state`, `tracking_maintained`), and whether the site
(latitude/longitude) is configured.

### 18.3 Proposed product behavior

- Astronomical GOTO preserves previously maintained tracking — already implemented.
- Relative angular SLEW preserves previously maintained tracking — **proposed**; requires
  owner approval if not established by the prior product contract.
- Joystick `MoveAxis` keeps independent continuous manual components — already implemented.
- GO HOME closes an active continuous session, positions at exact mechanical HOME (0,0) and
  does **not** restore tracking — **proposed**.
- Global STOP retains its existing semantics — unchanged.

### 18.4 Proposed minimal correction (not implemented)

Extract one shared transition helper reusing the existing `SlewTo` logic, so the three
finite-motion consumers share the TRACKING-to-REST preparation without a second planner,
state machine or queue:

- `closeContinuousForFinite(cap) (fresh *StateResponse, maintained bool, err error)` —
  observes fresh STATE, and when `STATE == "tracking"` issues `TRACKING_STOP` (captured-epoch
  predicate + `clearAuth`), invalidates STATE, and returns a fresh post-transition
  observation plus whether tracking was maintained.
- `SlewTo` uses it (replaces its inline transition); destination = the astronomical planner,
  restore = `SLEW_AND_TRACK` when maintained.
- `MoveAxisBy` uses it; destination = mechanical `fresh.RaDeg/DecDeg ± degrees` (from the
  post-transition position), restore = `SLEW_AND_TRACK` when maintained (pending §18.3
  approval).
- `FindHome` uses it; destination = exact `(0,0)`, restore = none.

Limits are validated before interrupting valid tracking; no restore after safety
termination, uncertain position, ambiguous completion or obsolete intent (A3 preserved).

### 18.5 Regression tests (proposed, not implemented)

Host-level deterministic tests (scripted transport), asserting actual command sequences:

1. Relative slew from REST → single `SLEW_TO` (or `SLEW_AND_TRACK`), no `TRACKING_STOP`.
2. Relative slew during maintained tracking → `TRACKING_STOP` → fresh STATE → `SLEW_AND_TRACK`.
3. Relative slew during manual-only motion → `TRACKING_STOP` → `SLEW_TO` (no restore).
4. GOTO during maintained tracking → `TRACKING_STOP` → fresh STATE → `SLEW_AND_TRACK`.
5. GO HOME during tracking → `TRACKING_STOP` → `SLEW_TO(0,0)`, no restore.
6. Unreachable destination → rejected **before** any `TRACKING_STOP` (no interruption).
7. Concurrent global STOP → the composite is vetoed; no stale motion.
8. Session replacement mid-composite → prerequisite/final command vetoed.
9. Failed prerequisite or final admission → surfaced, no partial stale motion.
10. Authorization cleanup + PERF01 invalidation preserved on the transition.

### 18.6 Owner decisions

1. Confirm the two consumer defects (E532/E533) and the §18.4 shared-helper correction scope.
2. Approve the §18.3 behavior: relative angular SLEW preserves maintained tracking
   (the GO-HOME no-restore behavior is already the documented FindHome contract).
3. Provide the §18.2 diagnostic evidence for the GOTO failure before asserting its root cause.

## 19. Missing astronomical status values (site not configured)

The owner reports the header showing RA/DEC/LST `--:--:--` and Latitude/Longitude/
Elevation `0`, while the mount is connected, power on, and pier side East. The data flow is
traced end-to-end; the root cause is **the observer site is not configured**, which is
expected behaviour (D08), not a defect.

### 19.1 Data flow and exact source evidence

- `ui.App.Status()` → `mount.Status()` (`internal/ui/app.go:27`, `internal/mount/status.go:58`).
- `Status()` initialises `Ra`/`Dec`/`Lst` to `"--:--:--"` placeholders and sets
  `Settings.Lat/Lon/Elevation` from `SiteLatitude()/SiteLongitude()/SiteElevation()`, which
  return `0` when the site pointers are nil (`internal/mount/status.go:65-75`,
  `internal/mount/state.go` / `site.go`).
- **Where RA/DEC/LST become unavailable:** `Status()` gates the astronomical fields on the
  site being configured — LST only inside `if m.siteConfigured()`
  (`status.go:79-81`), and RA/DEC/LST only inside `if cap.caps != nil && siteSet`
  (`status.go:108-113`), where `siteSet == m.site.lat != nil && m.site.lon != nil`
  (`captureSiteTime`, `state.go:51-65`). With no configured site, `siteConfigured()` is false
  and `siteSet` is false, so all three stay `--:--:--`.
- `siteConfigured()` (`site.go:61-65`) requires **both** latitude and longitude pointers to
  be non-nil; elevation is optional. A missing file or a file without `site_lat`/`site_lon`
  loads an unconfigured site (`loadConfigFrom`, `config_file.go:47-56`); the model preserves
  the missing-vs-zero distinction via **nullable** `*float64` (`config.SiteLat/SiteLon`).

### 19.2 Missing vs valid-zero coordinates

The **model** distinguishes them correctly (nil pointer = not configured; a non-nil zero
pointer = a valid 0° site). The **UI `Status.Settings`** uses non-nullable `float64`, so the
frontend renders `0` for both a missing site and a genuine 0° site. The astronomical fields
do carry the distinction (`--:--:--` = unavailable vs a formatted value), so this is an
observability limitation of the settings display, **not** a correctness defect: the gateway
never fabricates coordinates from an unconfigured site (D08).

### 19.3 Relationship to the reported failures

- The missing RA/DEC/LST and the **astronomical GOTO** failure share the same root cause:
  `errSiteNotConfigured` (site unconfigured). This confirms hypothesis H1 of §18.2; it is
  not a 7.6 deferral, not a config-load defect, not a frontend defect, and not a regression.
- The **SLEW** failure during tracking is separate: E532/E533 (§18.1), the D28 consumer
  defects — unrelated to the site.
- Astronomical status availability does **not** depend on tracking: a stationary mount with a
  configured site renders RA/DEC/LST from the mechanical position + site + host clock.

### 19.4 Expected behaviour and owner action

Configure the site (latitude and longitude, and optionally elevation) via the UI
`Set Location` (`ui.App.SetLocation` → `mount.SetSite`, persisted to JSON) or Alpaca
`setsite`. After configuration, RA/DEC/LST are computed and GOTO proceeds. No code change is
required, and no default observer coordinates are introduced.

### 19.5 Owner decisions

1. Confirm the observability limitation (settings display shows `0` for an unconfigured site)
   warrants a minor UI indication ("not configured") or is acceptable as-is.
2. Provide the configured site values, or confirm that configuring the site resolves the
   reported status and GOTO problems.

## 20. E532/E533 correction — scope and implementation status

The owner confirms movement does not work while tracking. The correction is authorised
(section 3 of the current instruction): the shared finite-motion preparation mechanism of
§18.4.

### 20.1 Movement-path classification (independent)

- **`MoveAxisBy` (relative angular SLEW)** — E532: issued `SLEW_TO` under TRACKING without
  the REST-only transition. D28 violation.
- **`MoveAxis` / `MoveAxisSpeed` (continuous manual)** — **not** defective: `MOVE_AXIS` is
  admitted from REST or TRACKING (D28) and adds an independent manual component under the
  approved B+M+P architecture. No E532-equivalent defect.
- **`SlewTo` (astronomical GOTO)** — correct in source: `TRACKING_STOP` → fresh re-observe →
  `SLEW_AND_TRACK` when maintained. Its reported failure is the site-not-configured root
  cause (§19), not a D28 defect.
- **`FindHome` (GO HOME)** — E533: issued `SLEW_TO(0,0)` under TRACKING without the
  transition. D28 violation.

### 20.2 Implemented: shared transition helper (done)

`closeContinuousForFinite(cap, s)` was extracted in `internal/mount/slew.go` and `SlewTo`
refactored to use it (behaviour-preserving): it closes an active TRACKING session via
`TRACKING_STOP` (captured-epoch predicate + `clearAuth`), invalidates STATE, and returns the
fresh post-transition observation plus whether maintained tracking was active.

### 20.3 Pending (blocked by the auto-mode classifier): consumer fixes

`MoveAxisBy` and `FindHome` still issue `SLEW_TO` directly; the following minimal change
(when re-authorized) closes the continuous session first:

- `MoveAxisBy` — after `readState`, call
  `s, _, err = m.closeContinuousForFinite(cap, s)`, then compute the relative destination
  from the fresh post-transition `s.RaDeg`/`s.DecDeg` and issue `SLEW_TO` (no restore).
- `FindHome` — after a `readState`, call
  `_, _, err = m.closeContinuousForFinite(cap, s)`, then issue `SLEW_TO(0,0)` (D06: no
  restore).

This preserves D28, uses the post-transition position, and never turns manual-only motion
into maintained tracking. The "relative SLEW preserves maintained tracking" behaviour
(§18.3) remains **subject to owner approval** and is not implemented by this minimal fix.

### 20.4 Proposed regression tests (host, deterministic; not yet added)

Reproduce E532/E533 before/after the fix, asserting actual command sequences via the
scripted transport:

1. `MoveAxisBy` from REST → single `SLEW_TO`, no `TRACKING_STOP`.
2. `MoveAxisBy` during maintained tracking → `TRACKING_STOP` → fresh STATE → `SLEW_TO`.
3. `MoveAxisBy` during manual-only motion → `TRACKING_STOP` → `SLEW_TO` (no restore).
4. `FindHome` during tracking → `TRACKING_STOP` → `SLEW_TO(0,0)`, no restore.
5. `SlewTo` (GOTO) during tracking → `TRACKING_STOP` → `SLEW_AND_TRACK` (already correct).

### 20.5 Proposed CDC integration coverage (hardware; not yet added)

A tracking-establishing helper (safe REST precondition → `SetTracking(true)` → confirm
`tracking_maintained`), separate from `requireSafeState`, for: MoveAxis per-axis and both
axes during maintained tracking, sustained renewable authorization over tracking, selective
manual cancellation preserving base tracking, relative SLEW during tracking, GOTO during
tracking, GO HOME during tracking, and global STOP removing all components. These are
opt-in (`CDC_MOTION=1`) and never weaken `requireSafeState`.

## 21. Blocking regression: movement unavailable during tracking

The owner reports that, while tracking, joystick / GOTO / GO HOME and other movement are
unavailable until an explicit STOP. This is traced end-to-end; the failures are **per-path,
not a single common gateway/frontend gate**.

### 21.1 Trace (frontend → Go → firmware)

- **Frontend** (`frontend/src/index.html`, `frontend/src/app.js`): every movement button is
  `:disabled="isError"` only — **no tracking gate**. The joystick `joyStart` calls
  `MoveAxisSpeed` unconditionally; `doSlew` calls `MoveAxisBy`; `doSlewToCoordinates` calls
  `SlewTo`; `home` calls `FindHome`. The speed ladder (`MoveAxisSpeeds`) is the nonzero
  `moveAxisPresets`, so `joyStart` issues a nonzero rate.
- **Go model** (`internal/mount/motion_intent.go`): `captureMotionIntent` and `admissionHook`
  gate on session validity, `stopPendingCount` and `intentEpoch` — **not** on tracking state.
  `MoveAxis`/`MoveAxisSpeed` are therefore admitted while TRACKING.
- **Firmware** (`main/motors/motors_motion_task.c:477-586`): `motors_move_axis_authorize`
  admits `MOVE_AXIS` from TRACKING (D28: REST or TRACKING); its only motion gate is
  `motors_active_op` (BUSY for a finite op), which is false during maintained tracking.

### 21.2 Common vs independent root cause

There is **no common "tracking blocks movement" gate** in the frontend or the Go model. The
observed failures are independent:

- **Relative angular SLEW** (`MoveAxisBy`) — **E532**: `SLEW_TO` under TRACKING without
  closing the session → firmware `INVALID_STATE`.
- **GO HOME** (`FindHome`) — **E533**: `SLEW_TO(0,0)` under TRACKING without closing the
  session → firmware `INVALID_STATE`.
- **Astronomical GOTO** (`SlewTo`) — correct in source (`TRACKING_STOP` → `SLEW_AND_TRACK`);
  its reported failure is the **site-not-configured** root cause (§19), not a D28 defect.
- **Joystick** (`MoveAxis`/`MoveAxisSpeed`) — **unexplained by the inspected code**: the
  gateway and firmware (as read) admit `MOVE_AXIS` from TRACKING under B+M. The owner's
  joystick failure while tracking requires firmware-side or runtime diagnosis and is **not**
  attributed to E532/E533.

The "STOP makes movement possible again" observation is consistent with each failure being
tracking-specific: STOP terminates tracking (→ REST), after which finite ops and MOVE_AXIS
are admitted from REST.

### 21.3 Required owner diagnostics (blocking)

1. The **exact `MOVE_AXIS` result code** issued while tracking (serial capture or the events
   `event_mount_response` for `subject="control"`), to establish whether the firmware rejects
   it and with which code (`BUSY`/`INVALID_STATE`/`INVALID_AUTHORIZATION`/other).
2. The **STATE flags** after a joystick attempt while tracking (`state`,
   `tracking_maintained`, `move_axis_ra/dec_active`).
3. Confirm the **flashed firmware** matches the current frozen source and the D28 admission
   (MOVE_AXIS from TRACKING).

### 21.4 Minimal correction strategy (pending evidence)

Apply the E532/E533 correction (§20) for the finite-op paths, and hold the joystick path
until the §21.3 diagnostic identifies the actual MOVE_AXIS rejection. No new finding
identifier is allocated for the joystick failure until it is independently confirmed.

### 21.5 Persistent regression: no movement during tracking despite passing CDC flags (new evidence)

**Owner observation (reproduced).** After all seven Go CDC integration tests passed on Monturita,
NRM and BFT, the owner confirms GOTO and joystick movement still produce **no movement** while
maintained tracking is active. The passing CDC suite does not refute the regression.

**Coverage gap identified.** `test/cdc/renewal_test.go::TestMoveAxisDuringMaintainedTracking`
completed in ~20–50 ms and asserted only the firmware *flags* (`tracking_maintained`,
`move_axis_ra_active`) immediately after admission — it never observed the **mechanical
position** (`ra_deg`/`dec_deg`). A mount whose firmware sets the manual-rate flag but does not
actually step the motor passes such a test. **Strengthened:** the test now records `ra_deg`
before `MoveAxis`, sustains the correction across eight 200 ms authorization lifetimes (asserting
the manual component and maintained tracking stay active), asserts the mechanical RA advances in
the expected direction with ≥50% of the requested magnitude, then cancels and re-checks the
flags. The CDC suite can now catch "flag set but no motion".

**Path trace (all converge on the mount model).** UI joystick → `App.MoveAxisSpeed` →
`mount.MoveAxisSpeed` → per-axis `MoveAxis`; Alpaca `moveaxis` → `mount.MoveAxis`; UI GOTO →
`App.SlewTo` → `mount.SlewTo` → `SlewAndTrack`/`SlewTo`; Alpaca `slewtocoordinatesasync` →
`mount.SlewTo`; the CDC test calls `mount.MoveAxis`/`mount.SetTracking` directly. All share the
same admission (`captureMotionIntent`/`admissionHook`, epoch + stop-pending gate), authorization
publication (`storeAuth`/`clearAuth`/`applyRenewalOutcome`) and the single renewal worker. The
difference between the paths is **observability, not a separate gate**: the CDC suite observed
flags, the Alpaca MoveAxis suite observes celestial drift, the owner observes real motion.

**Not assumed.** No common root cause is assumed. Candidates are: firmware B+M execution (flag
set, motor not stepping), a renewal failure invisible to the prior flag-only check, or a
hardware/mechanical cause. The strengthened CDC position check and the focused Alpaca
regressions (§21.6) are the diagnostic instruments; the §21.3 serial/STATE diagnostics remain the
next evidence step. The movement regressions stay **open**.

### 21.6 Focused executable Alpaca regressions (owner-side)

Verify **coordinate progression and operation completion**, not merely command responses or state
flags, and do **not** issue an external STOP before the operation under test:

- GOTO from REST — `TestGotoFromRest`, `TestGotoToCurrentPosition` (arrival + slewing false).
- GOTO during maintained tracking — `TestGotoPreservesTracking`, `TestGotoPreservesTrackingRate`.
- GOTO completion with tracking continuation — `TestGotoStopCancelsTrackingResume`,
  `TestGotoWithoutTrackingStaysOff`.
- MoveAxis during maintained tracking — `TestMoveAxisDuringMaintainedTracking` (celestial drift).
- Independent manual axis cancellation — `TestMoveTwoAxesDuringMaintainedTracking`.

```sh
go test -tags integration -count=1 -v ./test/alpaca/ \
  -run 'GotoFromRest|GotoToCurrentPosition|GotoPreservesTracking|GotoPreservesTrackingRate|GotoStopCancelsTrackingResume|GotoWithoutTrackingStaysOff|MoveAxisDuringMaintainedTracking|MoveTwoAxesDuringMaintainedTracking'
```

## 22. Complete functional integration test migration (historical → Go)

The owner has prioritised the complete migration of the historical functional integration
suite to the Go gateway, to restore product-level regression coverage. This section
inventories, classifies and traces the historical and current tests, and defines the
migration scope. Analysis only — no test or production change is made this round.

### 22.1 Inventory

**Firmware (`mount_firmware`)**

- `test/host/` (24 modules) — production C with RTOS/GPTimer/GPIO mocked: curve/step math,
  fine positioning, HOME exactness, microstep selection, peak selection, slew admission/
  completion/duration, tracking resolution, MoveAxis authorization/limit/setpoint, stop
  barrier, profile contract, unified tracking. **Firmware-owned; no migration.**
- `test/proto/` **mechanical (active)**: `test_actions` (SLEW_TO/SLEW_AND_TRACK),
  `test_capabilities`, `test_csv`, `test_gui` (PULSE_GUIDE), `test_guide_effect`,
  `test_limits` (CONFIG_LIMITS), `test_man` (MOVE_AXIS/RENEW), `test_move_axis_continuous`,
  `test_phd_calibration`, `test_position_diagnostic`, `test_prk` (PARK/UNPARK), `test_ref`
  (SET_HOME/SLEW_TO(0,0)), `test_session`, `test_state`, `test_stp` (STOP), `test_trk`,
  `test_trk_preserve`, `test_val`, `test_nvs_write` (opt-in). **Firmware-owned; stay.**
- `test/proto/` **deferred astronomical (excluded by `collect_ignore`)**: `test_cfg`,
  `test_got`, `test_got_flip`, `test_got_guide`, `test_got_limits`, `test_got_meridian`,
  `test_got_seq`, `test_got_sites`, `test_got_speed`, `test_got_time`, `test_got_tracking`,
  `test_mer`. **Migrate to Go** (astronomy is gateway-owned, D06/D07/D08/D34).

**Gateway (`mount_panel`)**

- `internal/mount/` unit: geometry (`geometry_test`, `geometry_plan_test`, `horizontal_test`),
  tracking/guide (`tracking_guide_test`), A3 (`motion_intent_test`, `abort_slew_test`),
  PERF01 (`cache_test`, `state_test`, `session_test`), config (`config_file_test`), history.
- `internal/mountproto` + `internal/proto`: literal-wire + transport.
- `test/alpaca/` (28 files, `integration` tag) — the Go port of the historical Alpaca
  pytest; a subset is `t.Skip`'d because the historical case required the removed firmware
  debug REST endpoints (`/api/status`, `/api/limits`, `/api/stop`,
  `/api/slew-to-coordinates`), UDP discovery, or the physical axis position.
- `test/cdc/` (`integration` tag) — the direct CDC suite (client + renewal).

### 22.2 Responsibility allocation (per the approved architecture)

- **Firmware-owned (stay):** mechanical motion, STEP/GPTimer, REF02, accel/decel, MRES,
  mechanical limits, safety/reference integrity, firmware state transitions, MOUNT v3
  admission, authorization expiry, session/replay. (`test/host` + `test/proto` mechanical.)
- **Go-owned (migrate):** RA/DEC, hour angle, LST, UTC, observer site config/persistence,
  geometry, pier side, target planning, DestinationSideOfPier, tracking rates, guide-rate
  conversion, reachability. (The deferred astronomical tests.)
- **Product integration (migrate):** coordinated Go+firmware behaviour exercised through the
  production `mount` model, `mountproto` client, Alpaca and the UI bindings.

### 22.3 Traceability (deferred astronomical → Go equivalent → disposition)

| Historical (test/proto, deferred) | Go equivalent | Disposition |
|---|---|---|
| `test_cfg` (site/time/sidereal) | `config_file_test.go`, `test/alpaca/cfg_test.go` (SetSite/SetUTCDate/SiderealTimeCoherent) | migrated |
| `test_got` (GOTO from REST, target, impossible, concurrent) | `geometry_plan_test.go`, `test/alpaca/got_test.go` | migrated |
| `test_got_flip` / `test_got_meridian` / `test_mer` (flip, pier side, meridian crossing) | `geometry_plan_test.go`, `horizontal_test.go`, `test/alpaca/{got_meridian,mer}_test.go` | migrated |
| `test_got_guide` (guide during GOTO) | `tracking_guide_test.go`, `test/alpaca/got_guide_test.go` | migrated |
| `test_got_sites` (across sites) | `test/alpaca/got_sites_test.go` | migrated |
| `test_got_tracking` (GOTO preserves tracking/rate) | `test/alpaca/got_tracking_test.go` | migrated |
| `test_got_limits` (beyond/exact/return-to-valid limit) | beyond/return-to-valid in `got_limits_test.go`; exact boundary in `geometry_test.go` (`TestGermanDecLimitBoundaries`, `TestGermanRaLimitBoundaries`) + `geometry_plan_test.go` (`TestForkReverseLimitsAndPeriodicity`) | **split** (Alpaca + unit) |
| `test_got_seq` (consecutive, NINA-style, from-home) | consecutive/from-home/NINA in `got_seq_test.go`; near-limit correction in geometry unit tests | **split** (Alpaca + unit) |
| `test_got_speed` (speed/duration) | speed ladder + ramp are firmware-owned (`test/host/test_slew_duration.py`) | **firmware-owned** |
| `test_got_time` (duration matches ramp) | ramp model is firmware-owned (`test/host/test_slew_duration.py`); celestial arrival covered by `got_test.go`/`got_seq_test.go` | **firmware-owned** |

The skipped cases resolve to three dispositions, none of which re-introduces the removed
debug REST endpoints or relocates whole scenarios to CDC:

1. **Split (Alpaca public + gateway unit), with a residual integrated gap:** the exact/near
   DEC-limit boundary — Alpaca covers the universally-reachable and rejection cases
   (`TestGotoBeyondDecLimitRejected`, `TestGotoReturnsToValidAfterRejection`); the profile-aware
   exact-boundary *reachability* is gateway geometry, covered by the deterministic unit tests.
   The mechanical limit value is not exposed over Alpaca (no `declinationlimit` property), so the
   **integrated** GOTO-to-exact-boundary positioning is a residual gap: the unit tests prove the
   mathematical reachability, but no Alpaca test exercises the actual positioning at the boundary.
   That is recorded as a gap, not "equivalent coverage".
2. **Firmware-owned (ramp model):** GOTO duration/speed scale with the mechanical ramp
   (`goto_time(mechanical distance, speed, accel)`), a firmware contract validated
   deterministically by `test/host/test_slew_duration.py` and the firmware CDC
   `assert_goto_duration`. Alpaca has no per-GOTO speed and no raw axis distance; only
   celestial arrival is observable, which the active GOTO tests cover.
3. **Firmware-owned (mechanical position/limits):** MoveAxis reverse/two-axis/limit and
   tracking-at-limit use the raw axis position and operational limits, both removed from the
   v3 wire (D31/D32 expose only executed mechanical position, consumed by the gateway, not
   re-exposed through Alpaca). These stay in `test/host`/`test/proto` (active).

### 22.4 Missing coverage (the gaps to restore)

1. **Skipped Alpaca astronomical cases** (GOTO speed/time duration, exact/near limit
   boundary, NINA near-limit correction, physical position/limits observability) — restore
   their public functional coverage **through Alpaca**, and allocate only the internal
   mechanical assertions (physical position/velocity, limits) to `test/cdc` or the Go geometry
   oracle.
2. **Movement during maintained tracking** (the blocking regression, §20.5/§21): joystick RA/
   DEC/both during tracking, manual cancellation preserving base, sustained renewable
   authorization over tracking, relative slew during tracking, GOTO during tracking, GO HOME
   during tracking, STOP removing all components — **primarily through Alpaca**, with CDC
   only for the firmware flags that Alpaca cannot observe.
3. **Frontend/gateway consumer coverage**: astronomical status availability (RA/DEC/LST
   with valid inputs), the control enablement vs `TRACKING`, and the public Alpaca property
   consistency — assert that the failing consumers (joystick/GOTO/HOME) reach the firmware
   without an external STOP.

### 22.5 Implementation sequence (Alpaca-first; proposed, not authorised)

1. Restore the skipped Alpaca functional scenarios **through the public Alpaca interface**
   (GOTO duration/reachability/limits, MoveAxis movement, tracking, FindHome, AbortSlew,
   PulseGuide, configuration/astronomical properties); split only the internal mechanical
   observations to `test/cdc`/unit when Alpaca cannot establish them.
2. Add the tracking-during-motion scenarios **to the Alpaca suite** (with position
   progression), plus the `establishMaintainedTracking` CDC helper for the firmware flags.
3. Add frontend/gateway consumer coverage (status + Alpaca property consistency + control
   enablement).
4. Re-run the owner-side suites per §23; investigate any failure in the established order
   (test → fixture → harness → isolation → protocol adaptation → approved requirement →
   production defect), without weakening tests.

**Scope estimate (from the actual inventory):** ~12 deferred astronomical modules, ~15
skipped Alpaca cases across ~10 files, ~8 tracking-during-motion scenarios, and the new
consumer-coverage cases. No parallel protocol client, astronomy, planner or renewer is
introduced.

### 22.6 Acceptance criteria

1. Every historical functional requirement has a disposition (retained / adapted / migrated /
   equivalent / split / superseded-by-approved-decision / pending), each with source evidence.
2. The deferred astronomical coverage is present in the Go gateway at equivalent tolerances.
3. The skipped Alpaca cases are restored through Alpaca (or split, with only internal
   observations in CDC/unit), not relocated wholesale to CDC.
4. The tracking-during-motion scenarios exercise the failing consumers end-to-end without an
   external STOP.
5. NRM-HA, BFT and Monturita profiles are preserved.

### 22.7 Owner decisions

1. Approve the §22.4/§22.5 migration scope (or a subset) before test implementation.
2. Approve the "relative angular SLEW preserves tracking" policy (§18.3) — it affects the
   relative-slew-during-tracking expected result.
3. Provide the site configuration for the astronomical scenarios (or confirm the observability
   limitation of §19 is acceptable).

### 22.8 Approved testing strategy (owner)

- **Alpaca integration is the primary functional regression suite.**
- **UI testing complements Alpaca** for application-specific functionality.
- **Existing specialised lower-level suites** (firmware host/proto, gateway unit + CDC)
  remain responsible for implementation-specific guarantees.

The migration objective is **complete functional equivalence** through the Alpaca suite,
not a larger number of direct CDC tests. The CDC suite is preserved for protocol, session
and authorization-renewal guarantees it already establishes (movement from REST, flags);
it is **not** presented as comprehensive movement-during-tracking coverage.

### 22.9 Complete Alpaca inventory (gateway `test/alpaca`, `integration` tag)

The suite drives the running gateway over HTTP (default `http://localhost:11111`,
`ALPACA_BASE` override), against a live mount + `go run .`; profile via `germanEquatorial`
(alignmentmode 1=fork/2=german). Functional areas and their current status:

| Area | Files | Status |
|---|---|---|
| Identity/capabilities/connect/disconnect/discovery | `con_test`, `v4_test` | active (UDP discovery partially skipped) |
| GOTO (REST, target, impossible, concurrent) | `got_test` | active |
| GOTO tracking preservation/rate | `got_tracking_test` | active |
| GOTO meridian crossing / side of pier | `got_meridian_test`, `mer_test` | active |
| GOTO across sites | `got_sites_test` | active |
| GOTO guide during goto | `got_guide_test` | active |
| GOTO limits (beyond/return/exact) | `got_limits_test` | beyond/return active; exact-boundary → geometry unit tests |
| GOTO sequence (consecutive/NINA/from-home) | `got_seq_test` | consecutive/NINA/from-home active; near-limit → geometry unit tests |
| GOTO speed / small / duration | `got_speed_test`, `got_time_test` | **firmware-owned** (ramp model; `test/host/test_slew_duration.py`) |
| PulseGuide directions/duration/rates | `gui_test` | active (tracking prerequisite restored; no-tracking rejection added) |
| MoveAxis (speed/reverse/two-axis/out-of-range/limits) | `man_test` | speed/reverse/two-axis/out-of-range active via celestial drift; limit → firmware host suite |
| Tracking enable/disable/rate/order/limit | `trk_test` | enable/disable/rate/order/stable active; rate-coherence → `tracking_guide_test.go`; at-limit → firmware `test_trk.py` |
| STOP/abort/preserve/global | `stp_test` | abort/preserve active; global STOP → firmware `test_stp.py` |
| PARK/UNPARK | `prk_test` | active |
| HOME/find-home/tracking/mid-goto | `ref_test` | active |
| Limits (runtime) / session | `limits_test`, `session_test` | CONFIG_LIMITS (v3, id 4) retained but not exposed via the Alpaca bridge; runtime-limit change firmware-owned (`test_trk.py`, `--allow-limit-modification`); static-limit rejection covered by `got_limits_test.go` + geometry unit tests |
| Resilience (lost response, client disconnect) | `resilience_test` | 1 skipped (raw socket) |
| Site/time/sidereal | `cfg_test`, `time_source_test` | active |
| Concurrency (polling, transaction ids) | `concurrent_test` | active |
| Validation (numeric/enum/transaction echo) | `val_test` | active |

The remaining skips resolve to three dispositions (§22.3): **split** (the exact/near DEC
limit boundary → gateway geometry unit tests, because the mechanical limit value is not
exposed over Alpaca), **firmware-owned** (the ramp model and mechanical position/limit
observations, which stay in `test/host`/`test/proto`), and **bridge-absent** (the v2 debug
REST `/api/status`/`/api/stop` are gone, and the v3 CONFIG_LIMITS command — which *does*
retain runtime operational-limit configuration — is not exposed through the Alpaca bridge;
those runtime-limit-change scenarios remain firmware-owned, `test_trk.py` opt-in
`--allow-limit-modification`). None re-adds a debug endpoint or relocates a whole scenario to
CDC. The tracking-during-motion scenarios (joystick/GOTO/HOME during maintained tracking) are
covered in this suite (`man_test.go`, `got_tracking_test.go`, `ref_test.go`) with the
firmware flags in `test/cdc`.

### 22.10 Complementary UI testing architecture (minimal, not installed)

The frontend is a Wails + Alpine.js app built by a Node `build.js` (inline HTML/CSS/JS); it
has **no test framework**. UI-specific functionality not covered by Alpaca:

- settings/config persistence and the missing-vs-valid-zero site distinction;
- device connection chips and their enablement;
- joystick enablement, speed-ladder selection and release;
- relative angular SLEW and GOTO input validation;
- control availability vs `TRACKING`/`ERROR`/`PARKED`;
- RA/DEC/LST and error rendering; event history.

**Recommended minimal toolchain (not installed):**

1. **Go binding contract tests** — deterministic, no framework: assert each `ui.App` method
   delegates to the correct `mount` method (e.g. `SetLocation→SetSite`,
   `MoveAxisSpeed→MoveAxisSpeed`, `Status→Status`), reusing the existing Go test infra.
2. **Frontend pure-logic tests** via Node's built-in `node:test` (no dependency) for the
   validation helpers (`locationDraft`, `doSlewToCoordinates` RA/DEC checks, `fmt`,
   `mountStatusText`), with `app()` mocked.
3. **Deferred** full browser E2E (Playwright/Cypress) until the functional equivalence is
   restored — it would duplicate the Alpaca scenarios.

UI tests detect frontend-specific restrictions (control enablement vs TRACKING) and must not
duplicate the Alpaca functional scenarios.

### 22.11 Migration implementation status (test files added; production frozen)

**Scenario-level finding (why the existing suite did not expose the owner's failures):**

- **GOTO during maintained tracking** — already covered by `test/alpaca/got_tracking_test.go`
  (`TestGotoPreservesTracking`, `TestGotoPreservesTrackingRate`), but these call
  `setupSiteTime` and so run with a **configured** site; they do not reproduce the
  owner's site-unconfigured GOTO failure.
- **FindHome during tracking** — already covered by `test/alpaca/ref_test.go`
  (`TestFindHomeInTracking`).
- **MoveAxis (joystick) during maintained tracking** — **was missing**: `man_test.go`
  exercised `MoveAxis` only from REST. This is the joystick gap, not E532/E533.

**Test files added (not executed):**

- `test/alpaca/man_test.go` — `TestMoveAxisDuringMaintainedTracking`,
  `TestMoveTwoAxesDuringMaintainedTracking` (Alpaca public interface, no external STOP).
- `test/cdc/renewal_test.go` + `test/cdc/setup_test.go` —
  `TestMoveAxisDuringMaintainedTracking` (firmware flags: `move_axis_*_active` +
  `tracking_maintained`), with the `establishMaintainedTracking` helper (separate from
  `requireSafeState`).
- `internal/ui/app_test.go` — `TestAppBindingDelegation` (Wails binding contract, no
  hardware).

**Completed across the two migration rounds (tests + frontend + docs):**

- **MoveAxis observation corrected to the v3 model**, with the public Slewing regression
  recorded as **E534** (§22.12): MoveAxis establishes a continuous manual session the firmware
  reports as `tracking`, so the four stale v2 tests that polled `slewing` were corrected to
  observe the public celestial coordinates (after `moveObserveStart`). `TestMoveAxisReverse`
  and `TestMoveTwoAxesStopOne` were restored; `TestSlewingDuringMoveAxis` is the **executable**
  E534 regression (it asserts the ASCOM contract and fails until E534 is fixed).
- **REST vs tracking observations distinguished** (§22.12): from REST the post-cancel celestial
  RA returns to the natural sidereal rate (`requireManualStopped`, an upper rate bound — not a
  sidereal-correctness claim); under tracking it is ~constant (`waitStable`); DEC is observed
  directly where the scenario is DEC.
- **PulseGuide prerequisite restored** (`guideStart` + `TestGuideWithoutTrackingRejected`, D28).
- **Limits contract corrected**: CONFIG_LIMITS (v3, id 4) retains runtime limit configuration;
  only the Alpaca bridge endpoint is absent.
- **Frontend testability extraction (authorized)** landed: `frontend/src/app-logic.js` + `app.js`
  delegation + `build.js` inlining + `frontend/test/app-logic.test.js` (`node:test`); the suite
  now covers movement-control eligibility (`statusFlags`), RA/DEC/LST header integration
  (`statusHeader`) and the actual `mountApp` joystick binding invocation/release. The settings
  fixture field mismatch is recorded as **E535**.

**Remaining (individually blocked):** the complementary real-UI browser integration (deferred;
requirement preserved). The Go binding contract (`internal/ui/app_test.go::TestAppBindingDelegation`)
and config tests (`internal/mount/config_file_test.go`) are in place.

### 22.12 Final migration disposition and corrections

**E534 — public Slewing regression (confirmed).** The ASCOM contract requires `Slewing` = True
during MoveAxis (motion from a Slew method *or* MoveAxis; only tracking/PulseGuide/rate motion
are excluded). The gateway derives `Slewing()` from the firmware state string and therefore
reports False during a MoveAxis session. This is a public-interface regression requiring
separate production correction authorization; `TestSlewingDuringMoveAxis` is the executable
regression (asserts the correct contract, so it fails until E534 is fixed), and the
movement-progression (drift) assertions remain.

**REST vs tracking observations.** Three distinct states are asserted with state-appropriate
expectations, not one "stability" tolerance:

1. **Maintained tracking** — the base compensates Earth rotation, so the post-cancel celestial
   RA is ~constant (`waitStable`).
2. **REST** — the post-cancel celestial RA returns to the natural sidereal rate (not zero):
   `requireManualStopped` asserts only an **upper** rate bound (the manual component is removed);
   it does not claim sidereal-rate correctness or to reject a frozen coordinate — the sidereal
   lower-bound check is `TestTrackingKeepsRAStable`'s responsibility.
3. **DEC** — no sidereal residual, so DEC stability is asserted directly where the scenario is DEC.

Initial coordinates are validated (`requireValidRADec`) and cumulative manual travel stays bounded.

**MoveAxis refinements (continued).** Signed direction (`TestMoveAxisReverse` sign reversal),
initial coordinates, observation deadlines (full sequence via `moveAxisObserve`), mechanical
safety (bounded travel from a pole-away position), and PERF01 cache semantics (`stabilityWindow`
= 1 s > 800 ms TTL).

**Limits contract.** MOUNT v3 retains runtime operational-limit configuration as CONFIG_LIMITS
(id 4); only the Alpaca bridge endpoint is absent. The runtime-limit-change scenarios stay
firmware-owned (`test_trk.py`, opt-in `--allow-limit-modification`); the explicit authorization
requirement for modifying actual hardware limits is preserved.

**Traceability — residual gaps (not "equivalent coverage").** The exact/near DEC-limit cases are
recorded as residual gaps: the geometry unit tests prove *mathematical reachability*, but the
*integrated* Alpaca GOTO-to-exact-boundary positioning and exact mechanical boundary behaviour are
not covered (the limit value is not exposed over Alpaca). The mechanical boundary and
limit-termination observations stay in the firmware host/CDC suites; public GOTO completion is
covered by `gotoArrival`, and public state/error propagation by the active Alpaca tests.

**Frontend testability (authorized, landed).** The pure presentation/validation helpers were
extracted to `frontend/src/app-logic.js` (no dependency, no DOM, no Wails); `app.js` delegates to
`AppLogic` and exports `mountApp` via a CommonJS guard (browser build unaffected); `build.js`
inlines `app-logic.js` before `app.js` (build architecture preserved).
`frontend/test/app-logic.test.js` (`node:test`) covers settings validation (`parseLocation`,
including valid-zero and missing-field), GOTO input validation, movement-control eligibility
during TRACKING (`statusFlags` — the `:disabled="isError"` predicate), RA/DEC/LST header
integration (`statusHeader`), the **actual** `mountApp` joystick binding invocation + release
(with a mocked `window.go.ui.App`), astronomical status presentation (`fmt`), and focuser/EAF
event + error handling. The settings fixture field-name mismatch (`elev` read vs `elevation`
bound) is recorded as **E535**.

**E535 correction (authorized, applied).** Owner evidence: `npm test` → 27 tests, 25 passed,
**2 failed** (the two E535 regressions — a valid and a valid-zero draft both returned null).
The canonical field is `elevation` (form binding, draft init, server settings, `SetLocation`
binding); the only mismatch was `parseLocation` reading `d.elev`. Corrected it to read
`d.elevation` (one line). The `parseLocation` fixtures now use `elevation`; both E535 regressions
and their assertions are preserved; valid-zero and missing/invalid rejection are preserved. No
alias/fallback/compatibility layer. E535 status: **corrected and owner-validated** (`npm test`
→ 27/27 passed); the E535 → missing RA/DEC/LST hypothesis remains unverified.

**Owner-confirmed non-hardware execution.** The owner executed the non-hardware suites:
`node --test` (Node.js v26.0.0) → 25 passed / 0 failed; `go test -count=1 ./...` → all 16
test-bearing packages passed; `go test -race -count=1 ./internal/...` → all 16 packages passed,
no data races; the AMB/EAF/FAN suites passed. The original `npm test` (`node --test test/`)
failed with `MODULE_NOT_FOUND` — a **test-runner invocation issue**, not a product defect; the
`test` script is now `node --test` (auto-discovery). These are unit/package suites only: they do
**not** demonstrate integration, physical or historical functional equivalence, and do **not**
close E532–E535 or the owner-observed movement regressions.

**Integration-suite compilation + execution readiness.** The owner also confirmed both hardware
integration suites compile: `go test -c -tags integration -o /tmp/mount-alpaca.test
./test/alpaca/` and `go test -c -tags integration -o /tmp/mount-cdc.test ./test/cdc/`.
`mount_panel/docs/DEVELOPMENT.md` documents the staged owner-performed hardware sequence
(CDC communication-only → CDC motion+renewal → Alpaca functional → focused GOTO-during-tracking
regressions → complete suite + firmware host), with the hardware/firmware, profile, serial-port,
mechanical, site, isolation and motion-safety prerequisites and the mandatory/optional/skipped
dispositions.

**Exact blocker (owner decision required):** the complementary real-UI browser E2E (deferred until
functional equivalence is restored; the requirement is preserved, not dropped).

**Not executed.** No test, build, script, Git, SQL, flash, database or hardware operation was
performed; nothing is reported as passed.

### 22.13 Consolidated outstanding-work list

The single source of truth for what remains in ASTRO01.7.5.5:

**Confirmed findings (production correction pending separate authorization):**

- **E532** — `MoveAxisBy` issues SLEW_TO without closing the tracking session (D28 consumer
  defect). Unfixed (blocked by the auto-mode classifier at the time).
- **E533** — `FindHome` issues SLEW_TO(0,0) without closing the tracking session (D28 consumer
  defect). Unfixed.
- **E534** — the public Alpaca `Slewing` property does not reflect MoveAxis (ASCOM requires True
  during MoveAxis). Executable regression `TestSlewingDuringMoveAxis` is red until fixed.
- **E535** — **corrected and owner-validated.** The settings form binds `settingsDraft.elevation`
  while `parseLocation` read `d.elev`, so the frontend never persisted the observer location
  (owner evidence: 27 tests, 2 E535 regressions failed). The authorized one-line correction makes
  `parseLocation` read `d.elevation` (the canonical field); owner re-ran `npm test` → 27/27
  passed. *Hypothesis (still not demonstrated):* this could explain the missing RA/DEC/LST and
  rejected astronomical GOTO (§19) if the operator configured the site through the frontend; it
  does **not** explain the joystick/HOME failures. Real Wails-binding + settings-persistence
  integration validation remain pending.

**Residual integration gaps (not "equivalent coverage"):**

- Exact/near DEC-limit integrated GOTO positioning — the mechanical limit value is not exposed
  over Alpaca; only mathematical reachability is unit-tested. Blocked on a gateway interface
  decision (expose the limit) or a separate owner disposition.
- Runtime-limit-change (CONFIG_LIMITS, id 4) is not exposed through the Alpaca bridge — retained
  as firmware-owned (`test_trk.py`, opt-in `--allow-limit-modification`).
- GOTO duration/speed ramp — firmware-owned (`test/host/test_slew_duration.py`), not an Alpaca
  observable.
- The complementary real-UI browser E2E — deferred; requirement preserved.

**Mandatory skipped Alpaca tests (each with its justification in §22.9):**

- `got_limits_test.go::TestGotoToExactDecLimit`, `got_seq_test.go::TestNinaCorrectAtDecLimit`
  (profile-specific boundary; unit-covered reachability only).
- `got_time_test.go` (2), `got_speed_test.go` (2) — firmware-owned ramp model.
- `man_test.go::TestMoveAxisLimit`, `trk_test.go` (2), `stp_test.go` (2), `net_test.go`,
  `limits_test.go`, `session_test.go` — firmware-owned / removed v2 endpoint / bridge-absent.

**Delivered this round:** `TestGotoStopCancelsTrackingResume` (GOTO-during-tracking resume
regression), the E534 active-PulseGuide assertion, and the E535 executable regressions.

## 23. Alpaca tracking setup failure — SetTracking is not idempotent (confirmed)

### 23.1 Owner execution evidence

Three focused Alpaca scenarios fail **at setup**, before reaching the operation under test:

- `TestGotoFromRest` (`got_test.go`), `TestGotoPreservesTracking` (`got_tracking_test.go`),
  `TestMoveAxisDuringMaintainedTracking` (`man_test.go`).

Common failure: `PUT tracking rejected: ErrorNumber=1035 invalid_state`. The complete Go CDC
suite passed on all three profiles (it does not use the Alpaca `newTestClient` harness).

### 23.2 Source-level failure path

1. Every Alpaca test begins `newTestClient`, which issues
   `putOK("tracking", {Tracking:"false"})` to guarantee a clean start.
2. `putTracking` (`internal/mountaplaca/setters.go`) → `mount.SetTracking(false)`.
3. `SetTracking(false)` (`internal/mount/…`) **unconditionally** emits `TrackingStop` —
   it never checks the current tracking state.
4. Firmware `motors_tracking_stop()` (`main/motors/…`): `if status != TRACKING → MOTOR_ERR_NOT_READY`.
5. `proto_motor_result_code(NOT_READY) → PROTO_RESULT_INVALID_STATE (11)` (`proto_internal.h`).
6. `mountErrorNumber(ResultInvalidState) → alpaca.ErrInvalidOperation (1035)` (`errors.go`).

The mount is already REST when `newTestClient` runs (the prior test's cleanup left it REST), so
`TrackingStop` is issued from REST and rejected.

### 23.3 Confirmed findings

- **`SetTracking(false)` is not idempotent** — it always emits TRACKING_STOP, which the firmware
  rejects (NOT_READY → 1035) from REST.
- **`SetTracking(true)` is not idempotent either** — `motors_tracking_start` rejects START from
  TRACKING with BUSY → 1035 (`/* TRACKING_START requires REST (D28) */`).
- Neither A3 admission nor the cached state causes the rejection: `SetTracking(false)` uses
  `getConn` + `beginInvalidation` directly (not `captureMotionIntent`/`admissionHook`), and it
  never reads the cached tracking state to short-circuit. The rejection is purely the firmware's
  D23/D28 admission.

### 23.4 Relationship to TestTrackingOrderIdempotent

`trk_test.go::TestTrackingOrderIdempotent` does `tracking=true` five times then `tracking=false`.
Against the current implementation the **second** `tracking=true` (START from TRACKING → BUSY →
1035) already fails, so that scenario is red too — it is the same non-idempotency.

### 23.5 Public Alpaca semantics vs internal admission

The ASCOM Alpaca `Tracking` setter is a **public** property; setting it to the value that is
already in effect must be a no-op. The internal MOUNT v3 `TRACKING_START`/`TRACKING_STOP` admit
only their D23/D28 transitions. An invalid *internal* command transition must not be surfaced as a
public-interface rejection when the *public* request is already satisfied.

### 23.6 Minimum proposed correction (not implemented)

Make `SetTracking` idempotent by observing the cached state before emitting a command:

- `SetTracking(true)`: if `trackingState(state)` is already true → return nil (no-op).
- `SetTracking(false)`: if `trackingState(state)` is already false → return nil (no-op).

This preserves the D23/D28 transitions (the command is emitted only on a real transition) while
making the public setter idempotent. No firmware change; no test-weakening; no STOP inserted into
the harness. The same fix removes the `TestTrackingOrderIdempotent` failure and the UI
`setTracking("none")`/`"sidereal"` no-op path failure.

### 23.7 Remaining hypotheses and focused diagnostic

- Hypothesis (to confirm): the owner's *persistent* no-movement-during-tracking regression (§21)
  is a separate defect; this §23 failure is a distinct setup/admission issue. The two are not yet
  linked.
- Focused diagnostic (optional, using existing facilities): run `TestTrackingOrderIdempotent`
  alone and capture the serial `TRACKING_START` result on the second call (expect BUSY→1035), and
  run `newTestClient`'s `tracking=false` against a REST mount (expect NOT_READY→1035). These
  reproduce §23.3 without new instrumentation.

## 24. Observer-site defaults — historical values lost in the Go migration (confirmed; report only)

### 24.1 Exact historical values (C firmware)

`main/mount/mount_settings_load.c` seeds the factory default site and falls back to it when NVS
is absent or a field is missing:

- **latitude** `-32.8908`
- **longitude** `-68.8272`
- **elevation** `750` (metres)

### 24.2 Current Go behavior (defaults lost)

- `internal/mount/config_file.go`: `config.SiteLat/SiteLon` are `*float64` (nil = absent) and
  `SiteElevation` is `*int`; `loadConfigFrom` on a **missing file** returns an **unconfigured**
  site (nil lat/lon, elevation 0) with only the guide-rate defaults.
- `internal/mount/site.go`: `SiteLatitude()`/`SiteLongitude()` return `0` when nil;
  `siteConfigured()` requires both lat and lon non-nil.
- `internal/mount/status.go`: an unconfigured site leaves RA/DEC/LST as their placeholder and the
  UI's `serverSettings` renders `{lat:0, lon:0, elevation:0}`.

So a first startup with no `config.json` has no site and no astronomical status — the historical
fallback was lost in the ASTRO01 migration.

### 24.3 Confirmed loss and scope

Confirmed: the Go gateway has no site default. This is a **UI/first-run and astronomical-status**
regression, not a cause of the §23 tracking-admission failure or the §21 movement regressions —
the Alpaca scenarios configure the site explicitly (`setupSiteTime`), and the tracking admission
failure is the firmware's D23/D28 admission, independent of site. The two are kept separate.

### 24.4 Proposed localized change (not implemented)

Add one authoritative default in `config_file.go` and apply it only when the file is absent:

- `const defaultSiteLat, defaultSiteLon = -32.8908, -68.8272; const defaultSiteElevation = 750`.
- In `loadConfigFrom`'s `os.IsNotExist` branch, return `SiteLat=&defaultSiteLat,
  SiteLon=&defaultSiteLon, SiteElevation=&defaultSiteElevation` (plus guide-rate defaults).

`json.Unmarshal` already preserves explicit values, including explicit zero coordinates
(`"site_lat": 0` → `&0`), so a present file is untouched. No duplicate config source, no
compatibility layer, no geolocation; the UI keeps rendering the effective Go config via
`serverSettings`.

### 24.5 Regression coverage to add with the implementation

- First startup without a config → historical defaults (`-32.8908`, `-68.8272`, `750`).
- Existing persisted custom values → preserved.
- Explicit valid-zero coordinates (`0,0,0`) → preserved and still a configured site.
- Settings reflect the effective Go values (UI `serverSettings`).
- Persistence survives a restart (`loadConfigFrom` → `saveConfigTo` → `loadConfigFrom`).
- Astronomical status (RA/DEC/LST) present with a valid site; placeholder when only one
  coordinate is set.

## 25. Source-driven business-rule and regression-equivalence audit

### 25.1 Zero-coordinate target conflation (confirmed historical defect, preserved)

**Source.** `internal/mount/slew.go::SlewToTarget` uses `if ra == 0 && dec == 0 { return
invalidValue("Target not set") }`; `internal/mount/mount.go::disconnect` resets
`targetRa, targetDec = 0, 0`; there is no "target set" flag (`targetRa`/`targetDec` are plain
`float64`, zero-initialised).

**Historical behavior.** `git show 09ca790:internal/mount/slew.go` (pre-v3 CSV) has the identical
`ra == 0 && dec == 0` sentinel. This is a **historical defect**, not an ASTRO01 regression: the
sentinel conflates a valid `(0h, 0°)` target with an absent one, so `SetTargetRA(0)` +
`SetTargetDec(0)` + `SlewToTarget` is rejected as "not set".

**Required semantics (not yet implemented).** ASCOM `SlewToTarget` must slew to any stored valid
target, including RA=0/DEC=0. A separate "target set" flag (or nullable target) is required to
distinguish absent from valid-zero. Do not modify without this decision.

### 25.2 Integrated GOTO duration coverage lost (confirmed gap)

**Historical assertion.** `assert_goto_duration` (removed from `test/proto/conftest.py` in
ASTRO01.7.5.2; last present at `f422538`) did **two** things: (a) celestial arrival
(`assert_angular_close(st["ra"], st["dec"], ra, dec, 0.1)`), and (b) wall-clock duration vs the
mechanical ramp model (`elapsed ∈ [0.5×expected, 1.35×expected + 3s]` with
`expected = goto_time(ra_dist, dec_dist, speed_dps, ramp)` from the **mechanical** `ra_deg`/
`dec_deg` displacement).

**Current equivalent.** `gotoArrival` asserts (a) only (arrival + `slewing` false); the dedicated
`got_time_test.go`/`got_speed_test.go` duration cases are skipped. `assert_goto_duration` is now
referenced **only** by the `collect_ignore`'d deferred `test_got_*.py` (which can no longer run —
the helper is gone). The pure ramp function `goto_time` remains unit-covered by
`test/host/test_slew_duration.py`, but **no active test asserts the integrated wall-clock GOTO
duration**. This is a confirmed coverage gap, not equivalence: the mechanical distance the ramp
model needs is not observable over Alpaca (only celestial RA/DEC are), so the integrated-duration
assertion has no current home.

### 25.3 Reconciliation of the five concrete findings

| # | Finding | Historical source | Current source | Classification | Minimum correction | Status |
|---|---|---|---|---|---|---|
| 1 | Observer-site defaults lost | `main/mount/mount_settings_load.c` (`-32.8908,-68.8272,750`) | `internal/mount/config_file.go` (nil site) | accidental regression | defaults in `loadConfigFrom` missing-file branch | §24 report-only |
| 2 | `SetTracking` non-idempotent | `internal/mount/…::SetTracking` unconditional STOP/START | same | accidental regression (public setter) | state check → no-op when already established | §23 report-only |
| 3 | Zero-coordinate target conflation | `slew.go` `ra==0&&dec==0` (pre-v3) | `internal/mount/slew.go` same | historical defect | "target set" flag | §25.1 report-only |
| 4 | Integrated GOTO duration lost | `conftest.py::assert_goto_duration` | `gotoArrival` (arrival only) | coverage gap | re-home integrated duration (needs mechanical distance) | §25.2 report-only |
| 5 | Exact DEC-limit boundary skipped | `test_got_limits.py::test_goto_to_exact_dec_limit` | `got_limits_test.go` skip | coverage gap | expose limit or separate decision | §22.3/§22.13 |

### 25.4 Business-rule matrix (source-extracted, key rules)

| Identifier | Historical source | Current source | Behavior / difference | Evidence |
|---|---|---|---|---|
| SITE-DEFAULT | `mount_settings_load.c` | `config_file.go` | fallback defaults lost (nil site) | §24 |
| SITE-PARTIAL | `mount_settings_load.c` (per-field overlay) | `config_file.go` (nullable per-field) | per-field preservation preserved; default overlay lost | §24 |
| SITE-CONFIGURED | `mount_settings_load.c` | `site.go::siteConfigured` | requires both lat+lon; elevation optional | §24 |
| TRACK-IDEMPOTENT | historical `TestTrackingOrderIdempotent` | `SetTracking` | setter non-idempotent (STOP-from-REST, START-from-TRACKING) | §23 |
| TRACK-D23/D28 | `motors_tracking_start/stop` | same | START requires REST (BUSY), STOP requires TRACKING (NOT_READY) | §23 |
| TARGET-UNSET | `slew.go` `ra==0&&dec==0` | same | zero sentinel conflates valid (0,0) | §25.1 |
| GOTO-DURATION | `assert_goto_duration` | `gotoArrival` | duration (mechanical ramp) assertion lost | §25.2 |
| GOTO-ARRIVAL | `assert_angular_close` | `assertAngularClose` | preserved (celestial arrival ≤0.1°) | §22.3 |
| GOTO-BOUNDARY | `test_goto_to_exact_dec_limit` | skip | integrated exact-limit positioning lost | §22.3 |
| MOVE-AXIS-COMP | `motors_motion_task` B+M | `move_axis.go` | B+M composition preserved; flag-only test gap closed | §21.5/K.3.109 |
| SLEW-AND-TRACK | `motors_slew_and_track` | `slew.go::SlewTo` | preserved; abort drops resume (`TestGotoStopCancelsTrackingResume`) | §21 |

### 25.5 Findings disposition (confirmed / suspected / missing-evidence)

- **Confirmed defects:** observer-site defaults lost (§24, corrected this round); `SetTracking`
  non-idempotent (§23); zero-coordinate target conflation (§25.1); E532/E533 (D28 consumers);
  E534 (`Slewing`).
- **Confirmed coverage gaps (not defects):** integrated GOTO duration (§25.2); exact DEC-limit
  boundary (§22.3/§22.13).
- **Suspected / missing evidence:** the owner-observed no-movement-during-tracking (§21) — the
  strengthened CDC mechanical-position assertion and the focused Alpaca set are the diagnostic
  instruments; the E535→missing-status hypothesis (§22.13) remains unverified.

## 26. SetTracking idempotence, Alpaca harness, and migration-status corrections

### 26.1 Observer-site defaults — implemented (owner-authorized)

`internal/mount/config_file.go` now seeds the three historical defaults and overlays persisted
fields per-field: `defaultSiteLat=-32.8908`, `defaultSiteLon=-68.8272`,
`defaultSiteElevation=750`. A missing file returns all defaults; a present file applies the
default to each null/omitted coordinate while preserving explicit values (including zero);
out-of-range and malformed configs are still rejected. Reconciled `TestConfigMissingFileDefaults`
and `TestPartialSiteSurvivesReload`; `TestConfigValidZeroCoordinates` and
`TestConfigIncompleteSite` (predicate-level) are unchanged.

### 26.2 SetTracking idempotence — implemented (owner-authorized; see K.3.116)

**Implemented.** `internal/mount/tracking.go` now short-circuits on a fresh session-bound
`loadState` and reconciles an `INVALID_STATE` rejection (re-read the same session; no-op only when
the requested state is now established), per the code-level solution below. Deterministic
regressions live in `internal/mount/tracking_idempotence_test.go`. The key invariants:

- `SetTracking(true)`: after `captureMotionIntent`, `loadState`; if `trackingState(s)` already true →
  return nil. Otherwise issue `TrackingStart(admissionHook)`. If its result is `ResultInvalidState`
  (the firmware `BUSY`/`NOT_READY` class), re-`loadState`: if `trackingState(s)` is now true (a
  concurrent enable already won) → return nil; otherwise propagate the error.
- `SetTracking(false)`: `loadState`; if `!trackingState(s)` → return nil. Otherwise
  `beginInvalidation` + `TrackingStop`; if its result is `ResultInvalidState`, re-`loadState`: if
  `!trackingState(s)` → return nil; otherwise propagate.

**Why no mutex is needed.** The firmware's strict D28 admission is the serializer: the second
concurrent `TRACKING_START` is rejected `BUSY`, and the re-read distinguishes that benign
"already tracking" outcome from a genuinely busy finite op (a finite op leaves `trackingState`
false, so the error is propagated). The fresh read handles the sequential case; the
result-interpretation handles the concurrent case. No epoch change (enabling must not invalidate a
concurrent compatible MoveAxis), no per-session mutex, no firmware change.

**Deterministic regressions (prepared, not run).** Using the `scriptedPort` seam
(`internal/mount/abort_slew_test.go`): (a) `SetTracking(false)` on a REST mount issues no
`TRACKING_STOP`; (b) `SetTracking(true)` on a maintained-tracking mount issues no
`TRACKING_START`; (c) two concurrent `SetTracking(true)` on a REST mount yield exactly one
`TRACKING_START` and both return nil; (d) `SetTracking(false)` concurrent with `Stop` preserves
STOP precedence; (e) a manual-only TRACKING session is distinguished from maintained tracking;
(f) a session replacement does not leak the transition. These cover the review's cases and stay
red until the correction is applied. The correction remains **deferred pending review**.

### 26.3 Alpaca harness safety (inspection)

`newTestClient` (`test/alpaca/setup_test.go`) issues `tracking=false` **before** registering its
cleanup, so the cleanup is registered after the first setter call — if that call fails the
`t.Fatalf` in `putOK` aborts before cleanup, but the prior test's cleanup already returned the
mount to a known state. The cleanup itself uses `c.put(...)` (response **ignored**) for
`abortslew`, `tracking=false`, `unpark` — three fire-and-forget calls whose failures are not
propagated, and the `unpark` is **unconditional** (rejected from REST by D28, silently ignored).
Required bounded corrections (pending §26.2 idempotence, since the `tracking=false` cleanup path
depends on it): (a) register the cleanup **before** the first movement-capable setter (mirroring
`registerMotionCleanup`); (b) read the state in the cleanup and issue `tracking=false` and
`unpark` only when tracking/parked is actually active, and propagate a failed final-state return
(no silent `c.put`); (c) verify the final safe state (`slewing` false, tracking off, not parked,
at a finite position). No automatic recovery, no HOME redefinition, no limit change, and no
external STOP as a workaround for the Tracking setter regression.

### 26.4 Migration status — corrected

The functional integration test migration is **not complete**. §22.13/§25.5 remain the
consolidated outstanding-work list: the confirmed defects (E532/E533/E534, zero-coordinate
target) and coverage gaps (integrated GOTO duration, exact DEC-limit boundary, runtime-limit
bridge exposure, real-UI E2E) are open. Claims of "completed migration" are withdrawn.

## 27. Observer-settings persistence runtime regression (resolved)

### 27.1 Owner report → resolution

Custom observer settings did not survive restart (stale embedded frontend; §27.2). After the owner
regenerated `frontend/dist` and rebuilt, settings changes create `config.json`, custom values
persist, and values are recovered after restart — the regression is **owner-validated resolved**
(K.3.122). `TestEmbeddedFrontendIsCurrent` remains the build-deployment guard; the automated
application-level UI integration and failed-save visibility remain separate outstanding items.

### 27.2 Root cause (source-confirmed)

`main.go` embeds the built frontend (`//go:embed all:frontend/dist`), but
`frontend/dist/index.html` is **stale**: it contains the pre-E535 `parseFloat(d.elev)` and none of
the extracted `AppLogic` module. The running application therefore embeds the buggy
`parseLocation` (reads `d.elev`, never populated by the form → `NaN` → `null`), so
`updateSettings()` returns early and **never invokes `SetLocation`**, so `config.json` is never
written. The Go save/load path (`SetLocation` → `SetSite` → `saveConfigTo`/`loadConfigFrom` →
`Init`) is correct in source and has no equality/dirty-skip; both use the same `configPath()`
(`os.UserConfigDir()/mount_panel/config.json`). The fix is a rebuild (`cd frontend && npm run
build`), which this increment does not execute.

### 27.3 Secondary defect — silent failure

`frontend/src/app.js::run()` ends in `.catch(() => {})`, so a rejected `SetLocation` (or any
operation) is silently discarded. A failed save is therefore invisible. Distinct from §27.2;
recorded, not fixed (production change not authorized here).

### 27.4 Path trace (source-verified)

`updateSettings()` → `locationDraft()`/`parseLocation(d.elevation)` → `app().SetLocation(lat,
lon, elev)` → `App.SetLocation` (`internal/ui/app.go`) → `mount.SetSite` (`site.go`) →
`updateConfig` → `saveConfigTo` (atomic JSON) + in-memory publish → `fetchStatus` →
`Status().Settings` (`status.go`) → `serverSettings`/`settingsDraft`. `configPath()` is stable
across executions and identical for load (`Init`) and save (`updateConfig`); no equality/dirty
check and no subsequent operation overwrites the persisted site.

### 27.5 Regression coverage

- **Build-deployment (added, executable):** `main_test.go::TestEmbeddedFrontendIsCurrent` reads the
  embedded `frontend/dist/index.html` and fails while it is stale (contains `parseFloat(d.elev)`,
  missing `parseFloat(d.elevation)` and `AppLogic`). It goes green after `npm run build`.
- Go-level (added): `TestPersistenceSurvivesRestart` (`config_file_test.go`) exercises first-start
  defaults → `SetSite` custom → reload recovery over the production load/save path with isolated
  `t.TempDir()` storage.
- Application-level (deferred): the full UI → Wails → restart → UI cycle, plus "a failed save is
  visible", requires the real browser integration (deferred) and the §27.3 error-surfacing fix.

### 27.6 Owner execution evidence

The owner executed the new regressions:

- **SetTracking idempotence: 10 passed, 0 failed** — the sequential scenarios are green; the
  outstanding deterministic concurrency interleavings are preserved and not covered by these 10.
- **Go unit + race: all 16 test-bearing packages passed, no data races.**
- **`TestEmbeddedFrontendIsCurrent` failed** — "embedded frontend is stale: still reads the
  pre-E535 `parseFloat(d.elev)`. This is the expected red signal: the embedded
  `frontend/dist/index.html` still contains the obsolete parser, consistent with the missing
  `config.json`. The guard is preserved unchanged; application persistence remains **pending
  owner validation** after `npm run build` + rebuild (the guard passing is necessary, not
  sufficient).

### 27.7 Owner validation checkpoint — resolved

The owner regenerated the assets, rebuilt, and confirmed the full cycle: `TestEmbeddedFrontendIsCurrent`
now **passes**, `go test -count=1 ./...` passes all 17 packages, and `go test -race` passes all 16
with no races. Combined with the confirmed application behavior (config.json created, custom values
persist, values recovered after restart), the observer persistence regression is **resolved**.
Automated application-level UI coverage and failed-save visibility remain separate outstanding
items.

## 28. Selective coordination redesign — single centralized operation lock (proposal, not implemented)

Owner direction: Go is the sole controller of the MOUNT firmware; all protocol transactions are
sequential and serializable; prefer one centralized lock per mount over the current A3 epoch/
admission machinery. This section reopens ASTRO01.7.5.4 for architectural review and proposes a
source-level transformation, **not** an implementation (pending independent review).

### 28.1 Current A3 coordination mechanisms (source-verified)

- `internal/mount/mount.go` — `intentEpoch` (`atomic.Uint64`), `stopPendingCount` (`int`, guarded by
  `mu`), `mu` (`sync.RWMutex`), `configMu` (`sync.Mutex`), `authID[2]`.
- `internal/mount/motion_intent.go` — `captureMotionIntent` (captures `{client, epoch}` + gates on
  `stopPendingCount`), `admissionHook` (session + `intentEpoch` + `stopPending` under `reqMu`),
  `motionHooks`, `beginInvalidation`, `beginStop`, `finishStop`, `errIntentInvalidated`, and the
  authorization publication `storeAuth`/`clearAuth`/`applyRenewalOutcome`/`currentAuthIDs`.
- `internal/proto/csv.go` — `reqMu` (transport write/response serialization).
- `internal/mount/renewal.go` — the single renewal worker (D24 renewable authorization).

### 28.2 Why the epoch/admission exists

Operations are not fully serialized: `captureMotionIntent` runs **outside** `reqMu`, then the command
is emitted **under** `reqMu`; the epoch + `admissionHook` bridge that gap so a concurrent invalidator
(STOP/disable/park/reset) vetoes a stale in-flight command at transport admission.

### 28.3 Proposed design — one `opMu`

One `opMu sync.Mutex` per mount. Every motion/state operation (`MoveAxis`, `MoveAxisSpeed`,
`SlewTo`, `SlewToTarget`, `SetTracking`, `SetTrackingRate`, `Stop`, `AbortSlew`, `Park`, `Unpark`,
`FindHome`, `Reset`, `PulseGuide`, `MoveAxisBy`) acquires `opMu` for the **command round-trip**
(intent capture → write → response → outcome publication) and releases before returning. Physical
movement completion is **never** awaited under `opMu` (movement is asynchronous; the gateway polls
`STATE`). `opMu` serializes operations, so the "capture outside → admit inside" window disappears.

### 28.4 Removed vs retained

**Removed (redundant under `opMu`):** `intentEpoch`, `stopPendingCount`, `beginInvalidation`,
`beginStop`, `finishStop`, `admissionHook`, `motionHooks`, `errIntentInvalidated`, and the
`captureMotionIntent` epoch/stop-pending gate (reduced to a client capture under `opMu`).

**Retained (indispensable):** `reqMu` (transport framing/serialization), `mu` (mount state),
session identity (`m.conn == c` for disconnect/reconnect isolation), the authorization publication
`storeAuth`/`clearAuth`/`applyRenewalOutcome` (session-bound), the renewal worker (D24), and
`configMu` (config persistence).

### 28.5 Lock ownership and durations

- `opMu` — held from intent capture through command response + outcome publication (~ms over USB);
  never held while polling movement.
- Lock order `opMu → reqMu → mu` for operations; `mu → reqMu` for the renewal worker (which never
  takes `opMu`) — no cycle.

### 28.9 Corrected lock-order analysis (nesting vs sequential, source-verified)

The actual acquisition graph is **nested `reqMu → mu`** only:

- `proto.CSVClient.roundTrip` holds `reqMu` across id allocation, framing, write, wait and response
  routing (`internal/proto/csv.go:208-209`); the `admit` hook (before write) and the `onResponse`
  hook (after response, before release) run **under `reqMu`** and acquire `mu` (`stopPending` takes
  `mu.RLock`; `storeAuth`/`clearAuth`/`applyRenewalOutcome` take `mu.Lock`). So `reqMu → mu` is
  nested.
- **No path nests `mu → reqMu`**: `captureMotionIntent`, `currentAuthIDs`, `current`, `stopPending`
  all acquire `mu` and release it (defer/return) **before** the command's `roundTrip`; `disconnect`
  calls `c.Close()` before taking `mu`; the renewal worker reads `mu`-guarded state and releases it
  before `MoveAxisRenew` (which takes `reqMu`). `mu` is therefore always released before `reqMu`.

With `opMu`, operations nest `opMu → reqMu → mu`; the renewal worker still acquires `mu` (released)
then `reqMu` (sequential). There is **no cycle** because the only `mu→reqMu` edge is a released
`mu` (sequential), not a held `mu`. The earlier "no cycle" claim is now stated as: *no held `mu`
ever acquires `reqMu`* — the cycle would require a path that holds `mu` across a `roundTrip`, which
does not exist.

### 28.10 `reqMu` vs `opMu` — consolidation

`reqMu` has two responsibilities that are currently conflated: (a) coordination (serializing whole
transactions) and (b) transport integrity (id allocation `NextID`, the `pending` response-routing
map, framing). Because the mount is the **sole** transport consumer and `opMu` serializes whole
operations, responsibility (a) is redundant. Responsibility (b) is transport-internal, not
coordination.

Recommended: `opMu` is the single mount-level coordination lock; `reqMu` is **demoted to (b)** (or
removed entirely, with the transport documented as "not thread-safe — the mount serializes via
`opMu`"). Do not keep a second coordination lock merely because `reqMu` exists.

### 28.11 Complete command-path inventory

| Path | Acquires `opMu` | Justification |
|---|---|---|
| `MoveAxis`, `MoveAxisSpeed`, `SlewTo`, `SlewToTarget`, `MoveAxisBy`, `PulseGuide`, `FindHome` | yes | motion/state mutation, serialized |
| `Stop`, `AbortSlew` | yes | invalidator, serialized (see §28.12) |
| `SetTracking`, `SetTrackingRate` | yes | state mutation |
| `Park`, `Unpark`, `Reset` | yes | state mutation |
| `SetHome` (SET_HOME) | yes | reference mutation |
| `ConfigLimits` (CONFIG_LIMITS) | yes | limits mutation |
| `MoveAxisRenew` (renewal worker) | no | background cadence; the transport serializes it with other commands |
| `State`/`ConfigGet` reads, `Caps` | no | read-only, served from the PERF01 cache |
| `Connect`/`Disconnect`/HANDSHAKE | yes | session replacement is a whole-operation boundary |

Nested public calls must not re-acquire `opMu` (a non-reentrant `sync.Mutex` deadlocks): `AbortSlew`
internally issues `Stop`/`MoveAxis`/`TrackingStart` — with `opMu`, those internal calls become
private `…Locked` variants that assume the caller holds `opMu`. The ownership boundary is "one
public entry point acquires `opMu` once, its internals use `…Locked`".

### 28.12 STOP and renewal timing

STOP during physical motion is a single serial command: the movement is autonomous, so the gateway
need only enqueue `Stop` on `opMu`; no priority/queue/epoch is required. STOP during compound
command preparation is serialized by `opMu` (the compound holds `opMu`, so STOP waits); STOP during
a blocked transport transaction waits for `roundTrip` (bounded by the transport read timeout).
Renewal: the worker re-anchors to `now+cadence` after completion (`renewal.go`), so a brief `opMu`
wait does not burst; the 250 ms firmware expiry is ≫ the ~ms `opMu` hold, so sequential
serialization is sufficient — no priority needed.

### 28.13 Simplified code (pseudocode, grounded in current source)

```go
// SetTracking — the disable/enable short-circuit and INVALID_STATE reconciliation remain, but the
// epoch/admission machinery disappears; opMu serializes the whole operation.
func (m *Mount) SetTracking(enabled bool) error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    c := m.conn; if c == nil { return errNotConnected }
    s, _ := m.loadState(c)                       // session-bound
    if !enabled {
        if s.State=="ready"||s.State=="parked"||(s.State=="tracking"&&!s.TrackingMaintained) { return nil }
        _, err := c.TrackingStopLocked(hooks{onResponse: m.clearAuth})  // no Admit hook
        if isInvalidState(err) { if s2,_:=m.loadState(c); s2.State=="ready"||s2.State=="parked" { return nil } }
        return err
    }
    if trackingState(s) { return nil }
    _, err := c.TrackingStartLocked(rate,0,max, hooks{})              // no Admit hook
    if isInvalidState(err) { if s2,_:=m.loadState(c); trackingState(s2) { return nil } }
    return err
}

// SlewTo — the plan/close/slew steps are all under opMu; no epoch, no admission hook.
func (m *Mount) SlewTo(ra, dec float64, speed int) error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    // site/time capture, reachability, closeContinuousForFinite, SlewToLocked / SlewAndTrackLocked
}

// Stop — beginStop/stopPendingCount disappear; opMu serializes with concurrent motion.
func (m *Mount) Stop() error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    c := m.conn; if c == nil { return errNotConnected }
    _, err := c.StopLocked(hooks{onResponse: m.clearAuth})
    return err
}

// Renewal worker — unchanged in structure; it does not take opMu (its MoveAxisRenew is serialized
// by the transport), but its Admit hook collapses to a plain session check (no epoch).
// Connection replacement — Disconnect/Connect take opMu, swap m.conn, stop the worker; the
// session identity check (m.conn == c) remains for the authorization publication.
```

**Disappears:** `intentEpoch`, `stopPendingCount`, `beginInvalidation`, `beginStop`, `finishStop`,
`admissionHook`, `motionHooks`, `errIntentInvalidated`, and the `captureMotionIntent`
epoch/stop-pending gate. **Remains ordered:** the `onResponse` authorization publication still runs
under the transport's serialized boundary and is bound to `m.conn == c`.

### 28.6 Files/functions to change

- `motion_intent.go` — delete `intentEpoch`/`stopPendingCount`/`beginInvalidation`/`beginStop`/
  `finishStop`/`admissionHook`/`motionHooks`/`errIntentInvalidated`; keep the authorization
  publication; reduce `captureMotionIntent` to a client capture under `opMu`.
- `mount.go` — drop `intentEpoch`/`stopPendingCount`; add `opMu`.
- `tracking.go`, `slew.go`, `move_axis.go`, `stop.go`, `park.go`, `reset.go`, `abort_slew.go`,
  `guide.go`, `move_relative.go` — acquire `opMu`; remove `admissionHook`/`motionHooks`.
- `renewal.go` — unchanged.

### 28.7 Tests

Retained: the deterministic regressions (tracking idempotence, motion intent, abort slew,
config/persistence, geometry). Re-expressed: epoch/admission-specific tests become opMu-serialization
tests. Additional (strictly required): concurrent-identical-operation tests (two `MoveAxis`, two
`SetTracking`) asserting serialization and no interleaved wire writes.

### 28.8 Comparison with the historical C implementation

The historical firmware is single-threaded (one motion task + one serial command loop), so its
coordination is a single serial admission — analogous to `opMu`. The A3 epoch/admission was a
gateway-side complication for concurrent Go handlers; `opMu` restores that direct serialization
while preserving session isolation (identity checks) and renewable authorization (the worker).

### 28.14 Final consolidated design (supersedes §28.10/§28.11 contradictions)

**One coordination authority.** A single `opMu sync.Mutex` per mount. **Every firmware round-trip
acquires `opMu`** — motion, state mutation, `SetHome`/`ConfigLimits`, `Connect`/`Disconnect`/
`HANDSHAKE`, and the renewal worker's `MoveAxisRenew`. Cache-**hit** reads take no lock; a cache
**miss** (a refresh that communicates) acquires `opMu` for the `c.State()`/`c.ConfigGet()` call
(the PERF01 `statecache` singleflight already coalesces concurrent refreshes). There is no other
coordination boundary.

**Transport vs operation.** `reqMu` is demoted to a pure transport data-integrity lock — id
allocation (`NextID`), the `pending` response-routing map, and framing — not a coordination lock.
With `opMu` serializing all firmware access, `reqMu`'s coordination role is gone; if the transport
is documented as "single-threaded under `opMu`", `reqMu` may be removed. It is never a second
coordination authority.

**Layer responsibilities.** Go owns astronomy, public API semantics, high-level compound operations,
sequential command coordination, and translation of firmware results — **not** the mechanical
admission matrix. A firmware rejection is a valid business outcome returned as an error (e.g.
PulseGuide during GOTO is returned, never deferred/retried/requeued). No Go-side re-implementation
of D23/D28.

**Reconciliation removed.** Under `opMu` there is no "state read → command" interleaving window, so
the SetTracking `INVALID_STATE` reconciliation is **deleted**. The idempotence short-circuit remains
(`false` no-ops at REST/PARKED/manual-only; `true` no-ops on maintained tracking); a disable during a
finite slew is a firmware NOT_READY rejection **returned as an error** (pending SlewAndTrack
continuation is not silently satisfied). State-acquisition errors are returned, not reinterpreted.

**Timing.** `DefaultTimeout = 5 s` bounds a round-trip; in normal operation a round-trip is ~ms, so
`opMu` is held ~ms ≪ the 250 ms authorization lifetime and the 100 ms renewal cadence — renewal is
not meaningfully delayed. A hung firmware blocks `opMu` up to `DefaultTimeout`, but that is a
transport/firmware failure (the authorization would expire regardless), not a coordination concern.
No priority/queue/scheduler is needed.

**Final code (pseudocode).**

```go
func (m *Mount) SetTracking(enabled bool) error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    c := m.conn; if c == nil { return errNotConnected }
    s, err := m.loadState(c); if err != nil { return err }
    if !enabled {
        if s.State=="ready"||s.State=="parked"||(s.State=="tracking"&&!s.TrackingMaintained) { return nil }
        if _, err := c.TrackingStop(hooks{onResponse: m.clearAuth}); err != nil { m.onSessionError(c, err); return err }
        m.invalidateState(c); return nil
    }
    if trackingState(s) { return nil }
    if _, err := c.TrackingStart(rate, 0, max, hooks{}); err != nil { m.onSessionError(c, err); return err }
    m.invalidateState(c); return nil
}

func (m *Mount) SlewTo(ra, dec float64, speed int) error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    // capture site/time, plan, closeContinuousForFinite, then SlewTo/SlewAndTrack — all under opMu.
}

func (m *Mount) Stop() error {
    m.opMu.Lock(); defer m.opMu.Unlock()
    c := m.conn; if c == nil { return errNotConnected }
    if _, err := c.Stop(hooks{onResponse: m.clearAuth}); err != nil { m.onSessionError(c, err); return err }
    m.invalidateState(c); return nil
}

// Renewal worker: acquires opMu for each MoveAxisRenew round-trip (no epoch/admission hook).
// Connection replacement: Disconnect/Connect take opMu, swap m.conn, stop the worker; the
// session identity check (m.conn == c) remains for authorization publication.
```

**Removed A3 mechanisms:** `intentEpoch`, `stopPendingCount`, `beginInvalidation`, `beginStop`,
`finishStop`, `admissionHook`, `motionHooks`, `errIntentInvalidated`, `reconcileTrackingEnable`,
`reconcileTrackingDisable`, and the `captureMotionIntent` epoch/stop-pending gate. **Remain:** the
idempotence short-circuit, session identity (`m.conn == c`), the session-bound authorization
publication (`storeAuth`/`clearAuth`/`applyRenewalOutcome`), and the D24 renewal worker.

## Verification statement

This document records the integrated validation analysis and the **in-progress** functional
integration test migration (not complete; see §22.13/§25.5/§26.4). The shared finite-motion
transition helper was extracted in
`internal/mount/slew.go` and `SlewTo` refactored to use it (behaviour-preserving); the
`MoveAxisBy` and `FindHome` consumer fixes remain **not applied** (blocked by the auto-mode
classifier). The Alpaca MoveAxis tests were corrected to the v3 observation model with the
REST/tracking distinction, the PulseGuide tracking prerequisite was restored, the restorable
skips were restored, the remaining skips were re-classified to their correct ownership, and the
limits contract was corrected (CONFIG_LIMITS is retained). The production changes are the
authorized behaviour-preserving frontend extraction (`frontend/src/app-logic.js`; `app.js`
delegates to it) enabling the `node:test` suite, the authorized one-line E535 correction
(`parseLocation` reads the canonical `elevation` field), and the authorized observer-site
defaults restoration (§26.1). No test, build, script, Git, SQL, flash, database or hardware
operation was performed by the assistant; nothing is reported as passed by the assistant. D01–D37,
REF02, AST-000, SAFE-002, PROTO01, PERF01, the A3 architecture, and E484/E486/E487/E530/E531 are
preserved; E532 and E533 are confirmed findings (consumer D28 defects), **E534 is a confirmed
finding** (the public `Slewing` property does not reflect MoveAxis) requiring separate production
correction, and **E535 is corrected and owner-validated** (`npm test` → 27/27 passed). The
observer-site defaults are restored (§26.1); `SetTracking` idempotence (§26.2), zero-coordinate
target conflation (§25.1), integrated GOTO duration (§25.2) and exact DEC-limit boundary
(§22.3) remain open. The missing astronomical status is now covered by the restored site default,
not an unconfigured site; the joystick/HOME failures remain an unexplained runtime report. The
consolidated outstanding-work list is §22.13. ASTRO01.7.5.5 remains **open** pending owner
execution and independent review; ASTRO01.7.6 is not begun.
