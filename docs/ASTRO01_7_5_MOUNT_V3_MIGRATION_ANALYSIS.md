# ASTRO01.7.5.1 — Coordinated MOUNT v3 migration analysis

**Status:** integration analysis only — no production code, protocol definition or test
change. **Repositories:** `~/Dev/mount_firmware` (C) and `~/Dev/mount_panel` (Go).
**Parent:** `docs/ASTRO01_AUDIT.md` Part I (the approved MOUNT v3 contract, D27–D37),
`docs/PRODUCT_AND_ARCHITECTURE.md`, `docs/PROTO01_COMMON.md`.

This document prepares the coordinated migration from the current MOUNT v2 wire protocol
(`PROTO_VERSION = 2`, command ids 0–20) to the approved MOUNT v3 contract (proto `3`,
command ids 0–17). It maps every v2 command and every v3 command to concrete production
entry points, identifies the missing internal contracts, and proposes the smallest
coherent cross-repository implementation sequence. It does **not** duplicate the full
normative catalog, which is authoritative in `docs/ASTRO01_AUDIT.md` Part I.

---

## 1. Current implementation inventory

### 1.1 Firmware protocol layer (`main/proto/`)

| File | Role | Reuse in v3 |
|---|---|---|
| `proto_csv.h`/`.c` | Pure CSV grammar: field split, strict numeric parsers, percent-encoding, bounded writer, `PROTO_VERSION`, cmd ids, result codes | **Reuse unchanged** (grammar primitives). Cmd ids + result-code `#define`s replaced. |
| `proto_frame.c` | LF/CRLF framing, NUL/over-long rejection, incremental assembly | **Reuse unchanged** |
| `proto_line.h`/`.c` | line buffer, incomplete-line timeout | **Reuse unchanged** |
| `proto_session.c` | `boot_id`, `config_rev` (NVS), handshake gate, 8-slot idempotency ring | **Reuse unchanged** (shared PROTO01 infra) |
| `proto_dispatch.c` | cmd/id recovery, handshake gate, cross-command collision check, handler switch | **Adapt**: the `switch` (20 cases → 17 cases) and the handshake `PROTO_VERSION` (2 → 3) |
| `proto_action.c` | STOP/GOTO/GUIDE/HOME/PARK/UNPARK/SYNC/RESET/MOVE/LIMITS handlers | **Re-write**: only STOP/PARK/UNPARK/RESET survive; the rest become obsolete or re-map to motors |
| `proto_control.c` | TRACKING/MOVE_AXIS/MOVE_AXIS_BOTH | **Re-write**: → TRACKING_START/UPDATE/STOP, MOVE_AXIS, MOVE_AXIS_RENEW |
| `proto_config.c` | CONFIG_GET/SITE/GUIDE/UTC | **Re-write**: only CONFIG_GET survives (re-layout); SITE/GUIDE/UTC removed |
| `proto_state.c` | STATE (27 fields) | **Re-write**: 18-field v3 layout |
| `proto_capabilities.c` | CAPABILITIES (27 fields) | **Re-write**: 15-field v3 layout |
| `proto_query.c` | QUERY_SIDE | **Remove** (gateway computes DestinationSideOfPier, D07/J.5) |

**Reused unchanged (shared PROTO01 infra):** the CSV grammar (`proto_csv_*`), framing
(`proto_frame.c`), line assembly (`proto_line`), and the session identity + idempotency
(`proto_session.c`). These implement `PROTO01_COMMON.md` and are device-agnostic.

**Command-id change:** the v3 catalog renumbers the mount (0–17) and drops 7 v2 commands
(see §2). The firmware keeps exactly one wire protocol (`PROTO_VERSION = 3`); no dual
dispatch, no build flag, no v2 fallback (D37/I.14).

### 1.2 Firmware production entry points (motors/mount)

The mechanical mechanisms are already implemented behind the protocol (ASTRO01.7.1–7.4):

- Finite positioning: `motors_motion_slew` (`motors_motion_task.c`) — absolute/relative,
  fine correction, definitive verification.
- SlewAndTrack: `motors_slew_and_track` (`motors_motion_task.c:1020`).
- Unified continuous session: `motors_continuous_start/begin/apply/set_base/set_manual/
  reset` (`motors_motion_task.c`).
- Renewable MoveAxis authorization: `motors_move_axis_authorize/_renew/_expire_check/
  _invalidate_move_axis_authorizations` (`motors_motion_task.c`).
- PulseGuide: `motors_motion_guide` (`motors_motion_task.c`).
- STOP/PARK/UNPARK/SET_HOME: `motors_stop`, `motors_park`, `motors_unpark`,
  `motors_set_current_as_home` (`motors_stop.c`, `motors_park.c`, `motors_unpark.c`,
  `motors_limits.c`).
- Lifecycle: `motors_operation_id`, `motors_positioning_completed`,
  `motors_termination_reason`, `motors_mark_termination_reason` (`motors_motion_task.c`).

### 1.3 Gateway (`mount_panel`)

| Package | Role | v3 impact |
|---|---|---|
| `internal/proto` | `CSVClient`: CSV framing, `(cmd,id)` correlation, one outstanding request, id allocation, error taxonomy, detection, boot-id | **Reuse unchanged** — device-agnostic |
| `internal/mountproto` | mount v2 message contract: cmd ids 0–20, caps (27 fields), state (27 fields), result codes 0–23 | **Re-write**: v3 catalog, caps/state structs, result codes |
| `internal/mount` | mount model: connection, operations, snapshot caches (`uiFreshness=800ms`, `alpacaFreshness=100ms`) | **Adapt**: operations re-map to v3 commands; astronomy activation (7.6) |
| `internal/mountaplaca` | Alpaca ITelescopeV4 + error mapping | **Adapt**: result-code re-map, new state/caps fields |
| `internal/statecache` | generic snapshot cache (maxAge, coalescing, generation invalidation) | **Reuse unchanged** |
| `internal/eaf/fan/amb{proto}` | accessory CSV clients | **Untouched** (D37) |

**Correction to the task premise:** all four device clients (mount + EAF/FAN/AMB) already
share the CSV transport (`proto.CSVClient`); accessories are **not** JSON. Discrimination is
by handshake `device_type`/`device_id`, not framing. The migration is therefore purely
mount-specific and does not touch the accessory packages or the shared transport.

**Gateway constants — two distinct classes (E485):**

- **Astronomical reference rates (belong to Go, KEEP):** `siderealDps` (`geometry.go:269`),
  `lunarTrackingDps`/`solarTrackingDps` (`tracking_rates.go:15-16`) are astronomical rates,
  not mechanical capabilities. They are the Go astronomy layer's authoritative constants and
  must **not** be removed or moved back into the firmware.
- **Mechanical fallbacks duplicating firmware CAPS (REMOVE — D31):** the MoveAxis speed
  fallbacks `0.005`/`1.0` (`mount/capabilities.go:20/32`), the `supportedMicrosteps` set
  (`mountproto/parse.go:28-30`), and the hardcoded slew speed-profile indices `4`/`2`
  (`mount/slew.go:11/35`). These duplicate firmware authority and are removed in favor of
  v3 CAPS values.

---

## 2. MOUNT v2 → MOUNT v3 command mapping

### 2.1 v2 → v3 (every existing v2 command)

| v2 id | v2 command | v3 id | v3 command | Disposition |
|---|---|---|---|---|
| 0 | HANDSHAKE | 0 | HANDSHAKE | direct; `proto` 2 → 3 |
| 1 | CAPABILITIES | 1 | CAPS | re-layout 27 → 15 fields (§4) |
| 2 | STATE | 2 | STATE | re-layout 27 → 18 fields (§5) |
| 3 | CONFIG_GET | 3 | CONFIG_GET | re-layout (site/utc/guide → limits) |
| 4 | CONFIG_SITE | — | — | **removed** — site → gateway (D08/D34) |
| 5 | CONFIG_GUIDE | — | — | **removed** — guide rates → gateway (D34) |
| 6 | CONFIG_UTC | — | — | **removed** — UTC → gateway (D08) |
| 7 | TRACKING | 6 | TRACKING_START | re-layout (mode → signed velocities + dimensioning) |
| 8 | MOVE_AXIS | 10 | MOVE_AXIS | re-layout (axis,dps → axis,velocity + authorization) |
| 9 | MOVE_AXIS_BOTH | — | — | **removed** — per-axis MOVE_AXIS replaces it (D27) |
| 10 | STOP | 13 | STOP | re-layout (`scope` dropped) |
| 11 | GOTO | — | — | **gateway** — Go computes mechanical dest → SLEW_TO/SLEW_AND_TRACK (D06/D07/J.6) |
| 12 | GUIDE | 12 | PULSE_GUIDE | re-layout (direction,dur → axis,signed velocity,dur; D34) |
| 13 | HOME | — | — | **gateway** — Go issues SLEW_TO(0,0) (D06) |
| 14 | PARK | 15 | PARK | direct |
| 15 | UNPARK | 16 | UNPARK | direct |
| 16 | SYNC | — | — | **removed** — Sync deferred to AST01 |
| 17 | RESET | 17 | RESET | direct |
| 18 | MOVE | — | — | **removed** — relative → absolute-only (D14) |
| 19 | LIMITS | 4 / 14 | CONFIG_LIMITS / SET_HOME | split (D27): explicit 4-value limits + SET_HOME |
| 20 | QUERY_SIDE | — | — | **removed** — Go computes DestinationSideOfPier (D07/J.5) |

### 2.2 v3 command → production entry point

| v3 id | command | firmware entry point | status |
|---|---|---|---|
| 0 | HANDSHAKE | `proto_handle_handshake` (proto=3) | reuse |
| 1 | CAPS | `proto_handle_capabilities` re-layout | adapt |
| 2 | STATE | `proto_handle_state` re-layout + new accessors | adapt |
| 3 | CONFIG_GET | `proto_handle_config_get` re-layout | adapt |
| 4 | CONFIG_LIMITS | **new** explicit 4-value limits setter | **missing** |
| 5 | SLEW_TO | `motors_motion_slew(ra,dec,max_slew_dps,max_slew_dps,false,0,0)` + `operation_id` | **missing op-id threading** |
| 6 | TRACKING_START | **new** atomic `motors_tracking_start(ra,dec,max_exp,op_id)` | **missing (E482)** |
| 7 | TRACKING_UPDATE | `motors_continuous_set_base(ra,dec)` + D28 state guard | **missing admission guard (E482)** |
| 8 | TRACKING_STOP | **new** explicit session close | **missing** |
| 9 | SLEW_AND_TRACK | `motors_slew_and_track(ra,dec,tra,tdec,max_exp,op_id)` | exists |
| 10 | MOVE_AXIS | `motors_move_axis_authorize(axis,vel,op_id)` | exists |
| 11 | MOVE_AXIS_RENEW | `motors_move_axis_renew(axis,auth_id)` per axis (one wire request) | exists |
| 12 | PULSE_GUIDE | `motors_motion_guide(axis,vel,dur)` | exists |
| 13 | STOP | `motors_stop` | exists |
| 14 | SET_HOME | `motors_set_current_as_home` + D25/C.6 gating | adapt (gating) |
| 15 | PARK | `motors_park` | exists |
| 16 | UNPARK | `motors_unpark` | exists |
| 17 | RESET | `proto_reset_now` (esp_restart) | exists |

**Missing/incomplete internal contracts (the real firmware work):**

1. **CONFIG_LIMITS** — no explicit-value operational-limit setter exists. The only setters are
   "from current position" (`motors_set_current_as_ra_left_limit`, …) and
   `motors_limits_reset`. Required: `motors_set_limits(ra_min, ra_max, dec_min, dec_max)`
   (finite, `min < max`, within hard bounds, apply to generator, persist NVS, bump
   `config_rev`), refused unless REST (§C.6).
2. **TRACKING_START (E482)** — the two-call `motors_continuous_start(…,0,0)` +
   `motors_continuous_set_base(ra,dec)` sequence is not atomic: `motors_continuous_start`
   establishes the session (marks `s_continuous_active`, changes MRES/chopper, publishes
   TRACKING) before the base velocity is validated. Required: a single
   `motors_tracking_start(ra,dec,max_exp,operation_id)` that validates the complete candidate
   (dimensioning + D22 base velocities) before any side effect, then establishes the
   maintained session atomically and records the principal `operation_id` (D33).
3. **TRACKING_UPDATE (E482)** — `motors_continuous_set_base` refuses outside an admitted
   session but does **not** refuse during an active finite operation (`motors_active_op`),
   so a stale `s_continuous_active` during a slew could publish a base velocity over the
   running trajectory (the §9/E472 D28 admission gap). Required: a TRACKING-state guard on
   the update path.
4. **TRACKING_STOP** — no standalone "terminate the tracking session" entry. `motors_stop`
   is the global STOP (wrong termination semantics), and `motors_continuous_reset` only
   clears the session without stopping the generator or publishing REST. Required:
   `motors_tracking_stop()` (reset session, stop generator, confirm rest, publish REST,
   record `termination_reason`).
5. **SLEW_TO operation id** — `motors_motion_slew` records `operation_id = 0` (legacy,
   `slew_body` → `lifecycle_set_operation(0)`). The v3 SLEW_TO carries the transaction id
   which must become `operation_id` (D33). Required: a finite-slew entry that accepts the
   originating transaction id (the finite half of `motors_slew_and_track` without tracking).
6. **STATE component accessors (E483)** — see §5: `tracking_maintained`, per-axis
   `move_axis_*_active`, per-axis `pulse_guide_*_active`, the exact `at_home` (E373), and the
   coherent reference velocity (E370/E376) need a single snapshot accessor (§18.3).
7. **`max_continuous_dps` capability value** — see §4 and §18.1: no profile field/constant
   exists.

---

## 3. Firmware integration

The v3 protocol reuses the existing PROTO01 parser, serializer, framing, dispatch, session
and idempotency unchanged (§1.1). The change is confined to:

- `proto_csv.h`: replace the cmd-id `#define`s and result-code `#define`s (§6), and bump
  `PROTO_VERSION` to `3`.
- `proto_dispatch.c`: new 17-case `switch`; the handshake gate and cross-command collision
  check are unchanged.
- New handlers for the 17 commands, each doing: exact arity check → strict field parse →
  handshake-gate (already in dispatch) → cache admission (actions only) → range/enum
  validation → domain call → result-code mapping → checked serialization.
- Mechanical units: positions in degrees (6 decimals), velocities in deg/s (9 decimals),
  acceleration in deg/s² (6 decimals), duration in ms. The firmware owns the
  degrees↔canonical conversion (D12/D31); no canonical coordinates on the wire.
- Dispatch to the existing `motors_*` entry points (§2.2); no new motion subsystem, task,
  queue or serialization framework.

**Result-code mapping lives in the handler layer**, never by serializing the raw
`MotorResultCode`/`MountResult` enum (I.5/D36). The `proto_mount_result_code` message
mapper is replaced by a `MotorResultCode → wire` map (§6).

**Principal transaction identity (D33):** every principal command that admits a movement
(`SLEW_TO`, `SLEW_AND_TRACK`, `TRACKING_START`, `MOVE_AXIS` initiating a session) passes its
wire `id` as the internal `operation_id`. The `id` echo in the response and the
`operation_id` in STATE share the same value for the principal command.

---

## 4. CAPS (D31, audit I.6)

Approved v3 layout (15 fields): `name, geometry, ra_reference_offset_deg, ra_hard_min,
ra_hard_max, dec_hard_min, dec_hard_max, ra_def_min, ra_def_max, dec_def_min, dec_def_max,
max_slew_dps, max_continuous_dps, accel_dps2, decel_dps2`.

Authoritative source (firmware, `mount_profile` / `motors.h`):

| field | source |
|---|---|
| `name` | `mount_profile.name` |
| `geometry` | `mount_profile.geometry` |
| `ra_reference_offset_deg` | `mount_profile.ra_reference_offset_deg` (D01) |
| `ra/dec_hard_min/max` | `mount_profile.axes[*].hard_min/max_deg` |
| `ra/dec_def_min/max` | `mount_profile.axes[*].default_min/max_deg` |
| `max_slew_dps` | `mount_profile.max_slew_dps` |
| `accel_dps2` / `decel_dps2` | `mount_profile.slew.accel_dps2` / `decel_dps2` |
| `max_continuous_dps` | **no authoritative value exists** (see below) |

**Excluded (internal, D31):** gear ratio, full-step angle, canonical resolution, MRES,
chopper, pulse frequency, quantization rules, slew/move speed tables, `gentle_distance_deg`.
The v2 CAPABILITIES exposed `gear_ratio`, `full_step_deg`, `canonical_microsteps`,
`slew0..3`, `move0..4`, `gentle_distance_deg`, `flags` — all removed in v3.

**Blocking finding — `max_continuous_dps` has no approved authoritative definition.** It is
not a `mount_profile` field and no `MOTORS_*` constant defines it. The existing constants
(`MOTORS_MOVE_AXIS_MAX_DPS = 2.0`, `MOTORS_MOVE_AXIS_MRES_DPS = 3.0`) are MoveAxis-sizing
values, not the continuous ceiling that I.9 uses to bound `max_expected_velocity_dps`.
This must be resolved (owner decision) before CAPS is serialized: either a new profile field
or a derived `GEN_NORMAL_PULSE_HZ`-based ceiling. No value is invented here.

**Gateway consumption:** the Go `geometry.go` layer (D01) needs `ra_reference_offset_deg`
for its equatorial↔axis transforms; today `MountCaps` has **no** such field (the ASTRO01.6
code documents it as "should come from capabilities" but no live caller wires it). The v3
CAPS field closes this gap.

---

## 5. STATE (D32, audit I.7)

Approved v3 layout (18 fields) → authoritative production source:

| field | source | accessor |
|---|---|---|
| `state` | `motors_state.status` | existing (`proto_state_wire`) |
| `ra_deg` / `dec_deg` | `motors_steps_to_deg(motors_state.ra_steps/dec_steps)` | existing |
| `tracking_maintained` | `s_continuous_maintained` | **missing** |
| `move_axis_ra_active` / `dec_active` | `s_manual_ra_dps != 0` / `s_manual_dec_dps != 0` | **missing** |
| `pulse_guide_ra_active` / `dec_active` | generator per-axis `guide_active` | **missing** |
| `at_home` | exact canonical origin (E373) | **missing** (v2 uses 1° tolerance) |
| `position_uncertain` | `motors_state.position_uncertain` | existing |
| `power` | `motors_has_power()` | existing |
| `operation_id` | `motors_operation_id()` | existing |
| `positioning_completed` | `motors_positioning_completed()` | existing |
| `termination_reason` | `motors_termination_reason()` | existing |
| `config_rev` / `boot_id` | `proto_config_rev()` / `proto_boot_id()` | existing |
| `ra_velocity_dps` / `dec_velocity_dps` | `motors_state.ra_speed/dec_speed` (commanded) | existing |

**Coherent snapshot (F8/D32):** all fields must be read in one `motors_current_state()`
snapshot plus the lifecycle accessors under `motors_state_lock`, matching the E478 lock
ownership. The new component indicators (`tracking_maintained`, `move_axis_*_active`,
`pulse_guide_*_active`) live under different guards (`motors_control_lock` / generator
snapshot), so the v3 STATE handler must either add a single motors-level snapshot accessor
or read them in a documented consistent order (they are independent booleans, not a
second authority). No new telemetry infrastructure.

**`at_home` (E373):** exact `position_valid && ra_canonical == 0 && dec_canonical == 0`,
replacing the current 1° tolerance (`proto_state.c:34-36`, the F6 defect).

**Removed from STATE (D32/E360):** `tracking`, `boot_id` stays, `ra_steps`/`dec_steps`,
`ra`/`dec` (astronomical), `lst`, `pier_side`, `microsteps`, `guiding`, `guide_truncated`,
`at_park`, `time_valid`, limits (move to CONFIG_GET), `uptime_ms`. No astronomical
coordinates, canonical steps, or MRES on the wire.

---

## 6. Result codes (D36/I.5)

Approved v3 codes: `0 OK, 1 INVALID_REQUEST, 2 HANDSHAKE_REQUIRED,
3 INCOMPATIBLE_PROTOCOL, 4 INTERNAL, 10 OUT_OF_RANGE, 11 INVALID_STATE,
12 POSITION_UNCERTAIN, 13 INVALID_AUTHORIZATION`.

Internal → wire mapping (`MotorResultCode`, `motors.h:155-164`):

| internal | wire | notes |
|---|---|---|
| `MOTOR_OK` (0) | `OK` (0) | |
| `MOTOR_ERR_INVALID_AXIS` (1) | `INVALID_REQUEST` (1) | invalid enum/axis field |
| `MOTOR_ERR_OUT_OF_RANGE` (2) | `OUT_OF_RANGE` (10) | |
| `MOTOR_ERR_NOT_READY` (3) | `INVALID_STATE` (11) | required execution state not satisfied (D28) |
| `MOTOR_ERR_HARDWARE_ERROR` (4) | `INTERNAL` (4) | resolves F10 (v2 mapped to `13 ERROR_STATE`) |
| `MOTOR_ERR_PARKED` (5) | `INVALID_STATE` (11) | |
| `MOTOR_ERR_BUSY` (6) | `INVALID_STATE` (11) | |
| `MOTOR_ERR_INVALID_AUTHORIZATION` (7) | `INVALID_AUTHORIZATION` (13) | |

`POSITION_UNCERTAIN` (12) is emitted by admission checks that read
`motors_state.position_uncertain`, not by a `MotorResultCode`. Parse/arity/enum/grammar
failures collapse to `INVALID_REQUEST` (1); `INTERNAL` (4) covers hardware/reboot-timer
failures. The v2 astronomical codes (10–12, 14–17, 22–23) and `PARKED`/`BUSY`/`INVALID_AXIS`
(19/20/21) are folded away. The gateway re-maps these in `mountaplaca/errors.go`.

---

## 7. Transaction and replay semantics (PROTO01_COMMON §4)

Reused unchanged:

- One outstanding gateway request (`proto.CSVClient`, `reqMu` held across id-alloc→write→wait).
- Complete-response replay for the cached write-command set (§below) via the firmware
  8-slot idempotency ring (`proto_session.c`).
- Duplicate/collision precedence: cross-command collision → `INVALID_REQUEST` before range
  validation; same-cmd different-args → `INVALID_REQUEST`.
- No auto-retry after ambiguous movement admission (the gateway re-handshakes and queries
  state, never re-issues with the same or a new id).

**Cacheable set (v3):** per `PROTO01_COMMON` §4 ("for every admitted write command it
records … the complete response"), the v3 cacheable set is **all 14 write commands** —
`CONFIG_LIMITS, SLEW_TO, TRACKING_START, TRACKING_UPDATE, TRACKING_STOP, SLEW_AND_TRACK,
MOVE_AXIS, MOVE_AXIS_RENEW, PULSE_GUIDE, STOP, SET_HOME, PARK, UNPARK, RESET` — not the
v2 "ten actions only" subset. `TRACKING_UPDATE` is cacheable (a replayed hot update returns
the recorded result without republishing).

**MOVE_AXIS_RENEW replay specifically (D24/D30, E486):** a replayed `MOVE_AXIS_RENEW` must
not extend the authorization deadline a second time. This is guaranteed **only** by the
idempotency ring: the duplicate `(id, cmd, args)` is recognized, the complete recorded
response (`ra_outcome, dec_outcome`) is replayed, and `motors_move_axis_renew` is **not**
re-executed. The absolute monotonic deadline is **not** the guarantee — re-executing a
renewal at a later instant computes a later `now + MOTORS_MOVE_AXIS_AUTH_MS` and would
extend again. The `MOVE_AXIS` transaction id (the originating authorization id,
`motors_move_axis_auth_t.id`) is distinct from the `MOVE_AXIS_RENEW` request id (D30/D33).

**`operation_id` (D33):** the wire transaction id of the last admitted principal movement,
projected in STATE; preserved by the first-wins `termination_reason` and the E382
completed-result preservation.

---

## 8. Renewable MoveAxis integration (ASTRO01.7.3)

The mechanisms exist (`motors_move_axis_authorize/_renew/_expire_check/
_invalidate_move_axis_authorizations`). Wiring:

- `MOVE_AXIS` → `motors_move_axis_authorize(axis, velocity_dps, id)`: the wire `id` becomes
  the originating authorization id (D30).
- `MOVE_AXIS_RENEW` is a **single wire request** `11,<id>,<ra_auth_id>,<dec_auth_id>` → one
  response `11,<id>,0,<ra_outcome>,<dec_outcome>`. The firmware handler calls
  `motors_move_axis_renew(axis, auth_id)` once per axis internally and returns both
  independent outcomes (`0` renewed / `13` invalid) in the one response; the command-level
  result is `0` for a structurally valid processed renewal.
- Half-open validity (`now < deadline` admits, `now >= deadline` expired), 250 ms lifetime,
  selective per-axis expiry, no resurrection (E460–E469) — unchanged.

**Scheduling (E484):** the firmware polls expiry in the existing 50 ms coordinator loop
(`motors_move_axis_expire_check`); it schedules nothing. The gateway renews on a single
per-connection ~100 ms timer issuing the one `MOVE_AXIS_RENEW` request, serialized by the
transport's single outstanding request (`reqMu`). No second scheduler is required: each
CSV round-trip is a short line at 115200 baud (a few ms), and the `DefaultTimeout = 5 s`
far exceeds the 250 ms lifetime, so the request completes well before expiry under normal
contention. When a renewal cannot be processed before expiry (contention or disconnect),
the firmware's half-open expiry removes only that axis's manual component; the gateway
observes it (`STATE move_axis_*_active` false, or `MOVE_AXIS_RENEW` → `13`) and
re-establishes via a fresh `MOVE_AXIS`. The authorization lifetime is **not** increased to
conceal contention; the 250 ms / 100 ms figures remain experimental (D24), and no
guaranteed physical stopping latency is claimed from nominal coordinator timing.

---

## 9. Communication-session replacement (PROTO01_COMMON §8)

- **Firmware integration point:** DTR-deassert → `proto_session_reset()` (clear handshake
  gate + idempotency ring) **and** `motors_invalidate_move_axis_authorizations()`. The
  firmware owns the invalidation; it must not depend on a later gateway STOP (E467).
- **Selectivity:** `motors_invalidate_move_axis_authorizations` removes only the renewable
  manual components and their authorizations, preserving base tracking, unrelated manual
  components and timed corrections (E467). Session replacement therefore does **not**
  cancel maintained base tracking or unrelated timed corrections.
- **Distinct outcomes preserved:** ordinary communication loss (D02/D03 — finite move and
  base tracking continue), authorization expiry (D24 — per-axis), session replacement
  (E467 — manual + auth only), explicit STOP (D20), hardware fault (D25).
- **Gateway reconciliation sequence (D.4):** handshake → CAPS → STOP (where reconciliation
  requires) → confirm rest → fresh coherent snapshot → validate reference/safety → admit.
  No automatic restore of previous movement/tracking intent; no global communication
  watchdog. A failed session-invalidation operation must surface as an error, never as
  silent successful reconciliation.

---

## 10. Gateway integration

- **`internal/mountproto`** — re-write the command catalog (`cmd.go`), caps (`capabilities.go`
  15 fields), state (`state.go` 18 fields), result codes (`messages.go`), and the request/
  response encoders/decoders. The strict grammar (`proto.ParseState`, `csvfield`) is reused.
- **`internal/mount`** — re-map operations:
  - `SlewTo`/`SlewToTarget`/`FindHome` → gateway computes mechanical destinations via the
    ASTRO01.6 Go geometry and issues `SLEW_TO`/`SLEW_AND_TRACK`/`SLEW_TO(0,0)` (7.6 activation).
  - `SetTracking`/`SetTrackingRate` → `TRACKING_START`/`TRACKING_UPDATE`/`TRACKING_STOP`.
  - `MoveAxis` → `MOVE_AXIS` + renewal scheduling (§8).
  - `PulseGuide` → `PULSE_GUIDE {axis, velocity_dps, duration_ms}` via `guideDirectionCorrection`
    (7.6).
  - `Park`/`Unpark`/`Stop`/`Reset` → direct.
  - `SetSite`/`SetGuideRate*`/`SetUTCDate` → **removed from the wire**; the gateway now owns
    site, guide rates and time locally (D08/D34); `SetUTCDate` no longer issues `CONFIG_UTC`.
- **`internal/mountaplaca`** — re-map `mountErrorNumber` to the v3 code set; consume the new
  STATE fields (`operation_id`, `positioning_completed`, `termination_reason`,
  `tracking_maintained`, `move_axis_*_active`, `pulse_guide_*_active`) for the lifecycle and
  component indicators; `DestinationSideOfPier` computed locally (no `QUERY_SIDE`).
- **`internal/statecache`** — unchanged.

**Astronomical activation (7.6, not implemented in 7.5):** the pure Go geometry
(`geometry.go`, `tracking_rates.go`, `guide_direction.go`) is currently test-only; 7.6 wires
`german/forkEquatorialToAxis` + `german/forkPlanGoto` into `SlewTo`/`DestinationSideOfPier`,
`trackingRaRateDps` into `TRACKING_START`, and `guideDirectionCorrection` into
`PULSE_GUIDE`. No new astronomical calculation is implemented during 7.5.

---

## 11. PERF01 snapshot semantics

The existing `statecache.Cache` (generation-based invalidation, per-consumer `maxAge`,
concurrent coalescing, no stale in-flight publication, session-aware invalidation in
`mount`) is compatible with the new STATE layout unchanged. The v3 STATE adds lifecycle and
component fields that are read through the same cached snapshot; no second snapshot cache
and no TTL change is proposed.

**Fresh-snapshot cases for safe reconciliation/admission:** after a handshake, a `boot_id`
change, or an ambiguous outcome, the gateway must read a fresh STATE (bypass the cache)
before admitting a principal movement — the existing `loadState`/session invalidation
already forces this on `boot_id` change and `HANDSHAKE_REQUIRED`. `UTCDate` already uses
`maxAge = 0`. The default 800 ms UI freshness is not changed without owner approval.

---

## 12. Coordinated activation boundary (AST-000, D37/I.14)

Dependency chain:

```
ASTRO01.7.5.2  firmware v3 protocol        (proto=3, new handlers, new entry points)
ASTRO01.7.5.3  Go v3 protocol client       (mountproto re-layout)
ASTRO01.7.5.4  session/renewal/reconcile   (DTR-deassert hook, renewal scheduling, reconciliation)
ASTRO01.7.5.5  integrated validation + cutover
ASTRO01.7.6    Go astronomical activation  (wire geometry → SLEW_TO/SLEW_AND_TRACK; GOTO/HOME/SideOfPier)
ASTRO01.7.7    remove obsolete C astronomy (geometry/, mount astronomical ops)
```

- **7.5.2 and 7.5.3 land together** (the firmware speaks v3 only; there is no dual dispatch).
- **GOTO/HOME/SideOfPier require 7.6** (the gateway must compute mechanical destinations).
  Therefore the coordinated cutover (7.5.5) that preserves existing Alpaca GOTO/HOME
  functionality must include 7.6, or the cutover is staged: mechanical commands (tracking,
  MoveAxis, guide, park, limits, STOP) first, GOTO/HOME/SideOfPier immediately after in 7.6.
- **The firmware C astronomy is not deleted in 7.5/7.6** — it stays compiled (AST-000) but is
  simply no longer exposed by the v3 wire. It is removed only in 7.7 after the gateway
  astronomy is validated. No existing Alpaca behavior is silently removed.

---

## 13. Proposed affected files

**Firmware (`mount_firmware`):**
- `main/proto/proto_csv.h` — v3 cmd ids, result codes, `PROTO_VERSION = 3`.
- `main/proto/proto_dispatch.c` — 17-case switch.
- `main/proto/proto_action.c`, `proto_control.c`, `proto_config.c`, `proto_state.c`,
  `proto_capabilities.c`, `proto_query.c` — re-write/remove handlers.
- `main/motors/motors_internal.h` + new `.c` — `motors_set_limits`, `motors_tracking_start`,
  `motors_tracking_stop`, a finite-slew entry with `operation_id`, and the STATE component
  accessors (`motors_tracking_maintained`, `motors_move_axis_active`,
  `motors_pulse_guide_active`), exact `at_home` (§2.2, §18).
- `main/motors/motors_motion_task.c` (or `motors_limits.c`) — the new entry points.
- Possibly `main/profiles/mount_profile.h` + `profile_*.c` — `max_continuous_dps` (pending
  owner decision, §4).

**Gateway (`mount_panel`):**
- `internal/mountproto/{cmd,client,messages,parse,capabilities,state,config,action,control,query}.go`.
- `internal/mount/{slew,tracking,move_axis,guide,park,site,time,limits,status,capabilities,
  state,device_state}.go`.
- `internal/mountaplaca/{errors,properties,methods,capabilities,state}.go`.

**No change:** `internal/proto`, `internal/statecache`, `internal/events`, accessory
packages (`eaf/fan/amb{proto}`), `internal/ui`, `main.go`.

---

## 14. Minimal implementation sequence (owner approval before each step)

1. **7.5.2 firmware** — new cmd/result `#define`s, new handlers, and the missing entry
   points (§2.2), on a coordinated branch; host tests for the new handler grammar + result
   mapping.
2. **7.5.3 Go client** — re-layout `mountproto` (catalog, caps, state, results); unit tests
   with literal wire bytes (never the production encoder).
3. **7.5.4 session/renewal/reconcile** — DTR-deassert invalidation hook, gateway renewal
   scheduling, reconciliation sequence.
4. **7.5.5 validation + cutover** — coordinated branch; CDC + gateway `go test` +
   `-race`; activation with 7.6 ready (or staged).
5. **7.6** — wire Go astronomy; **7.7** — remove C astronomy.

The smallest useful review checkpoint is: firmware proto handler grammar + result mapping
(host tests), and the Go `mountproto` wire contract (unit tests), each independently.

---

## 15. Validation matrix

| Area | Method |
|---|---|
| 18 v3 command layouts, arity, malformed input | host `test/proto_unit` + Go `mountproto` table tests |
| Numeric precision / signed values | host + Go; float 9-dec velocities, 6-dec positions |
| CAPS contract across all three profiles | CDC `test_capabilities.py` re-write |
| Coherent STATE snapshot (18 fields) | CDC `test_state.py` re-write + host |
| Result-code mapping (0–4, 10–13) | host + Go |
| operation_id / positioning_completed / termination_reason persistence | CDC lifecycle tests |
| Duplicate transaction replay | CDC + Go (`proto` cache) |
| Duplicate MOVE_AXIS_RENEW (no double-extend) | CDC |
| Session replacement + selective authorization invalidation | CDC |
| Ambiguous transaction outcomes (no auto-retry) | Go transport tests |
| Reconnection + reconciliation | CDC + Go |
| Snapshot invalidation / in-flight races (PERF01) | Go `statecache` + `mount` tests |
| Version incompatibility | CDC + Go handshake tests |
| Unchanged accessory protocols | existing `eaf/fan/ambproto` + `go test ./internal/...` |

**Separate layers:** host validation (no hardware), Go unit validation, protocol validation
(CDC on real hardware), embedded builds (all three profiles), and physical/bench validation
are reported independently. Historical regression coverage is retained.

---

## 16. Genuine unresolved owner decisions / blockers

1. **`max_continuous_dps` authority — RESOLVED (owner-confirmed, ASTRO01.7.5.2).** A
   per-profile `MountProfile.max_continuous_dps` field now exists, set to 2.5 deg/s for all
   three profiles. The only remaining question is the final per-profile value, deferred to
   physical bench validation (pending).
2. **Cutover staging (§12).** Whether the coordinated activation includes 7.6 (Go astronomy)
   in the same cutover, or GOTO/HOME/SideOfPier activate in the immediately following
   increment. This is a scheduling decision, not an architecture change.
3. **`MOTORS_MOVE_AXIS_MAX_DPS` vs. the v3 continuous ceiling.** D22 StealthChop-admissible
   velocity domain remains unapproved (audit G.2); the `max_continuous_dps` definition must
   not be conflated with the MoveAxis functional limit (2.0) or the MRES-sizing speed (3.0).
4. **Carried forward:** ASTRO01.7.4 §18 (transition-interrupt test seam, ASTRO01.7.3 §13
   owner decisions), E462 (MOUNT v3 idempotency dependency), and the deferred physical/CDC
   validation.

No production implementation begins before owner review and approval of this analysis.

---

## 17. Baseline and prerequisite status

- Owner-confirmed: all host tests pass after the ASTRO01.7.4 E481 correction. No exact test
  count, duration, or unconfirmed embedded build/CDC/physical result is claimed.
- ASTRO01.7.4 E478/E479 consolidation is complete (`docs/ASTRO01_7_4_SLEW_AND_TRACK_ANALYSIS.md`
  §23, `docs/ASTRO01_AUDIT.md` K.3.16): the lifecycle synchronization is coherent; no
  genuine mechanical safety blocker remains, so the migration analysis may proceed. The
  residual theoretical fault-ordering race (§23.4) is documented, non-blocking, and does not
  gate protocol migration.

---

## 18. E482–E487 refinements (owner-directed)

### 18.1 `max_continuous_dps` — capability ownership

The existing profile parameters and constraints relevant to a continuous-velocity ceiling:

| Quantity | Value (NRM-HA / BFT / Monturita) | Role |
|---|---|---|
| `max_slew_dps` | 6.0 / 4.0 / 10.0 | finite (SpreadCycle) slew ceiling, **not** continuous |
| `full_step_deg`, `gear_ratio` | 0.9/300, 1.8/500, 1.8/4 | mechanical scale |
| generator pulse budget | 20 000 Hz (`GEN_NORMAL_PULSE_HZ`) | pulse feasibility only |
| coarsest-MRES continuous ceiling (derived) | ~30 / ~36 / ~4500 dps | pulse feasibility bound, **not** a safe operating value |
| `MOTORS_MOVE_AXIS_MAX_DPS` | 2.0 (global) | experimental MoveAxis functional limit |
| `MOTORS_MOVE_AXIS_MRES_DPS` | 3.0 (global) | experimental MoveAxis dimensioning |
| StealthChop admissible velocity | **unapproved** (audit G.2) | the actual continuous-mode constraint |

**Conclusion:** no existing approved profile parameter defines a *mechanical maximum
continuous velocity*. The pulse-budget ceiling (~30/36/4500 dps) is a pulse-generation
feasibility bound and does **not** guarantee reliable motor operation (StealthChop and
thermal limits are unapproved). `max_slew_dps` is the finite/SpreadCycle ceiling. The
MoveAxis values (2.0 / 3.0) are experimental and MoveAxis-specific.

**Owner decision required** — exact alternatives:

1. **New per-profile field `max_continuous_dps`** with a conservative initial value. The
   most defensible conservative value is bounded by the MoveAxis functional limit (2.0 dps)
   — it covers every currently-admitted continuous velocity (tracking ~0.004, guide ≤ 1.0,
   MoveAxis ≤ 2.0) without asserting an unproven StealthChop ceiling. Consequence: a new
   profile field (smallest), values owner-approved per profile.
2. **Global constant `MOTORS_MAX_CONTINUOUS_DPS = 2.0`** (reuse the MoveAxis functional
   limit). Consequence: conflates the MoveAxis functional limit with the general continuous
   ceiling; rejected as a semantic confusion (§16.3).
3. **Derive from the pulse budget at MRES 2** (~30/36/4500 dps). Consequence: not
   conservative; assumes pulse feasibility ⇒ reliable motor operation (forbidden here); the
   ceiling would be essentially unbounded relative to real use.

Recommendation: **(1)** — a per-profile field, initial value 2.0 dps pending physical
StealthChop evidence (G.2), so the ceiling is conservative and later relaxed only with
owner-approved measurement. No value is written into any profile here.

**Resolution (owner-confirmed, ASTRO01.7.5.2):** option **(1)** is adopted with a
per-profile `MountProfile.max_continuous_dps` field set to **2.5 deg/s** for NRM-HA, BFT and
Monturita. The field is profile-owned and independently configurable (no shared global
constant, no runtime config command, no persistence). It is experimental and not a
physically validated maximum safe velocity; final per-profile values come from physical
bench evidence. `max_continuous_dps` now has an authoritative source for v3 CAPS.

### 18.2 E482 — atomic TRACKING_START admission (confirmed defect in the proposed sequence)

The proposed `motors_continuous_start(max_exp, true, 0, 0)` +
`motors_continuous_set_base(ra, dec)` is **not** atomic: `motors_continuous_start` marks
`s_continuous_active`, applies MRES/chopper and publishes TRACKING **before** the base
velocity is validated by `motors_continuous_set_base` (`motors_motion_task.c:658-715` vs
`motors_continuous_apply` `:337-379`). An ordinary invalid base velocity would therefore
leave a session established with base = 0 — a side effect from a rejected candidate,
violating E456/D22.

`motors_slew_and_track` already avoids this: `tracking_params_valid` validates the complete
tracking candidate before any side effect (`motors_motion_task.c:1001-1014`), and
`tracking_establish` then reuses it. The minimal TRACKING_START entry point is the
finite-free analog:

```
MotorResultCode motors_tracking_start(float ra_dps, float dec_dps,
                                      float max_expected_dps, uint32_t operation_id);
```

— validate the complete candidate (dimensioning + D22 base velocities) before any side
effect, establish the maintained session atomically, and record the principal `operation_id`
(D33). It is not assembled in the handler from two independently admitted calls.

**TRACKING_UPDATE:** `motors_continuous_set_base` refuses outside an admitted session but
does **not** refuse during an active finite operation (`motors_active_op`), so a stale
`s_continuous_active` during a slew could publish a base velocity over the running
trajectory (the §9/E472 D28 gap). The v3 TRACKING_UPDATE path needs the same TRACKING-state
guard as E472 (refuse while `motors_active_op`).

### 18.3 E483 — coherent mechanical STATE snapshot

The existing `motors_current_state()` (`motors_current_state.c:27-40`) already reads both
generator snapshots, copies `motors_state` under `motors_state_lock`, and derives
`ra_steps`/`dec_steps`/`guiding` from the generator `executed`/`guide_active`. It is the
single source for positions, reference state and combined guide activity.

The v3 STATE additionally needs, without a second authority:

- `tracking_maintained` = `s_continuous_maintained`, `move_axis_*_active` =
  `s_manual_*_dps != 0` — guarded by `motors_control_lock`.
- `pulse_guide_ra/dec_active` = per-axis `gen_axis_snapshot_t.guide_active` — already in the
  generator snapshot.
- `at_home` = exact `position_valid && ra_canonical == 0 && dec_canonical == 0` (E373).
- reference velocity (E370/E376) = the **admitted commanded** velocity: finite → signed
  cruise reference; REST/PARKED/ERROR/fine → 0; TRACKING → effective `B+M+P`. The legacy
  `motors_state.ra_speed` mixes slew/manual/base and is **not** a coherent source.

Minimal synchronization: one `motors_state_snapshot()` accessor that reads the generator
snapshots, then `motors_state` + lifecycle under `motors_state_lock`, then the continuous
components under `motors_control_lock`, fills a plain struct, and returns; the handler
serializes **after** releasing the locks (no critical section across serialization, no new
telemetry cache). `control_lock` is always taken before/independently of `state_lock`
(consistent with existing ownership); no lock inversion.

### 18.4 E484 — renewal scheduling (analysis correction, applied in §8)

`MOVE_AXIS_RENEW` is one wire request carrying both per-axis ids and returning both
outcomes; no two transport requests. The ~100 ms gateway timer + `reqMu` serialization is
sufficient under normal contention (short CSV round-trips ≪ 250 ms). No second scheduler;
the lifetime is not increased to conceal contention; safe expiry removes only the affected
axis and the gateway re-establishes via `MOVE_AXIS`. §8 now reflects this.

### 18.5 E485 — astronomical constants vs mechanical capabilities (analysis correction, applied in §1.3)

`siderealDps`/`lunarTrackingDps`/`solarTrackingDps` are astronomical reference rates and
belong to the Go astronomy layer — they stay. Only the duplicated mechanical fallbacks
(MoveAxis `0.005`/`1.0`, `supportedMicrosteps`, hardcoded slew profiles) are removed in
favor of v3 CAPS. Astronomical authority is not moved back into the firmware.

### 18.6 E486 — replay guarantees (analysis correction, applied in §7)

The absolute monotonic deadline is **not** the no-double-renewal guarantee — re-execution
at a later instant computes a later deadline. The guarantee is duplicate recognition plus
complete cached-response replay without re-execution. The v3 cacheable set is all 14 write
commands (including `MOVE_AXIS_RENEW`, `CONFIG_LIMITS`, `TRACKING_UPDATE`), reusing the
existing 8-slot ring — no second replay cache.

### 18.7 E487 — logical session replacement

The session-replacement invalidation point is the DTR-deassert teardown:
`proto_on_conn(false)` (`main/proto/proto_init.c:12-23`) already calls
`proto_session_reset()`; the missing wiring is the co-located
`motors_invalidate_move_axis_authorizations()` (E467) on the same event. The other paths —
transport reconnect (`proto_on_conn(true)` → `proto_frame_reset()`), a new HANDSHAKE
(`proto_session_mark_handshake()`), and reboot — either follow a deassert (already
invalidated) or clear all RAM state. A repeated successful handshake on the same session is
**not** a replacement and must not invalidate. Ordinary communication loss (D02/D03) does
not invalidate (authorizations expire by their own deadline); only a genuine logical
session replacement does. `motors_invalidate_move_axis_authorizations` has no failure path
(it clears the renewable manual components unconditionally), but the reconciliation must
still observe the invalidation result via STATE rather than assume success; no global
communication watchdog is introduced.

### 18.8 Coordinated activation (refined)

7.5.2 (firmware) and 7.5.3 (Go client) may be implemented and tested in **separate
increments** on the coordinated branch (each compiles and unit-tests independently against
the frozen v3 contract). The **operational cutover** (7.5.5) is a single coordinated
deployment that must have the 7.6 Go astronomical consumers ready — no deployed
intermediate checkpoint removes GOTO/HOME/DestinationSideOfPier. There is no dual v2/v3
dispatch; the C astronomy is preserved (AST-000) until 7.7 removes it after validation.
Implementation, integration testing, and operational deployment are distinct: code may
exist on the branch without being deployed.

### 18.9 ASTRO01.7.4 prerequisite (source-grounded conclusion)

The E478/E479 consolidation is complete and non-blocking. Source evidence
(`docs/ASTRO01_7_4_SLEW_AND_TRACK_ANALYSIS.md` §23, `docs/ASTRO01_AUDIT.md` K.3.16):

- Lifecycle (`s_operation_id`/`s_positioning_completed`/`s_termination_reason`) guarded by
  `motors_state_lock`; pending intent and `motors_active_op` by `motors_admission_lock`;
  continuous components by the control mutex; lock order is consistent.
- An ordinary termination cannot overwrite FAULT (`motors_mark_termination_reason` is
  first-wins; `motors_stop` does not mark on error/idle).
- A fault-invalidated operation cannot establish stale tracking (the coordinator consumes
  pending intent only under `active && pending`, and a fault clears `active`).

The residual race — the fault re-check at `motors_motion_task.c:1071` not being atomic with
`lifecycle_set_operation` at `:1085` — can reset `termination_reason` to NONE only if a
concurrent generator fault latches **and** records FAULT in the sub-microsecond window
between the two; even then the fault stays observable via `s_hardware_fault` and
`status == ERROR`, and no stale tracking is established. It cannot violate movement safety
(the generator is inhibited by the fault and both axes rest), and it does not block the
MOUNT v3 lifecycle contract (`termination_reason` is a deferred wire field; the safety
authority is `state == ERROR`). No concrete blocker remains; no production change is
proposed (KISS/YAGNI).

### 18.10 E488/E489 — mechanical-profile checkpoint corrections (ASTRO01.7.5.2)

**E488 — continuous-velocity semantics (comment corrected).** `MountProfile.max_continuous_dps`
is the **maximum admitted continuous velocity**, bounding the absolute value of each approved
D22 combination (`B`, `B+M`, `B+P`, `B+M+P`) independently on both axes — it is **not** a bound
on the dimensioning input `max_expected_dps`. The dimensioning input may exceed this ceiling
(e.g. the 3.0 deg/s MoveAxis sizing speed vs the 2.5 deg/s ceiling) to reserve
pulse-generation capacity margin; the two are independent concepts. The `mount_profile.h`
comment now states this, and the existing 3.0 deg/s dimensioning parameter is not rejected on
account of the 2.5 deg/s ceiling. This distinction must be preserved when the MOUNT v3
continuous admission is implemented.

**E489 — host profile snapshot layout (ctypes struct corrected).** The C
`ProfileSnapshot` (`test/host/host_main.c`) gained `float max_continuous_dps` after
`max_slew_dps`; the mirroring Python `ctypes.Structure` in `test/host/test_profile_validate.py`
was missing the field, misaligning every following field. `("max_continuous_dps", C.c_float)`
is now inserted in the exact field order; no snapshot mechanism is duplicated.

**Physical-evidence clarification.** The owner previously bench-tested several different
stepper motors in StealthChop; some were unstable at or below ~3 deg/s while others exceeded
it. The 2.5 deg/s experimental per-profile value is based on that favorable prior experience,
but the current StepperOnline 0.9° motors have **not** yet undergone those bench tests. The
2.5 deg/s configuration is preserved; no runtime configuration, automatic chopper switching,
StallGuard monitoring or additional acceleration mechanism is introduced. The ceiling is
**not** described as production-enforced or CAPS-exposed until the corresponding MOUNT v3
implementation exists.

