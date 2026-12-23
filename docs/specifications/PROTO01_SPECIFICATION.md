# PROTO01 — Internal mount wire protocol: technical specification (MOUNT v6)

**Status:** normative MOUNT v6 contract (`proto = 6`). Consolidated from the approved
MOUNT v4 target in `docs/audit/ASTRO01_AUDIT.md` Part I (D27–D37) and the committed firmware
implementation in `main/proto/`, plus the MOUNT v6 Fine/High extension (MA10 CP4): the effective
Fine/High velocity and resolution capabilities and the derived symmetric acceleration on CAPS, the
selected startup policy, active configuration, limited target and instantaneous executed velocity on
STATE, and the new `SELECT_CONFIG` command. Historical decisions remain in
`docs/audit/ASTRO01_AUDIT.md`; this document is the device specification, not the decision
trail.

**Repositories:** `~/Dev/mount_firmware` (C) and `~/Dev/mount_panel` (Go gateway). The
gateway keeps a byte-for-byte snapshot at `mount_panel/docs/reference/proto01/mount/`.

**Common rules.** Framing, grammar, handshake shape, request identity and idempotency,
line size, parser, precision, session lifecycle and the common result codes `0–4` are
normative in **[`PROTO01_COMMON.md`](PROTO01_COMMON.md)** and are not repeated here
(§3, §4, §7, §8, §9, §10, §11, §12 point to it). This document
defines the mount-specific v6 catalog, enums, domain result codes, domain semantics,
migration and tests.

## 1. Scope and governance

Read CLAUDE.md in both repositories, `docs/PRODUCT_AND_ARCHITECTURE.md` and
`docs/audit/ASTRO01_AUDIT.md` Part I. Owner decisions and approved contracts take precedence over
implementation and tests. Report conflicts before implementing.

The mount wire protocol is restricted positional CSV over USB CDC. It exposes the
mechanical control surface only: absolute finite positioning, one unified continuous
velocity mechanism (base + manual + timed correction), renewable MoveAxis authorization,
timed corrections, STOP, SET HOME, PARK/UNPARK, explicit operational limits, RESET and a
coherent STATE snapshot. Astronomical calculation (site, time, sidereal time, equatorial↔
mechanical conversion, GOTO planning, side-of-pier, tracking rates, guide directions) is
gateway-owned (D06/D07/D08/D34); the firmware owns physical characteristics, mechanical
limits, velocity ceilings, motion execution and the mechanical reference.

## 2. Coordinated migration and compatibility

MOUNT v6 (`proto = 6`) adds the Fine/High surface to MOUNT v5: a 16-field CAPS (effective Fine/High
velocity + resolution, derived acceleration; the obsolete `max_slew_dps`/`max_continuous_dps`/
`decel_dps2`/`max_manual_dps` fields are removed), a 24-field STATE (selected policy, active
configuration, limited target and instantaneous executed velocity) and the `SELECT_CONFIG` command.
MOUNT v5
(`proto = 5`) in turn added the static `max_manual_dps` CAPS field to MOUNT v4, which replaced
MOUNT v3 with a renumbered 17-command catalog (id 6 unified TRACKING, id 7 retired). No build flag,
no dual dispatch, no permanent compatibility layer; the handshake rejects incompatible versions with
`INCOMPATIBLE_PROTOCOL`. The three accessory firmwares (EAF/FAN/AMB) keep their own protocols
unchanged (D37). The firmware speaks v6 only; the gateway client migrates on the coordinated
branch and is not
operationally deployed until the coordinated activation increment (ASTRO01.7.6) — no
intermediate deployment removes GOTO/HOME/tracking/DestinationSideOfPier functionality,
and the firmware C astronomy is preserved (AST-000) until its validated Go replacement is
operational. The `mount_panel` production integration (CP6) is implemented and the gateway speaks
v6; the MOUNT v5 gateway is historical.

## 3. Unified message grammar

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §1. Not repeated here.

---

## 4. Handshake

Shape, field order, `proto` equality comparison, the gateway `Connected` gate, and
failed/malformed-handshake authorization revocation (cache preserved) are defined in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §2. Mount-specific field values:

| Field | Value |
|---|---|
| `proto` | `6` |
| `device_type` | `0` (mount) |
| `device_id` | profile id (`H300`/`bft`/`monturita`) — the only identity |
| `firmware_version` | `0.1.0` |
| `boot_id` | decimal uint32 |

Example (compatible, id 1, proto 6, H300):

```
0,1,6\n            →  0,1,0,6,0,H300,0.1.0,383890973\n
```

Example (incompatible):

```
0,1,3\n            →  0,1,3,6\n
```

The incompatible response carries exactly one success field — the firmware's `proto`
(`6`) — after the result code (`3`). The gateway decodes this path independently of the
success path and reports both versions on mismatch.

---

## 5. Command catalog (D27)

Every command has a fixed arity. Arity below is the number of fields after the `cmd,id`
prefix (request) or after `cmd,id,result` (success response). On failure every command
responds `<cmd>,<id>,<result>` with no success fields (except HANDSHAKE `result=3`, which
adds `proto`).

| # | Command | Request args | Success args | Notes |
|---|---|---|---|---|
| 0 | HANDSHAKE | 1 (`client_proto`) | 5 | §4; failure carries `proto` |
| 1 | CAPS | 0 | 16 | §5.2 |
| 2 | STATE | 0 | 24 | §5.3 |
| 3 | CONFIG_GET | 0 | 5 | §5.4 |
| 4 | CONFIG_LIMITS | 4 | 1 | §5.5 |
| 5 | SLEW_TO | 2 | 0 | §5.6 |
| 6 | TRACKING | 2 | 0 | §5.7 |
| 7 | — (retired) | — | — | id 7 (`TRACKING_UPDATE`) is unassigned |
| 8 | TRACKING_STOP | 0 | 0 | §5.7 |
| 9 | SLEW_AND_TRACK | 4 | 0 | §5.8 |
| 10 | MOVE_AXIS | 2 | 0 | §5.9 |
| 11 | MOVE_AXIS_RENEW | 2 | 2 | §5.10 |
| 12 | PULSE_GUIDE | 3 | 0 | §5.11 |
| 13 | STOP | 0 | 0 | §5.12 |
| 14 | SET_HOME | 0 | 0 | §5.13 |
| 15 | PARK | 0 | 0 | §5.13 |
| 16 | UNPARK | 0 | 0 | §5.13 |
| 17 | RESET | 0 | 0 | §5.13 |
| 18 | SELECT_CONFIG | 1 | 0 | §5.14 |
| 19 | STEP_CHECK | 0 | 15 | §5.15 |

### 5.1 `0 HANDSHAKE` — see §4

### 5.2 `1 CAPS` (read) — 16 fields

Request: `1,<id>`

Response (success): `1,<id>,0,` then, in order:

`<name>,<geometry>,<ra_reference_offset_deg>,<ra_hard_min>,<ra_hard_max>,<dec_hard_min>,
<dec_hard_max>,<ra_def_min>,<ra_def_max>,<dec_def_min>,<dec_def_max>,
<fine_velocity_dps>,<high_velocity_dps>,<fine_resolution_arcsec>,<high_resolution_arcsec>,
<accel_dps2>`

- `name` — display name (text; `H300` / `BFT` / `Monturita`).
- `geometry` — §6.2 (`0` german / `1` fork).
- `ra_reference_offset_deg` — float, 6 decimals (D01; the RA angle from HOME to the
  meridian, the mechanical scale the Go geometry consumes).
- `ra/dec_hard_min/max` — mechanical (hard) axis limits, float, 6 decimals.
- `ra/dec_def_min/max` — default operational limits, float, 6 decimals.
- `fine_velocity_dps`, `high_velocity_dps` — the effective continuous velocity ceiling of the
  Fine and High configurations, float, 9 decimals (the MA10 centralized capability `V_eff`, the
  minimum of the configured motor RPM and the STEP-generation budget). MoveAxis auto-selects High
  for fast motion, so `high_velocity_dps` is the effective maximum MoveAxis velocity; it is also the
  principal finite-slew velocity (the finite trajectory runs its principal phase at High, then a
  residual Fine correction when necessary).
- `fine_resolution_arcsec`, `high_resolution_arcsec` — the nominal angular resolution (arcsec/pulse)
  of each configuration, float, 6 decimals.
- `accel_dps2` — the derived symmetric acceleration magnitude (deg/s²), float, 6 decimals
  (`V_eff(High) / max_transition_time_s`), shared by finite and continuous motion.

**Excluded (internal, D31):** gear ratio, full-step angle, canonical microsteps, MRES,
chopper, pulse frequency/budget, quantization rules, slew/move speed tables, and the obsolete MA09
`max_slew_dps`/`max_continuous_dps`/`decel_dps2`/`max_manual_dps` fields. The firmware owns mechanical
capabilities; the gateway must not duplicate them. Identity (`device_type`, `device_id`,
`firmware_version`, `boot_id`) is carried by the handshake, not CAPS.

### 5.3 `2 STATE` (read) — 24 fields

Request: `2,<id>`

Response (success): `2,<id>,0,` then, in order:

`<state>,<ra_deg>,<dec_deg>,<tracking_maintained>,<move_axis_ra_active>,
<move_axis_dec_active>,<pulse_guide_ra_active>,<pulse_guide_dec_active>,<at_home>,
<position_uncertain>,<power>,<operation_id>,<positioning_completed>,<termination_reason>,
<config_rev>,<boot_id>,<ra_velocity_dps>,<dec_velocity_dps>,<selected_policy>,
<active_config>,<ra_limited_dps>,<dec_limited_dps>,<ra_exec_dps>,<dec_exec_dps>`

- `state` — §6.3. `ra_deg`, `dec_deg` — executed mechanical axis position, float, 6
  decimals (degrees; no astronomical coordinates, no canonical steps on the wire, D32).
- `tracking_maintained` — `1` when a maintained tracking session is active, `0` for
  correction-only or none (D23/D32).
- `move_axis_ra_active`, `move_axis_dec_active` — per-axis manual correction active.
- `pulse_guide_ra_active`, `pulse_guide_dec_active` — per-axis timed correction active.
- `at_home` — **exact** canonical origin (`position_valid && ra_canonical == 0 &&
  dec_canonical == 0`), no tolerance, no gateway derivation (E373).
- `position_uncertain` — reference validity. `power` — driver liveness.
- `operation_id` — uint32, the originating transaction id of the last admitted principal
  movement (D33).
- `positioning_completed` — finite positioning phase completed (E375).
- `termination_reason` — §6.5 (D33/E368/E375/E382).
- `config_rev`, `boot_id` — uint32 (config identity + reboot identity).
- `ra_velocity_dps`, `dec_velocity_dps` — the **admitted commanded velocity reference**
  (E370/E376), float, 9 decimals: finite positioning → the signed cruise reference; fine
  correction / safe stopping / REST / PARKED / ERROR → `0`; TRACKING → effective `B+M+P`.
  Never instantaneous measured velocity (MA06 deferred).
- `selected_policy` — the Fine/High **startup policy** (§6.7: `0` Fine / `1` High), set by
  SELECT_CONFIG. Distinct from the active configuration; a change never reconfigures an active
  session.
- `active_config` — the **active mechanical configuration** (§6.7: `0` Fine / `1` High /
  `2` none while at rest). The verified physical configuration in effect: it changes only when a
  configuration transition (promotion or restoration) completes, never toward a pending target.
- `ra_limited_dps`, `dec_limited_dps` — the **limited target velocity** (the saturated base+manual
  target the transition is moving toward), float, 9 decimals, signed. The **timed guide contribution
  is excluded** — this is the continuous base+manual component only, distinct from the commanded
  reference (`ra_velocity_dps`) which includes the timed guide. For finite motion it is the signed
  cruise reference. The original (unsaturated) client request is not retained or transmitted.
- `ra_exec_dps`, `dec_exec_dps` — the **instantaneous executed velocity** (the generator's current
  transition velocity), float, 9 decimals, signed. The timed guide contribution is excluded (this is
  the continuous base component). A commanded generator reference, not measured physical motor
  velocity.

The 24 fields are one coherent snapshot read under the existing locks; the gateway parses
them in one pass and never reconstructs lifecycle fields from unrelated observations.

**Excluded (D32/E360):** `tracking`, astronomical RA/DEC, LST, SideOfPier, `time_valid`,
canonical `ra_steps`/`dec_steps`, `microsteps`, `at_park`, `uptime_ms`. Operational limits
come from CONFIG_GET (§5.4).

### 5.4 `3 CONFIG_GET` (read) — 5 fields

Request: `3,<id>`

Response (success): `3,<id>,0,<config_rev>,<ra_min>,<ra_max>,<dec_min>,<dec_max>`

- `config_rev` — uint32. `ra_min/ra_max/dec_min/dec_max` — the operational (persisted,
  runtime-overridable) limits, float, 6 decimals. Site, UTC and guide-rate configuration
  are gateway-owned (D08/D34) and absent from the wire.

### 5.5 `4 CONFIG_LIMITS` (write) — 4 → 1

Request: `4,<id>,<ra_min>,<ra_max>,<dec_min>,<dec_max>`

Response (success): `4,<id>,0,<config_rev>`

Writes the complete four-limit candidate atomically: validate all fields first (finite,
`min < max`, within hard physical bounds), refuse on any invalid field, else persist to
NVS, apply and bump `config_rev`. Requires mechanical rest (REST); otherwise
`INVALID_STATE` (§C.6). The current executed position is not required to lie inside the
new limits.

### 5.6 `5 SLEW_TO` (write) — 2 → 0

Request: `5,<id>,<ra_deg>,<dec_deg>` — absolute mechanical destination in axis degrees
(signed float, 6 decimals). No speed parameter: the firmware uses the effective High capability.
Response: `5,<id>,0`. Requires REST and a valid reference (`POSITION_UNCERTAIN` otherwise).
`operation_id` = this transaction id (D33).

### 5.7 `6 TRACKING`, `8 TRACKING_STOP` (write)

- `TRACKING` `6,<id>,<ra_velocity_dps>,<dec_velocity_dps>` — the unified tracking command.
  From REST it establishes a maintained session; from TRACKING it establishes/updates the
  base velocities while preserving the admitted manual and timed components. Signed
  independent axis velocities; a maintained zero-velocity session is valid (not an implicit
  stop). The complete candidate (signed base velocities) is validated before any side
  effect. Rejected during SLEWING/PARKED/ERROR. `operation_id` = this transaction id (D33).
- `TRACKING_STOP` `8,<id>` — closes the active session (stop, confirm rest, publish REST).
  REST and PARKED are successful no-ops (PARKED preserved); SLEWING and ERROR are rejected.

### 5.8 `9 SLEW_AND_TRACK` (write) — 4 → 0

Request: `9,<id>,<ra_deg>,<dec_deg>,<ra_velocity_dps>,<dec_velocity_dps>` — absolute
finite positioning followed by maintained tracking, reusing the SLEW_TO and TRACKING
fields. Requires REST or TRACKING; rejected during SLEWING. `operation_id` = this
transaction id (D33).

### 5.9 `10 MOVE_AXIS` (write) — 2 → 0

Request: `10,<id>,<axis>,<velocity_dps>` — `axis` §6.4 (`0` RA / `1` DEC); `velocity_dps`
signed float (9 decimals), `|velocity_dps| ≤ MOTORS_MOVE_AXIS_MAX_DPS` (the functional
MoveAxis ceiling, 2.0). Requires REST or TRACKING. A nonzero velocity creates/replaces the
per-axis manual correction and its renewable authorization; zero cancels and invalidates
it. The wire `id` is the **originating authorization id** (D30): the gateway reuses it as
the `MOVE_AXIS_RENEW` argument. It becomes the principal `operation_id` only when this
MOVE_AXIS **initiates** the continuous session; a manual correction within an already-active
session does not replace the principal operation identity (D30/D33).

### 5.10 `11 MOVE_AXIS_RENEW` (write) — 2 → 2

Request: `11,<id>,<ra_authorization_id>,<dec_authorization_id>` (both uint32).

Response (success): `11,<id>,0,<ra_outcome>,<dec_outcome>` — each outcome `0` (renewed or
no renewal requested) or `13` (`INVALID_AUTHORIZATION`). The two axes are evaluated
independently; `authorization_id == 0` means "no renewal" and yields outcome `0`. A
structurally valid processed renewal always answers command-level `0`; an internal failure
answers command-level `4` (`INTERNAL`), never a per-axis `13` (E492). Renewal never
modifies velocity, never creates a correction and never establishes a session (E381). An
expired/cancelled/superseded authorization cannot be reactivated; only a fresh explicit
`MOVE_AXIS` establishes a new authorization (D24/D30).

### 5.11 `12 PULSE_GUIDE` (write) — 3 → 0

Request: `12,<id>,<axis>,<velocity_dps>,<duration_ms>` — `axis` §6.4; `velocity_dps` signed
float (9 decimals); `duration_ms` uint32, `1..30000`. Requires TRACKING (otherwise
`INVALID_STATE`); `duration_ms` outside `1..30000` is `OUT_OF_RANGE`. Replaces the prior
timed correction on that axis.

### 5.12 `13 STOP` (write) — 0 → 0

Request: `13,<id>` — Response: `13,<id>,0`. Halts all motion; no `scope` argument (the v2
`all`/`manual` distinction is folded into the command set). STOP is available even during
ERROR (DEF-05) and does not clear a latched fault.

### 5.13 `14 SET_HOME`, `15 PARK`, `16 UNPARK`, `17 RESET`

- `SET_HOME` `14,<id>` — establishes the mechanical reference from the current position;
  requires confirmed rest, no active fault, and explicit user authorization (§C.6).
  PARKED blocks SET HOME (UNPARK first). Never auto-issued; not a fault-clear.
- `PARK` `15,<id>` — Response `15,<id>,0`.
- `UNPARK` `16,<id>` — Response `16,<id>,0`; PARKED only.
- `RESET` `17,<id>` — Response `17,<id>,0` (or `17,<id>,4` if the reboot timer cannot be
  created); the firmware reboots ~200 ms later.

### 5.14 `18 SELECT_CONFIG` (write) — 1 → 0

Request: `18,<id>,<policy>` — `policy` §6.7 (`0` Fine / `1` High). Sets the continuous-motion
**startup policy**. Response `18,<id>,0`. A policy change never directly reconfigures an active
session (a selector change does not promote or restore) — it only affects the next session started
from REST. Idempotent via the cache; `policy > 1` or a non-numeric value is `INVALID_REQUEST`.

### 5.15 `19 STEP_CHECK` (read) — 15 fields

Request: `19,<id>`

Response (success): `19,<id>,0,<available>,` then, in order, for RA then DEC:

`<valid>,<elapsed_us>,<expected>,<emitted_valid>,<detected_valid>,<emitted_total>,<detected_total>`

The PCNT01 step diagnostic (see `docs/specifications/PCNT01_SPECIFICATION.md`): a read-only
cross-check of three per-axis references — emitted (generator counter A), detected (PCNT counter B)
and expected (fractional reference C) — as raw counters, with the validity state. No derived data is
transmitted; the host computes every frequency and relative error from these counters.

- `available` — enum `0`/`1`: the PCNT **physical detection** is available (profile
  `stepcheck_enabled` and PCNT init succeeded).  When `0`, the detected counters are the `−1`
  sentinel; the mathematical counters (expected/emitted) are still present.
- `valid` — enum `0` none / `1` measuring / `2` invalidated: the current evaluation-window state.
- `elapsed_us` — uint64, monotonic µs of valid measuring time.
- `expected` — float, 6 decimals, the fractional reference C (valid periods only).
- `emitted_valid`, `detected_valid` — int64, A/B over valid periods (`detected_valid` is `−1` when
  `available` is 0).
- `emitted_total`, `detected_total` — int64, absolute A/B (every motion mode, never reset;
  `detected_total` is `−1` when `available` is 0).

`expected`, `emitted_valid` and `detected_valid` are all over the same valid period, so the host's
pairwise evaluations — A−C (`emitted_valid − expected`), B−A (`detected_valid − emitted_valid`) and
B−C (`detected_valid − expected`) — are coherent; the absolute B−A across every mode is
`detected_total − emitted_total`.  The host's independent expected-frequency check uses CAPS
`fine_resolution_arcsec` (`expected_hz = |v|·3600 / res`), not the firmware's arithmetic.
`STEP_CHECK` is additive: the wire version stays 6; a client treats an old firmware's
`INVALID_REQUEST` on id 19 as "not available".

### 5.14 Exact examples

```
# HANDSHAKE (compatible):     0,1,6\n              →  0,1,0,6,0,H300,0.1.0,383890973\n
# HANDSHAKE (incompatible):   0,1,3\n              →  0,1,3,5\n
# SLEW_TO (axis degrees):     5,2,90.000000,0.000000\n  →  5,2,0\n
# SLEW_AND_TRACK:             9,3,90.000000,0.000000,0.004178074,0.000000000\n  →  9,3,0\n
# MOVE_AXIS (RA −0.5 dps):    10,4,0,-0.500000000\n  →  10,4,0\n
# MOVE_AXIS_RENEW (both ok):  11,5,4,0\n            →  11,5,0,0,0\n
# MOVE_AXIS_RENEW (ra stale): 11,6,999,0\n          →  11,6,0,13,0\n
# PULSE_GUIDE (DEC, 250 ms):  12,7,1,0.001000000,250\n  →  12,7,0\n
# STOP:                       13,8\n               →  13,8,0\n
# STEP_CHECK (available):     19,9\n               →  19,9,0,1,1,60000000,5402.4,5402,5402,5402,5402,1,60000000,0.0,0,0,0,0\n
```

---

## 6. Stable numeric enumerations

Wire-stable, independent of any internal C enum numbering. A change to an internal enum
must not change the wire value.

### 6.1 `device_type`
Common enumeration (PROTO01_COMMON §3): `0` mount, `1` accessory. The mount reports `0`.

### 6.2 `geometry`
`0` german, `1` fork.

### 6.3 `state`
`0` REST, `1` SLEWING, `2` TRACKING, `3` PARKED, `4` ERROR.

### 6.4 `axis`
`0` RA, `1` DEC.

### 6.5 `termination_reason`
`0` NONE, `1` COMPLETED, `2` STOPPED, `3` LIMIT, `4` FAULT.

### 6.6 MOVE_AXIS_RENEW outcome
Per-axis: `0` renewed (or no renewal requested), `13` INVALID_AUTHORIZATION.

### 6.7 `selected_policy` and `active_config` (MA10 Fine/High)
`selected_policy`: `0` Fine, `1` High (the startup policy; never reconfigures an active session).
`active_config`: `0` Fine, `1` High, `2` none (the active mechanical configuration). It reports High
during the principal finite-positioning trajectory, Fine during the residual finite-positioning
correction, the active continuous session's configuration while one is admitted, and `2` (none) while
at rest with no continuous session. High is a fixed-MRES hybrid configuration whose chopper mode changes
autonomously inside the TMC2209 — the wire never reports an instantaneous electrical chopper state.

---

## 7. Request identity and idempotency

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §4 (bounded idempotency cache,
complete-response replay, lookup/collision precedence, rejected-action caching,
handshake-before-replay, no auto-retry). Mount-specific scope (D27/E486): **all 14 write
commands are cached** — CONFIG_LIMITS, SLEW_TO, TRACKING, TRACKING_STOP, SLEW_AND_TRACK,
MOVE_AXIS, MOVE_AXIS_RENEW, PULSE_GUIDE, STOP, SET_HOME, PARK, UNPARK, RESET, SELECT_CONFIG. Reads
(HANDSHAKE, CAPS, STATE, CONFIG_GET) are not cached. A replayed
`MOVE_AXIS_RENEW` re-emits the recorded `(ra_outcome, dec_outcome)` without re-executing,
so a duplicate never extends a deadline a second time (E486).

---

## 8. Result codes (D36/E372/E384)

One authoritative catalog. `0` = success. All nonzero values are stable and are mapped to
Alpaca errors and human-readable messages **in the gateway**; the human-readable text is
never transmitted.

Common codes `0–4` (`OK`, `INVALID_REQUEST`, `HANDSHAKE_REQUIRED`,
`INCOMPATIBLE_PROTOCOL`, `INTERNAL`) are defined in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §10. Mount-domain codes:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | success |
| 1 | INVALID_REQUEST | malformed line, wrong arity, non-numeric/overflow/non-finite field, unknown command/enum, invalid axis value, embedded NUL, malformed escape |
| 2 | HANDSHAKE_REQUIRED | non-handshake command before a successful handshake |
| 3 | INCOMPATIBLE_PROTOCOL | handshake version mismatch |
| 4 | INTERNAL | internal failure (hardware fault, reboot-timer failure, mutex unavailable) |
| 10 | OUT_OF_RANGE | a well-formed numerical value outside its permitted operational domain (velocity ceiling, duration) |
| 11 | INVALID_STATE | required execution state not satisfied (not REST/TRACKING/PARKED as required; busy) |
| 12 | POSITION_UNCERTAIN | a movement refused because the mechanical reference is uncertain |
| 13 | INVALID_AUTHORIZATION | a renewal for an expired/cancelled/superseded/unknown authorization id |

`INVALID_REQUEST` (1) covers malformed syntax and structure; `OUT_OF_RANGE` (10) covers a
finite value outside its domain; the two are distinct and are preserved by the gateway.
`POSITION_UNCERTAIN` (12) is emitted by admission checks that read `position_uncertain`,
not by a `MotorResultCode`. Immediate acceptance (`result == 0`) is distinct from later
mechanical completion (observed via STATE `positioning_completed` / `termination_reason`).

---

## 9. Maximum line size

`PROTO_MAX_LINE = 512` and checked serialization are defined in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §5. Mount text bounds (decoded): `name`/`device_id`
≤ 16, `firmware_version` ≤ 32. The CAPS/STATE/requests worst-case payloads stay ≤ 223 bytes
(well under `PROTO_MAX_LINE`); the exact per-message budgets are tabulated in
`docs/audit/ASTRO01_AUDIT.md` §I.13.

---

## 10. Parser

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §6: framing, numeric/boolean/empty-field
grammar, the 24-byte inclusive numeric bound, percent-encoding, strict UTF-8, control bytes,
incomplete-line timeout, error correlation, and checked serialization. Not repeated here.

---

## 11. Numeric precision

Precision rules (exact integer serialization, fixed-decimal float serialization) are in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §7. Per-field decimal counts (D35/E362):

- positions (`ra_deg`, `dec_deg`) and limits — **6 decimals**;
- velocities (`ra_velocity_dps`, `dec_velocity_dps`, `ra_limited_dps`, `dec_limited_dps`,
  `ra_exec_dps`, `dec_exec_dps`, MOVE_AXIS/PULSE_GUIDE/TRACKING velocity fields) — **9 decimals**;
- acceleration (`accel_dps2`, `decel_dps2`) — **6 decimals**;
- duration — integer milliseconds.

Incoming values may carry fewer decimals; outgoing values are formatted at the declared
precision. Wire precision is distinct from internal float precision and physical accuracy.

---

## 12. Session lifecycle and recovery

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §8: `handshake_done`, DTR-deassert
teardown, reconnect, failed-handshake authorization revocation (cache preserved),
`HANDSHAKE_REQUIRED`, `boot_id` restart detection, stale responses, and gateway
invalidation. On a logical session replacement the firmware additionally invalidates the
renewable MoveAxis authorizations (selectively — base tracking and unrelated corrections
survive); the gateway reconciliation sequence is in `docs/audit/ASTRO01_AUDIT.md` §D.4. Not repeated
here.

---

## 13. Migration strategy (D37/E369)

- MOUNT v2 (ids 0–20) was replaced by MOUNT v3 (ids 0–17), MOUNT v3 by MOUNT v4 (ids 0–17,
  id 7 retired), and MOUNT v4 by MOUNT v5 (ids 0–17, id 7 retired; a sixteenth CAPS field) —
  each a breaking revision requiring coordinated firmware and gateway deployment, with no build
  flag, no dual dispatch and no compatibility layer.
- The firmware speaks v5 only; the gateway client migrates on the coordinated branch.
  Implementation (code on the branch) is distinct from operational deployment: integrated
  validation is 7.5.5, astronomical activation and the coordinated operational deployment
  are 7.6, and the obsolete C astronomy is removed only in 7.7 after the Go replacement is
  validated (AST-000).
- The external Alpaca REST and web JSON interfaces are unchanged; only the internal USB
  wire protocol changes. Accessories keep their own protocols (D37).
- Astronomical commands/fields removed from the wire (GOTO, HOME, QUERY_SIDE, tracking
  modes, site/UTC/guide configuration, relative MOVE, SYNC) become gateway-owned Go
  responsibilities; no existing Alpaca behavior is removed before its replacement is
  operational.

---

## 14. Validation plan

**Common conformance (mandatory, unchanged).** The shared framing, parser, handshake, idempotency,
session-recovery and transport conformance cases are normative in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §12 and apply unchanged: LF/CRLF/CR framing, embedded NUL,
over-long lines, incremental assembly, several lines per read, recovery after an invalid line,
incomplete-line timeout abandon, truncated-prefix correlation; every numeric width and the strict
grammar; handshake success and incompatibility (including the reported `proto`); identical replay,
cross-command and same-command-different-args collision, id `0` bypass, cache survival across a failed
handshake; `HANDSHAKE_REQUIRED` before handshake, disconnect/reconnect, `boot_id` restart detection,
stale-response discard, teardown during an in-flight handler; one outstanding request, concurrent
caller serialization, nonblocking duplicate-response discard, distinct transport errors, checked short
write, cancellation, and valid-session connectivity.

**Gateway protocol unit tests (mandatory).** The `mount_panel` client (`internal/mountproto`) is
covered by literal-wire tests (expected bytes from this specification, never the production encoder):

- **Wire contract** — all 18 commands, success and rejection, exact arity and field order, signed
  values and precision (6/9 decimals), nonfinite/malformed input, result codes
  `0/1/2/3/4/10/11/12/13`, CAPS (16 fields), STATE (24 fields) and CONFIG_GET (5 fields) decoding,
  `operation_id` identity, the originating MOVE_AXIS authorization id, combined `MOVE_AXIS_RENEW`
  outcomes (command-level `INTERNAL` vs per-axis `13`), and truncated/malformed responses.
- **Handshake** — success, `INCOMPATIBLE_PROTOCOL` (reported `proto`, genuinely different versions),
  wrong `device_type`/`device_id`, bad arity, non-numeric fields, text-bound overflow.
- **Error taxonomy** — malformed vs finite out-of-domain vs invalid-state vs uncertain-reference vs
  internal vs invalid-authorization; no firmware dynamic admission duplicated; no auto-recovery or
  expired-authorization resurrection.
- **Consumer** — maintained tracking vs manual-only continuous motion; session-bound command
  preparation; GOTO pre-validation before interrupting tracking; partial-command cache invalidation;
  coherent session/site/time observation; advancing manual UTC; JSON configuration persistence
  (atomic replacement, nullable coordinates, validation before commit, no lost update).

**Accessory regression.** The EAF/FAN/AMB protocols are unchanged and their suites must pass
unchanged. No test is weakened, no tolerance relaxed, no timeout extended to obtain a pass.

---

## 15. Approved decisions (resolved)

The MOUNT v6 catalog is approved with the decisions in `docs/audit/ASTRO01_AUDIT.md` Part I and the
B.0 register (D27–D37), all final, plus the CLEAN-CP5.3 mechanical-capability extension. Highlights:
18-command catalog (id 6 unified TRACKING, id 7 retired, id 18 SELECT_CONFIG) and 4/10–13 result codes
(D27/D36); 16-field CAPS with no gear/MRES/canonical/chopper/pulse on the wire (D31), reporting the
effective Fine/High velocity and resolution capabilities and the derived symmetric acceleration;
24-field coherent STATE with no astronomical/canonical fields (D32), plus selected policy, active
configuration, limited target and instantaneous executed velocity; explicit limits setter + SET HOME
split (D27/C.6); absolute positioning only, no relative move (D14); gateway-owned astronomy
(D06/D07/D08/D34); renewable MoveAxis authorization reusing the transaction id (D30); precision 6/9/6
+ integer ms (D35); protocol version 6. No open owner decisions remain.

---

## 16. Acceptance and reporting

Build three firmware profiles; run host/PROTO01/CDC suites; build and test the gateway
including accessory regressions. Exercise the Go client against CDC (incompatible versions,
reset/reconnect, malformed/fragmented/oversized lines, stale responses, same-ID collisions,
unknown outcomes after timeout, signed values and precision boundaries). Report exact
results and commands per repository. No changing tolerances or product rules to pass tests;
no commit or flash without owner authorization.
