# ASTRO01.7.5.5 — Integrated gateway↔firmware validation (analysis)

**Status:** investigation and validation planning only. No production or test code has been
modified, and no test, build, script, Git, SQL, flash, database or hardware operation has
been performed. The firmware is frozen; the gateway is at the ASTRO01.7.5.4 validated Go
checkpoint (K.3.84). This document plans the integrated validation; it does **not**
authorise execution.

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

## 4. Protocol validation matrix (the 17 commands)

"Existing" = already unit/literal-wire or firmware-CDC covered. "Integrated" = what 7.5.5
must add at the CDC/gateway level. All rows require a live mount and a firmware built for
the applicable profile; the HOME-preservation rules of CLAUDE.md apply throughout.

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
| I-PARK | PARK | firmware CDC (`test_prk.py`) | gateway `Park`/`Unpark` + epoch invalidation + authorization clearing |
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
| S-IDREUSE | transaction id reuse across sessions | CDC | new session ids never collide with the old ring |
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
- Session-replacement boundaries clear the ring (DTR) and the gateway's store, so ids are
  not reused across sessions.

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

Use the existing `events` SQLite log (which timestamps every `MOVE_AXIS_RENEW`) and the
firmware STATE `move_axis_*_active` flags — no permanent diagnostic infrastructure.

1. **Renewal cadence** — measure `MOVE_AXIS_RENEW` inter-arrival from the event log under
   concurrent Alpaca/UI polling and motion; report the observed distribution, not a claim.
2. **Authorization lifetime** — with the gateway renewing, confirm no spurious expiration;
   after renewals cease, observe the manual-component removal and confirm it falls within
   the firmware's deadline + coordinator-poll window.
3. **Margin** — confirm the observed worst-case renewal latency stays below the firmware
   lifetime; if not, surface the numbers (do **not** change D24 parameters — 250 ms / 100 ms
   are fixed).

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
| E484 (renewal scheduling) | functional renewal validated integrated | timing margin under load = bench/physical |
| E486 (integrated replay) | closable on integrated replay evidence | — |
| E487 (session replacement) | closable on integrated session evidence | — |
| E530 (obsolete-intent window) | closable on integrated concurrency evidence | — |
| E531 (documentation) | already corrected | — |

Do not close any deferred finding merely because the Go regression suite passes; do not
reopen closed firmware defects without new concrete evidence.

**Not in 7.5.5 (preserved):** astronomical activation (7.5.6), obsolete C astronomy removal
(7.5.7), equivalence/safety (1.8), REF02 integral physical validation, MA04 drift, MA05
mechanical-under-load, the experimental `max_continuous_dps` and 250 ms/100 ms timing as
*demonstrated* guarantees.

**Unresolved decisions requiring owner approval:**

1. Authorise the single gateway CDC integration test addition (build tag `integration`),
   or accept validation solely through the existing firmware CDC + gateway Alpaca suites.
2. Confirm the timing-measurement methodology (events-log cadence + STATE expiration) as the
   acceptance gate for E484's functional renewal, with the timing *margin* deferred to bench.
3. Confirm the profile reduction (communication/session/renewal/replay scenarios
   profile-independent and validated once; mechanical scenarios per profile).

---

## Verification statement

This document is investigation and validation planning only. No production or test source
was modified, and no test, build, script, Git, SQL, flash, database or hardware operation
was performed. D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, the A3 architecture, and
E484/E486/E487/E530/E531 are preserved; no finding identifier was added or removed.
ASTRO01.7.5.5 remains **open** pending independent review and explicit execution or
implementation authorization; ASTRO01.7.6 is not begun.
