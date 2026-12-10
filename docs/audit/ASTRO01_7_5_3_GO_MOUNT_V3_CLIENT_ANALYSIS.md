# ASTRO01.7.5.3 — Go MOUNT v3 protocol client analysis (revised)

**Status:** **consolidated and superseded.** ASTRO01.7.5.3 is complete as an owner-validated Go
development checkpoint (see `docs/audit/ASTRO01_AUDIT.md` K.3.71). The complete analysis, decisions,
corrections, coverage mapping and validation results are consolidated into `docs/audit/ASTRO01_AUDIT.md`
(Part I for the normative MOUNT v3 contract; K.3.17–K.3.71 for the trace). This temporary document
may be removed; no decision, finding, correction or owner approval is lost. The next increment is
ASTRO01.7.5.4 (session lifecycle, authorization renewal and reconciliation) — not begun here.

**Repositories:** `~/Dev/mount_firmware` (C, validated baseline — read-only here) and
`~/Dev/mount_panel` (Go, the migration target).

**Parent documents:** `docs/audit/ASTRO01_AUDIT.md` Part I (the approved MOUNT v3 contract, D27–D37),
`docs/audit/ASTRO01_AUDIT.md` K.3.20–K.3.58 (the 7.5.2 firmware trace), `docs/PRODUCT_AND_ARCHITECTURE.md`,
`docs/specifications/PROTO01_COMMON.md`, and the mount_panel `CLAUDE.md` / `docs/audit/PERF01_DESIGN.md`.

This document prepares the migration of the mount_panel **protocol client** from MOUNT v2
(`PROTO_VERSION = 2`, command ids 0–20) to MOUNT v3 (`PROTO_VERSION = 3`, command ids 0–17).
It reuses the existing shared transport, transaction handling, parsing, serialization and
error-handling infrastructure; it does **not** introduce a parallel client or a dual-protocol
compatibility layer.

**Normative documentation.** The MOUNT v3 contract is now the synchronized specification
`mount_firmware/docs/specifications/PROTO01_SPECIFICATION.md` (byte-for-byte mirrored at
`mount_panel/docs/reference/proto01/mount/PROTO01_SPECIFICATION.md`), transcribed from the
audit Part I and the committed firmware `main/proto/*`. See §1.5.

---

## 1. Actual source inventory

### 1.1 Reusable, device-agnostic infrastructure — `internal/proto` (unchanged)

These files implement `PROTO01_COMMON.md` and know nothing about the mount contract. They are
**reused unchanged** and must not regress:

| File | Role |
|---|---|
| `csv.go` | `CSVClient`: LF framing, `(cmd,id)` correlation, one outstanding request (`reqMu` across id-alloc → write → wait), monotonic id allocation (`NextID`, E214), non-blocking duplicate discard (E159), distinct transport errors — no fabricated device response (E160), checked short write (E161), cancellation, `DefaultTimeout`. |
| `csvfield.go` | `StrictUint`/`StrictInt`/`StrictFloat`, `DecodeText`/`EncodeText`, `MaxNumField = 24`, the strict percent-encoding set. |
| `parse.go` | `ParseState` (U32/U64/I64/I32/U8/Float/Bool/Enum/Text/RangeU32/Decimals), the first-error accumulator. |
| `detect.go`, `ports.go`, `port.go` | CDC port enumeration, atomic claim, serialized detection, handshake timeout, `OpenPort`. |
| `bootid.go` | decimal `boot_id` → legacy hex (`BootIDHex`). |

Confirmed from source: E159, E160, E161, E163 are already implemented in the current tree; the
migration preserves them, it does not re-fix them.

### 1.2 The MOUNT v2 client — `internal/mountproto` (rewrite target)

| File | v2 content | v3 disposition |
|---|---|---|
| `cmd.go` | 21 command ids, `ProtoVersion = 2`, 24 result codes, `resultNames`, enum maps, `responseArity`. | **Rewrite** — 18 ids, `ProtoVersion = 3`, 9 result codes, `state/geometry/termination/axis` maps, new arity. |
| `client.go` | `Client`, `HandshakeIdentity`, `handshake()`, `Identity()`, `request()`. | **Adapt** — handshake `proto` 2→3; `request()` returns the response id for MOVE_AXIS. |
| `messages.go` | `Error`, `errorForResult`, `invalidRequest`, `ProtocolError`. | **Adapt** — `resultNames` replaced; add `outOfRange` (see §4.5). |
| `parse.go` | `parseState`, `microsteps`/`supportedMicrosteps`, `rangeF`/`rangeHalfOpen`/`nonNegative`/`positive`/`utc`, request formatters. | **Prune** — drop `microsteps`/`utc`/`rangeHalfOpen`/`i32s`; keep grammar wrappers and formatters. |
| `capabilities.go` | `CapabilitiesResponse`, `MountCaps`, `CapsFlags`, `SlewRamp`, `LimitsDeg`, `Capabilities()`. | **Rewrite** — 15-field `CapsResponse`. |
| `state.go` | `StateResponse` (27 fields), `State()`. | **Rewrite** — 18-field `StateResponse`. |
| `config.go` | `ConfigResponse`, `ConfigRequest`, `ConfigGet`, `ConfigSet` (site/guide/UTC RMW). | **Rewrite** — `ConfigGet()` + `ConfigLimits()`. |
| `control.go` | `ControlRequest`, `Control`. | **Rewrite** — `TrackingStart/Update/Stop`, `MoveAxis`, `MoveAxisRenew`. |
| `action.go` | `ActionRequest`, `Action` (stop/goto/guide/home/park/unpark/sync/reset/move/limits). | **Rewrite** — `SlewTo`, `SlewAndTrack`, `PulseGuide`, `Stop`, `SetHome`, `Park`, `Unpark`, `Reset`. |
| `query.go` | `DestinationSideOfPier` via QUERY_SIDE. | **Remove** — computed in Go (D07/J.5). |
| `audit.go` | `commandFamily`, `commandDetails`, `recordResponse`, `responseDetails`, `marshalCaps`. | **Adapt** — new families and typed detail payloads. |
| `detect.go` | `Detect()` wrapping `proto.Detect`. | **Unchanged** (handshake proto 3 via `client.go`). |

### 1.3 Direct consumers of the MOUNT client

- `internal/mount/*.go` — the model (§3.1).
- `internal/mountaplaca/*.go` — Alpaca translation, incl. `errors.go` result mapping (§3.2).
- `internal/events/details.go` + the mount detail columns in `schema.go`/`writer.go` — the
  mount-specific audit payload (§3.4).
- `internal/ui` → `mount` only (no direct mountproto dependency).

### 1.4 Existing tests / mocks / fixtures

- `internal/mountproto/{csv_test,parse_test,query_test,concurrent_test,audit_test}.go` — the
  `scriptedPort` and `requestPort` fakes; `newClient(t, ...)` seeds the handshake. Reused.
- `internal/proto/{csv_test,csvfield_test,parse_test}.go` — shared transport grammar. Reused.
- `internal/mount/{geometry_test,geometry_plan_test,tracking_guide_test,horizontal_test}.go` —
  the ASTRO01.6 Go astronomy, tested independently of mountproto; still valid after the migration.
- `internal/mount/{cache_test,session_test,state_test,history_test}.go` and
  `internal/mountaplaca/*_test.go` — consumer tests; the v2 `StateResponse`/config-shaped
  fixtures are updated to v3 (see §7).
- `test/alpaca/*` — integration (build tag `integration`, real hardware); out of scope.

### 1.5 Normative documentation (now synchronized)

The MOUNT v3 wire contract is authoritative in `docs/audit/ASTRO01_AUDIT.md` Part I, cross-verified
against the committed firmware `main/proto/*`. The device specification
`mount_firmware/docs/specifications/PROTO01_SPECIFICATION.md` has been **rewritten to MOUNT v3** (proto `3`,
18 commands, 15-field CAPS, 18-field STATE, 5-field CONFIG_GET, result codes 0/1/2/3/4/10/11/12/13)
and byte-for-byte mirrored at `mount_panel/docs/reference/proto01/mount/PROTO01_SPECIFICATION.md`,
with the reference manifest (`mount_panel/docs/reference/proto01/README.md`) updated (proto `3`,
SHA-256, re-sync note). `PROTO01_COMMON.md` and the accessory contracts are unchanged.

---

## 2. MOUNT v2 → MOUNT v3 contract mapping

### 2.1 Command id and arity table

Normative source: audit §I.2; verified against `main/proto/proto_csv.h`, `proto_dispatch.c` and
the handler files. Request arity is the field count **after** `cmd,id`; success arity is the field
count **after** `cmd,id,result`.

| # | Command | Request args | Success args | Cached | Admission |
|---|---|---|---|---|---|
| 0 | HANDSHAKE | `client_proto` (u32) | `proto, device_type, device_id, firmware_version, boot_id` (5) | — | — |
| 1 | CAPS | — | 15 (§2.2) | — | — |
| 2 | STATE | — | 18 (§2.3) | — | — |
| 3 | CONFIG_GET | — | `config_rev, ra_min, ra_max, dec_min, dec_max` (5) | — | — |
| 4 | CONFIG_LIMITS | `ra_min, ra_max, dec_min, dec_max` (4 float) | `config_rev` (1) | ✔ | REST (§C.6) |
| 5 | SLEW_TO | `ra_deg, dec_deg` (2 float) | — | ✔ | REST, valid ref |
| 6 | TRACKING_START | `ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps` (3 float) | — | ✔ | — |
| 7 | TRACKING_UPDATE | `ra_velocity_dps, dec_velocity_dps` (2 float) | — | ✔ | TRACKING |
| 8 | TRACKING_STOP | — | — | ✔ | TRACKING |
| 9 | SLEW_AND_TRACK | `ra_deg, dec_deg, ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps` (5 float) | — | ✔ | REST |
| 10 | MOVE_AXIS | `axis, velocity_dps` (u32 + float) | — | ✔ | REST or TRACKING |
| 11 | MOVE_AXIS_RENEW | `ra_authorization_id, dec_authorization_id` (2 u32) | `ra_outcome, dec_outcome` (2) | ✔ | — |
| 12 | PULSE_GUIDE | `axis, velocity_dps, duration_ms` (u32 + float + u32) | — | ✔ | TRACKING; dur 1..30000 |
| 13 | STOP | — | — | ✔ | — |
| 14 | SET_HOME | — | — | ✔ | REST (§C.6) |
| 15 | PARK | — | — | ✔ | — |
| 16 | UNPARK | — | — | ✔ | PARKED |
| 17 | RESET | — | — | ✔ | — |

Every failure responds `<cmd>,<id>,<result>` with no success fields (HANDSHAKE `result=3` adds
`proto`). All 14 non-read commands are cacheable write commands (audit §7/E486).

### 2.2 CAPS — 15 fields (audit §I.6; `proto_capabilities.c`)

`1,<id>,0,<name>,<geometry>,<ra_reference_offset_deg>,<ra_hard_min>,<ra_hard_max>,
<dec_hard_min>,<dec_hard_max>,<ra_def_min>,<ra_def_max>,<dec_def_min>,<dec_def_max>,
<max_slew_dps>,<max_continuous_dps>,<accel_dps2>,<decel_dps2>`

| Field | Type | Precision |
|---|---|---|
| `name` | text ≤16 decoded | — |
| `geometry` | enum (0 german / 1 fork) | — |
| `ra_reference_offset_deg` | float | 6 |
| `ra_hard_min/max`, `dec_hard_min/max` | float | 6 |
| `ra_def_min/max`, `dec_def_min/max` | float | 6 |
| `max_slew_dps`, `max_continuous_dps` | float | 9 |
| `accel_dps2`, `decel_dps2` | float | 6 |

Excluded (internal, D31): gear ratio, full-step angle, canonical microsteps, MRES, chopper, pulse
budget, speed tables, `gentle_distance_deg`, capability flags.

### 2.3 STATE — 18 fields (audit §I.7; `proto_state.c`)

`2,<id>,0,<state>,<ra_deg>,<dec_deg>,<tracking_maintained>,<move_axis_ra_active>,
<move_axis_dec_active>,<pulse_guide_ra_active>,<pulse_guide_dec_active>,<at_home>,
<position_uncertain>,<power>,<operation_id>,<positioning_completed>,<termination_reason>,
<config_rev>,<boot_id>,<ra_velocity_dps>,<dec_velocity_dps>`

| Field | Type | Precision / notes |
|---|---|---|
| `state` | enum | 0 REST / 1 SLEWING / 2 TRACKING / 3 PARKED / 4 ERROR |
| `ra_deg`, `dec_deg` | float | 6 — executed mechanical axis position (deg) |
| `tracking_maintained` | bool | maintained session vs correction-only (D23/D32) |
| `move_axis_ra_active`, `move_axis_dec_active` | bool | per-axis manual correction |
| `pulse_guide_ra_active`, `pulse_guide_dec_active` | bool | per-axis timed correction |
| `at_home` | bool | exact canonical origin (E373) |
| `position_uncertain` | bool | reference validity |
| `power` | bool | driver liveness |
| `operation_id` | u32 | originating transaction id (D33) |
| `positioning_completed` | bool | finite phase completed (E375) |
| `termination_reason` | enum | 0 NONE / 1 COMPLETED / 2 STOPPED / 3 LIMIT / 4 FAULT |
| `config_rev`, `boot_id` | u32 | config identity + reboot identity |
| `ra_velocity_dps`, `dec_velocity_dps` | float | 9 — admitted commanded reference (E370/E376) |

Excluded (D32/E360): astronomical RA/DEC, LST, SideOfPier, `time_valid`, canonical
`ra_steps`/`dec_steps`, `microsteps`, `at_park`, `uptime_ms`. Operational limits come from CONFIG_GET.

### 2.4 Result codes (audit §I.5; `proto_internal.h`)

`0` OK, `1` INVALID_REQUEST, `2` HANDSHAKE_REQUIRED, `3` INCOMPATIBLE_PROTOCOL, `4` INTERNAL,
`10` OUT_OF_RANGE, `11` INVALID_STATE, `12` POSITION_UNCERTAIN, `13` INVALID_AUTHORIZATION.

v2 → v3 collapse: v2 `10..23` fold away; `PARKED`/`BUSY`/`NOT_READY`/`ERROR_STATE` → `11`;
`HARDWARE_ERROR` → `4` (F10); `INVALID_AXIS` → `1`. `INVALID_AUTHORIZATION` (13) is new;
`POSITION_UNCERTAIN` (12) is emitted by admission checks, not by a `MotorResultCode`.
MOVE_AXIS_RENEW uses `13` as a **per-axis outcome value** inside a command-level `0` response.

### 2.5 Units and numeric precision (audit §I.12)

Position 6 dec; limits 6 dec; velocity 9 dec; accel 6 dec; duration integer ms. Strict decimal
grammar (no `+`, no exponent, no `.5`/`1.`); incoming may carry fewer decimals; the firmware emits
at declared precision.

### 2.6 v2 → v3 command disposition (every existing v2 command)

| v2 id | v2 command | v3 | Disposition |
|---|---|---|---|
| 0 | HANDSHAKE | 0 | `proto` 2 → 3 |
| 1 | CAPABILITIES | 1 CAPS | 27 → 15 fields |
| 2 | STATE | 2 | 27 → 18 fields |
| 3 | CONFIG_GET | 3 | re-layout (site/utc/guide → limits) |
| 4 | CONFIG_SITE | — | removed — site → gateway (D08/D34) |
| 5 | CONFIG_GUIDE | — | removed — guide rates → gateway (D34) |
| 6 | CONFIG_UTC | — | removed — UTC → gateway (D08) |
| 7 | TRACKING | 6/7/8 | TRACKING_START/UPDATE/STOP |
| 8 | MOVE_AXIS | 10 | re-layout (axis,dps → axis,velocity + authorization) |
| 9 | MOVE_AXIS_BOTH | — | removed — per-axis MOVE_AXIS (D27) |
| 10 | STOP | 13 | `scope` dropped |
| 11 | GOTO | — | gateway computes → SLEW_TO/SLEW_AND_TRACK (D06/D07/J.6) |
| 12 | GUIDE | 12 PULSE_GUIDE | direction,dur → axis,signed velocity,dur (D34) |
| 13 | HOME | — | gateway issues SLEW_TO(0,0) (D06) |
| 14 | PARK | 15 | direct |
| 15 | UNPARK | 16 | direct |
| 16 | SYNC | — | removed — deferred to AST01 |
| 17 | RESET | 17 | direct |
| 18 | MOVE | — | removed — relative → absolute-only (D14) |
| 19 | LIMITS | 4 / 14 | CONFIG_LIMITS / SET_HOME (D27) |
| 20 | QUERY_SIDE | — | removed — Go computes DestinationSideOfPier (D07/J.5) |

---

## 3. Dependency and consumer impact

### 3.1 `internal/mount` model

The model references v2 types/fields that change:

- `mountproto.StateResponse` — the model reads `Ra`, `Dec`, `Lst`, `PierSide`, `RaAxisDeg`,
  `DecAxisDeg`, `RaSteps`, `DecSteps`, `RaSpeedDps`, `DecSpeedDps`, `Microsteps`, `Guiding`,
  `AtPark`, `TimeValid`, `Limits`, `UptimeMs`, `Tracking` — **all removed**. The v3 model
  reconstructs astronomical coordinates from the mechanical `ra_deg`/`dec_deg` via the Go geometry
  (§4.4) and surfaces the new lifecycle/component indicators (`operation_id`,
  `positioning_completed`, `termination_reason`, `tracking_maintained`, `move_axis_*_active`,
  `pulse_guide_*_active`, `at_home`, `ra_velocity_dps`/`dec_velocity_dps`).
- `mountproto.CapabilitiesResponse`/`MountCaps` — `MeridianFlip` derives from `geometry` (german →
  flips); `MoveAxisMax` derives from the functional MoveAxis ceiling (§4.3). The v2 fallbacks
  (`0.005`/`1.0`) and `slew.go` hardcoded profile indices are removed (D31/E485).
- `mountproto.ConfigResponse` — site/guide/UTC removed; site/time/guide operations become
  gateway-owned (D08/D34); `SetUTCDate` no longer issues CONFIG_UTC.
- `mountproto.ActionRequest`/`ControlRequest` — replaced by the direct v3 command methods.

### 3.2 `internal/mountaplaca`

- `errors.go` `mountErrorNumber` — re-map the v3 code set (§4.5). The v2
  `ResultSyncUnsupported`/`ResultMeridianFlipUnsupported` wire cases are gone (Sync removed,
  SideOfPier computed in Go); the Alpaca `NotImplemented` responses are emitted directly in the
  handlers. `ResultPositionUncertain` and `ResultInvalidAuthorization` are new.
- `getAxisRates` — already reads `MoveAxisMax`; after the re-map it returns the functional MoveAxis
  ceiling (2.0), preserving E163.
- `getDestinationSideOfPier` — no longer issues QUERY_SIDE; computed via Go geometry (§4.4).

### 3.3 Astronomical constants vs mechanical capabilities (E485)

`siderealDps` (`geometry.go:269`), `lunarTrackingDps`/`solarTrackingDps` (`tracking_rates.go`) are
astronomical reference rates — **kept**. Only the mechanical fallbacks that duplicated firmware CAPS
are removed. Astronomical authority is not moved back into the firmware.

### 3.4 Event infrastructure vs mount-specific payload (resolved)

`internal/events` splits into two classes:

- **Writer infrastructure (unchanged):** `events.go` (`Event`/`row`/`Record`), `writer.go` (the
  channel + batch writer + `insert`/`prepareAll`/`childInsert` dispatch), `dbpath.go`, and
  `schema.go`'s `Open`/`applySchema` mechanism. The accessory detail tables
  (`event_sensor_eaf/fan/amb`) are untouched.
- **Mount-specific payload (changes in lockstep with mountproto):** `details.go`
  (`MountCommand`/`MountResponse`/`SensorMount` structs) **and** the three mount detail tables in
  `schema.go` (`event_mount_command`, `event_mount_response`, `event_sensor_mount`) **and** the
  mount `childInsert` cases in `writer.go`. These carry the removed v2 fields and must reflect the
  v3 contract because `mountproto/audit.go` produces them.

The SQLite log is declared "an audit trail, not durable state worth migrating"
(`schema.go`: `schemaVersion` drop-and-rebuild on mismatch). The mount tables are re-shaped to the
v3 fields and `schemaVersion` is bumped (`2` → `3`); an existing log is dropped and rebuilt, not
migrated. This is a mechanical, compilation-coupled change — **not** astronomical activation.

Removed v2 fields and their consumers:

| Consumer | Removed v2 fields | v3 replacement / disposition |
|---|---|---|
| `MountCommand` | `lat/lon/elevation/guide_rate_* /utc`, `tracking/manual_*`, `action/scope/ra/dec/speed/direction/duration_ms/axis/degrees/param` | v3 command field shapes (velocity fields, `max_expected`, `ra/dec` axis degrees, authorization ids) |
| `MountResponse` | caps booleans + `capabilities_json`, `tracking/ra_steps/dec_steps/ra_axis_deg/dec_axis_deg/ra/dec/lst/pier_side/ra_speed_dps/dec_speed_dps/guiding/at_park/time_valid/microsteps/guide_truncated/uptime_ms`, site/utc/guide | v3 CAPS/STATE/CONFIG_GET fields (`ra_reference_offset_deg`, `max_slew_dps`, `max_continuous_dps`, `ra_deg`/`dec_deg`, `tracking_maintained`, `move_axis_*_active`, `pulse_guide_*_active`, `operation_id`, `positioning_completed`, `termination_reason`, `ra/dec_velocity_dps`) |
| `SensorMount` / UI `Status.Debug` (`status.go`) | `ra_steps/dec_steps/microsteps/uptime_s/guiding`, `ra_axis_deg/dec_axis_deg`, `ra_speed/dec_speed`, `limits_*`, `ra/dec/lst/pier_side` | v3 fields (`ra_deg`/`dec_deg`, `ra/dec_velocity_dps`, `move_axis_*_active`, `pulse_guide_*_active`, `tracking_maintained`, `at_home`, `termination_reason`); limits from CONFIG_GET |

No removed mechanical/astronomical value is fabricated: fields the firmware no longer reports
(steps, microsteps, uptime, LST, pier side, astronomical RA/DEC) are either removed from the
UI/audit surface or replaced by a value the gateway genuinely computes (RA/DEC/LST via the Go
geometry in §4.4), never a dummy.

### 3.5 No-change surface

`internal/proto`, `internal/statecache`, the accessory packages (`eaf`/`fan`/`amb` + `*proto`),
`internal/events` writer infrastructure (see §3.4), `internal/ui`, `main.go`.

---

## 4. Exact proposed implementation scope (7.5.3)

### 4.1 The MOUNT v3 protocol client (`internal/mountproto`) — the deliverable

1. **`cmd.go`** — 18 command ids (0–17), `ProtoVersion = 3`, 9 result codes, `resultNames`,
   enum maps (`stateNames`, `geometryNames`, `terminationNames`), `responseArity` (CAPS 15, STATE
   18, CONFIG_GET 5, CONFIG_LIMITS 1, MOVE_AXIS_RENEW 2, HANDSHAKE 5, others 0).
2. **`client.go`** — handshake `proto=3`; unchanged identity validation; `request()` returns the
   response id so `MoveAxis` exposes the originating transaction id (authorization id, D30).
3. **`messages.go`** — unchanged error taxonomy (`Error`, `ProtocolError`); `invalidRequest` (1)
   and a new `outOfRange` (10) local-classification helper (§4.5); new `resultNames`.
4. **`parse.go`** — prune `microsteps`/`supportedMicrosteps`, `utc`/`validateUTC`, `rangeHalfOpen`,
   `i32s`; keep `f64`/`u32s`/`u8s`/`textField`/`numField`; keep the shared `parseState` wrappers.
5. **`capabilities.go`** — `CapsResponse` (15 fields); `Caps()`; strict field/range parsing.
6. **`state.go`** — `StateResponse` (18 fields); `State()`; `termination_reason` enum; booleans;
   `operation_id` u32; signed 9-dec velocities.
7. **`config.go`** — `ConfigGet()` (limits + rev), `ConfigLimits(raMin, raMax, decMin, decMax)`
   (returns `config_rev`).
8. **`control.go`** — `TrackingStart(ra, dec, maxExp)`, `TrackingUpdate(ra, dec)`, `TrackingStop()`,
   `MoveAxis(axis, velocityDps) (authID uint32, err error)`, `MoveAxisRenew(raAuthID, decAuthID)
   (raOutcome, decOutcome uint8, err error)`.
9. **`action.go`** — `SlewTo(raDeg, decDeg)`, `SlewAndTrack(raDeg, decDeg, raDps, decDps, maxExp)`,
   `PulseGuide(axis, velocityDps, durationMs)`, `Stop()`, `SetHome()`, `Park()`, `Unpark()`,
   `Reset()`.
10. **`audit.go`** — `commandFamily`, `commandDetails`, `recordResponse`, `responseDetails`,
    `marshalCaps` updated to the v3 typed payloads.
11. **Remove `query.go`** (QUERY_SIDE). 12. **`detect.go`** — unchanged.

Behavioral requirements (audit Part I + PROTO01_COMMON):

- Exact request/response arity and field order; reject `Malformed` and unknown result codes as
  `ProtocolError`, never zero-substitute (E198/E199).
- Reject non-finite and out-of-domain request values locally (§4.5), never clamp, substitute, or
  fabricate a default.
- **MOVE_AXIS**: return the originating transaction id (= wire `id` = authorization id, D30).
  **MOVE_AXIS_RENEW**: one wire request, decode both independent outcomes; command-level `INTERNAL`
  (4) is distinct from a per-axis `13` (E492).
- **HANDSHAKE**: decode the incompatible-version response (`0,<id>,3,<proto>`) independently of the
  success path; report both versions; never treat negotiation failure as a session.

### 4.2 Compilation boundary — the smallest compilable gateway (alternative B, refined)

Rewriting `mountproto` removes the types the consumers reference, so a broken gateway is not an
acceptable checkpoint. The smallest compilable, non-fabricating increment is therefore:

- **Indispensable, compilation-coupled with the mountproto re-layout:**
  - `internal/events/details.go` + `schema.go` (mount tables, `schemaVersion` 2→3) + `writer.go`
    (mount `childInsert` cases) — the mount audit payload must match the v3 contract (§3.4).
  - `internal/mount/*` — every operation re-mapped to the v3 command set.
  - `internal/mountaplaca/*` — result re-map and endpoint wiring.
- **Mechanical operations map directly** (no astronomy): `MoveAxis` → MOVE_AXIS (+ 7.5.4 renewal);
  `MoveAxisSpeed` → two MOVE_AXIS; `Park`/`Unpark`/`Stop`/`Reset` → PARK/UNPARK/STOP/RESET;
  `SetHome` → SET_HOME; `SetLimits` → CONFIG_LIMITS; `SetTracking`/`SetTrackingRate` →
  TRACKING_START/UPDATE/STOP with `trackingRaRateDps`; `Caps`/`State`/`ConfigGet` accessors
  reshaped to the new types.
- **Astronomical operations require the Go geometry** (the explicit 7.6 dependency): `SlewTo`/
  `SlewToTarget` → `german/forkPlanGoto` → SLEW_TO/SLEW_AND_TRACK; `FindHome` → SLEW_TO(0,0);
  `PulseGuide(direction)` → `guideDirectionCorrection` → PULSE_GUIDE(axis, velocity, dur);
  `DestinationSideOfPier` → Go geometry; `RightAscension`/`Declination`/`SiderealTime`/
  `SideOfPier`/`Altitude`/`Azimuth` → `german/forkAxisToEquatorial` + site/time.

**Why the astronomical re-mapping is pulled into this increment:** the v3 wire removed the GOTO/
HOME/QUERY_SIDE commands and the astronomical STATE fields the model's public methods depended on,
so there is no non-fabricating, non-`NotImplemented` alternative that keeps those methods working.
The Go geometry (`geometry.go`, `tracking_rates.go`, `guide_direction.go`) already exists and is
validated by the ASTRO01.6 tests; the 7.5.3 compiling checkpoint re-implements those methods over
it. This **advances 7.6 implementation work as an explicit, identified dependency** — it is
implementation, not activation, and it is **not operationally deployed** until 7.6 (see §8). No
temporary compatibility wrapper, no dummy result, no disposable state machine is introduced.

### 4.3 The MoveAxis ceiling distinction (preserve, do not conflate)

Three distinct quantities (E488, §18.1):

- **Functional MoveAxis velocity ceiling** — `MOTORS_MOVE_AXIS_MAX_DPS = 2.0` (Alpaca `AxisRates`
  upper bound; MOVE_AXIS admission limit). `MoveAxisMax` returns this.
- **Profile continuous-velocity ceiling** — `max_continuous_dps` (2.5, per profile), a CAPS field
  bounding admitted continuous velocities; **not** the MoveAxis limit.
- **Internal continuous-session dimensioning** — the MRES-sizing input (3.0), never on the wire.

### 4.4 STATE coherence (PERF01 / F8)

`StateResponse` is one coherent firmware snapshot; the client parses all 18 fields in one pass and
never reconstructs lifecycle fields from unrelated observations, never infers HOME by tolerance,
and never conflates `tracking_maintained` with `state == TRACKING`, continuous manual motion
(`move_axis_*_active`) with maintained base tracking, or timed corrections
(`pulse_guide_*_active`). The existing `statecache` is reused unchanged.

### 4.5 Error semantics (refined)

The client distinguishes five classes and does not collapse them:

| Class | Local rule | Wire result | Alpaca mapping |
|---|---|---|---|
| malformed / non-numeric / non-finite / wrong enum or arity | reject locally | `INVALID_REQUEST` (1) | `ErrInvalidValue` (1025) |
| finite value outside the static documented domain (velocity > ceiling, duration outside 1..30000) | reject locally as **`OUT_OF_RANGE`**, not `INVALID_REQUEST` | `OUT_OF_RANGE` (10) | `ErrInvalidValue` (1025) |
| firmware-reported invalid state / not-ready / busy / parked | send, map firmware result | `INVALID_STATE` (11) | `ErrInvalidOperation` (1035) |
| firmware-reported uncertain reference | send, map firmware result | `POSITION_UNCERTAIN` (12) | `ErrInvalidOperation` (1035) |
| firmware-reported internal/hardware failure | send, map firmware result | `INTERNAL` (4) | `ErrInvalidOperation` (1035) |
| firmware-reported invalid authorization | send, map firmware result | `INVALID_AUTHORIZATION` (13) | `ErrInvalidOperation` (1035) |
| `HANDSHAKE_REQUIRED` | — | (2) | `ErrNotConnected` (1027) |
| `ProtocolError` | — | — | `ErrInvalidOperation` (1035) |
| transport / disconnect | — | — | `ErrNotConnected` (1027) |

- The client does **not** duplicate the firmware's dynamic admission (state gating,
  `position_uncertain` checks, MRES/chopper admissibility, velocity composition). Those are
  firmware-owned; the client sends the request and maps the firmware's result code.
- An **expired authorization is never recreated by a failed renewal**: `MOVE_AXIS_RENEW` maps a
  per-axis `13` to a typed outcome the caller observes; only a new explicit `MOVE_AXIS` establishes
  a new authorization. No automatic retry, no silent fallback.
- `INVALID_REQUEST` (structural) and `OUT_OF_RANGE` (finite out-of-domain) are preserved as
  distinct wire results; both map to `ErrInvalidValue` at the Alpaca boundary (the distinction
  remains in the wire and the audit log).

---

## 5. Confirmed defects versus unverified hypotheses

### 5.1 Confirmed (from the current source)

- The current `internal/mountproto` client speaks `ProtoVersion = 2` against firmware
  `PROTO_VERSION = 3` — the handshake is incompatible today (nothing is deployed until 7.6).
- The v2 client still exposes the removed contract (gear/full-step/canonical, speed tables, flags,
  astronomical STATE fields, CONFIG site/guide/UTC, QUERY_SIDE).
- The v2 mechanical fallbacks flagged in E485 (`mount/capabilities.go:20/32` `0.005`/`1.0`,
  `mountproto/parse.go:28-30` `supportedMicrosteps`, `mount/slew.go:11/35` hardcoded speed-profile
  indices) are still present — removed in the migration.

### 5.2 Already fixed in the current transport (reused, not re-fixed)

E159, E160, E161, E163 are confirmed resolved in `internal/proto/csv.go` /
`mountaplaca/properties.go` and are preserved. E162 (physical port ≠ valid session ≠ Alpaca
`Connected`) is held by the handshake-in-`Detect()` path plus `mount.Connected()`/`SetConnected()`.

### 5.3 Deferred integration (not implemented in 7.5.3)

- **E484** — renewal scheduling. → 7.5.4.
- **E486** — integrated duplicate-response replay + `MOVE_AXIS_RENEW` no-double-extend across the
  full session. → 7.5.4/7.5.5.
- **E487** — logical session replacement (DTR-deassert invalidation). → 7.5.4.
- The §18.9 sub-microsecond fault-publication residual race is firmware-side, safe, non-blocking.

---

## 6. Minimal file-by-file implementation plan

**Phase A — `internal/mountproto` re-layout + lockstep event payload:**

| File | Change |
|---|---|
| `cmd.go` | Replace ids, `ProtoVersion = 3`, result codes, enums, `responseArity`. |
| `messages.go` | Update `resultNames`; add `outOfRange` (10). |
| `parse.go` | Prune v2-only helpers; keep grammar wrappers + formatters. |
| `capabilities.go` | 15-field `CapsResponse` + `Caps()`. |
| `state.go` | 18-field `StateResponse` + `State()`. |
| `config.go` | `ConfigGet()` + `ConfigLimits()`. |
| `control.go` | `TrackingStart/Update/Stop`, `MoveAxis` (returns auth id), `MoveAxisRenew`. |
| `action.go` | `SlewTo`, `SlewAndTrack`, `PulseGuide`, `Stop`, `SetHome`, `Park`, `Unpark`, `Reset`. |
| `audit.go` | Families + typed detail payloads for v3. |
| `client.go` | Handshake `proto=3`; id capture for MOVE_AXIS. |
| delete `query.go` | QUERY_SIDE removed. |
| `internal/events/details.go` | `MountCommand`/`MountResponse`/`SensorMount` → v3 fields. |
| `internal/events/schema.go` | Mount detail tables → v3 columns; `schemaVersion` 2→3. |
| `internal/events/writer.go` | Mount `childInsert` cases → v3 columns. |

**Phase B — consumer adaptation (compilation-coupled; the astronomical half is the explicit 7.6 dependency):**

| File | Change |
|---|---|
| `internal/mount/state.go` | RA/DEC/LST/SideOfPier from mechanical `ra_deg`/`dec_deg` via Go geometry; expose v3 lifecycle/component indicators. |
| `internal/mount/device_state.go` | Alt/Az from reconstructed coords + gateway-owned site/time. |
| `internal/mount/status.go` | UI snapshot from v3 fields; drop fabricated steps/microsteps/uptime. |
| `internal/mount/astronomy.go` | `SiderealTime` computed locally (host clock + site lon). |
| `internal/mount/capabilities.go` | `MoveAxisMax` → functional ceiling; `MeridianFlip` from geometry. |
| `internal/mount/slew.go` | `SlewTo`/`SlewToTarget` → `german/forkPlanGoto` → `SlewTo`/`SlewAndTrack`. |
| `internal/mount/park.go` | `FindHome` → `SlewTo(0,0)`. |
| `internal/mount/tracking.go` | `SetTracking`/`SetTrackingRate` → `TrackingStart/Update/Stop` with `trackingRaRateDps`. |
| `internal/mount/guide.go` | `PulseGuide` → `guideDirectionCorrection` → `PulseGuide(axis, velocity, dur)`. |
| `internal/mount/move_axis.go` | `MoveAxis`/`MoveAxisSpeed` → `MoveAxis` (+ 7.5.4 renewal). |
| `internal/mount/limits.go` | `SetLimits` → `ConfigLimits`/`SetHome`. |
| `internal/mount/site.go`, `time.go`, `move_relative.go` | Gateway-owned site/time; relative move removed (D14). |
| `internal/mountaplaca/errors.go` | v3 result re-map (§4.5). |
| `internal/mountaplaca/properties.go` | `DestinationSideOfPier` computed via geometry. |

No change: `internal/proto`, `internal/statecache`, `internal/events` writer infrastructure,
accessories, `internal/ui`, `main.go`.

---

## 7. Regression coverage plan (smallest complete)

Reuse `scriptedPort` and `requestPort`; expected wire bytes are **literal strings** derived from
the spec, never the production encoder.

1. **All 18 command encoders** — one case per command asserting the exact request line.
2. **Response decoders, success and rejected** — CAPS/STATE/CONFIG_GET full decode; result-only
   commands; `MOVE_AXIS_RENEW` two-outcome decode; HANDSHAKE success + incompatibility.
3. **Exact arity and field order** — over/under arity rejected (`ProtocolError`), never zero-filled.
4. **HANDSHAKE version incompatibility** — `0,<id>,3,3` decoded as a version mismatch reporting both
   versions; bad-payload-arity and non-numeric `proto` rejected.
5. **CAPS and STATE complete decoding** — every field, signed and unsigned, enum and boolean.
6. **Signed values and precision** — 9-dec velocities, 6-dec positions/limits, negative values,
   boundary magnitudes.
7. **Nonfinite and malformed input** — exponent, `+`, `.5`, `1.`, `nan`/`inf`, empty field, over-long
   field, embedded NUL (transport-level), over-long line.
8. **Principal operation identity** — `operation_id` parsed; `MoveAxis` returns the originating id.
9. **Original MoveAxis authorization identity** — `MoveAxis` → id → `MoveAxisRenew(id, …)`.
10. **Combined renewal outcomes** — `0,0`, `13,0`, `0,13`, `13,13`, and command-level `4` (INTERNAL)
    distinguished from per-axis `13`.
11. **Distinct protocol result codes** — `0/1/2/3/4/10/11/12/13`; unknown code → `ProtocolError`;
    local finite-out-of-domain classified `OUT_OF_RANGE`, non-finite classified `INVALID_REQUEST`.
12. **Transaction correlation** — `(cmd,id)` correlation; duplicate/stale response discard.
13. **Ambiguous transport failure** — timeout/close surfaces as transport error, never a fabricated
    device response, never an auto-retry.
14. **Accessory regressions** — existing `eaf/fan/ambproto` + `internal/proto` suites pass unchanged.

Deterministic client unit tests stay separate from the later integrated CDC validation (7.5.5). No
coverage targets, no mocking framework, no test-only interfaces.

---

## 8. Deferred integration requirements and activation boundary

- **ASTRO01.7.5.3** — Go MOUNT v3 protocol client + the minimal compiling consumer adaptation
  (§4.2). The astronomical methods are re-implemented over the already-validated Go geometry as an
  explicit implementation dependency; this is **not** operational activation.
- **ASTRO01.7.5.4** — session lifecycle, renewal scheduling, reconciliation (E484/E486/E487).
- **ASTRO01.7.5.5** — integrated validation: build and unit-test both repositories and run the CDC
  and gateway suites. **Integrated validation is not operational activation.**
- **ASTRO01.7.6** — astronomical activation **and** the single coordinated operational deployment.
- **ASTRO01.7.7** — obsolete C astronomy removal.
- **AST01 / AST02 / AST04 / AST05** — Sync / alignment / comet / satellite.

The firmware already speaks v3 only, so the gateway code exists on the coordinated branch and is
**not operationally deployed until 7.6**. There is **no** intermediate operational deployment and
no staged mechanical-first cutover; no deployment removes GOTO, HOME, tracking or
DestinationSideOfPier functionality. AST-000 (the firmware C astronomy) is preserved until its
validated Go replacement is operational.

---

## 9. Acceptance criteria

1. `internal/mountproto` speaks `PROTO_VERSION = 3` and the full 18-command catalog; no v2 id,
   result code, or field remains.
2. Every command encoder/decoder matches the audit Part I arity, field order, units, precision and
   result codes; malformed/nonfinite input is rejected, never clamped or zero-substituted.
3. `MoveAxis` exposes the originating transaction id; `MoveAxisRenew` decodes both independent
   per-axis outcomes and distinguishes command-level `INTERNAL` from per-axis `13`.
4. Handshake version incompatibility is decoded and reported independently of the success path; no
   negotiation, no v2 fallback.
5. CAPS exposes exactly the 15 firmware-owned fields; the MoveAxis functional ceiling, the profile
   continuous ceiling and the internal dimensioning input remain distinct.
6. STATE is parsed as one coherent 18-field snapshot; no HOME tolerance, no tracking/conflation.
7. Error classes are preserved: malformed vs finite-out-of-domain vs invalid-state vs uncertain
   reference vs internal vs invalid-authorization; no firmware dynamic admission is duplicated; an
   expired authorization is never auto-recreated.
8. **Every committed increment leaves a compilable gateway**: `internal/proto`, `statecache`, the
   accessory packages, `ui` and `main.go` are unchanged; the mount audit payload and the
   mount/mountaplaca consumers are adapted in lockstep; existing accessory and transport tests pass
   and `go test ./internal/...` (and `-race`) pass on the coordinated branch.
9. No production code or test is modified before owner approval of this refined scope; no firmware
   change.

---

## 10. Exact proposed owner-side validation commands

Run from `~/Dev/mount_panel` (no firmware build needed in 7.5.3 — the firmware is unchanged; no
flashing, no hardware):

```sh
# Mount v3 client unit suite (the 7.5.3 deliverable):
go test ./internal/mountproto/...

# Events mount-payload + mount model consumer adaptation:
go test ./internal/events/... ./internal/mount/... ./internal/mountaplaca/...

# Full gateway unit suite + race (mount client + consumers + accessories unchanged):
go test ./internal/...
go test -race ./internal/...

# Accessory protocol regression (unchanged, must still pass):
go test ./internal/proto/... ./internal/eafproto/... ./internal/fanproto/... ./internal/ambproto/...

# Build (production tag builds the desktop UI + Alpaca server):
go build ./...
CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .
```

Integrated CDC validation and the Alpaca integration suite (`test/alpaca`, build tag
`integration`, real hardware) are deferred to 7.5.5/7.6 and are **not** run in 7.5.3. No test
count, duration or hardware result is claimed; the owner performs all execution manually.

---

## Verification statement

This revised analysis inventories the current Go source, maps the v2 → v3 contract against the
committed firmware and the audit Part I, and resolves the compilable-checkpoint contradiction with
a refined alternative B: the `internal/mountproto` re-layout plus the lockstep event mount-payload
change and the full mount/mountaplaca consumer adaptation, with the astronomical re-implementation
over the already-validated Go geometry identified explicitly as an implementation dependency that
advances 7.6 work without activating it. Error classes are preserved (including the
`INVALID_REQUEST` vs `OUT_OF_RANGE` distinction and the no-auto-recreation of expired
authorizations); the activation boundary (7.5.5 validation-only, 7.6 activation + deployment) is
stated exactly; and the event-infrastructure vs mount-payload distinction is made precise. The
normative MOUNT v3 documentation is synchronized in both repositories. No production code, test,
build, script, Git, flash or hardware operation has been performed. D01–D37, REF02, AST-000,
SAFE-002, PROTO01, PERF01 and the E484/E486/E487 deferrals are preserved.
