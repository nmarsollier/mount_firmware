# PROTO01 — Internal mount wire protocol: technical specification

**Status:** consolidated baseline for owner approval, not authorization to modify motion contracts.

**Repositories:** `~/Dev/mount_firmware` and `~/Dev/mount_panel` (verify actual paths; owner also referred to `/Dev/mount_panel`). Both repositories are in scope. Gateway documentation references this document.

**Common rules.** Framing, grammar, handshake shape, request identity and
idempotency, line size, parser, precision, session lifecycle and the common
result codes `0–4` are normative in
**[`PROTO01_COMMON.md`](PROTO01_COMMON.md)** and are not repeated here (§3, §4,
§7, §9, §10, §11, §12 and the common codes in §8 point to it). This document
defines the mount-specific catalog, enums, domain result codes, domain
semantics, migration and tests.

## 1. Scope and governance

Read CLAUDE.md in both repositories and PRODUCT_AND_ARCHITECTURE.md. Owner decisions and approved contracts take precedence over implementation and tests. Report conflicts before implementing.

Replace internal mount JSON with restricted positional CSV over USB CDC. Preserve REF02 and MA05: one generator, Q28.36, cache-safe GPTimer, canonical 256, 20,000 pulses/s per axis, fixed MRES and chopper per session, MoveAxis ±2 deg/s without ramps, experimental MRES sizing at 3 deg/s, exact mechanical HOME, Slew policies, STOP, guiding, tracking, geometry and per-profile NVS limits. MA06 and MA08 remain out of scope. No new tasks, queues, motion subsystems or serialization frameworks. External Alpaca and web JSON remain; EAF/FAN/AMB accessory JSON remains. Firmware owns capabilities and limits.

## 2. Coordinated migration and compatibility

Audit actual consumers including accessory detection before changing shared transport. Work from stable checkpoints on coordinated branches; no dual mount protocol or build flag. Preserve request/response with one outstanding request, no unsolicited push, no application CRC over USB CDC. Validate version and mount identity before Connected=true. No legacy mount auto-fallback. No commit or flash without owner approval.

The revised audit reports atomic site triple, two-axis guiding and MoveAxis updates; no gateway consumer combines CONFIG groups or TRACKING with MoveAxis. The explicit split is an intentional, approved contract change. Serialize the entire read-modify-write sequence for individual site/guide setters under existing gateway synchronization, not just each wire request. One serial connection does not imply one HTTP caller. Verify persistence failure semantics; do not claim transactional NVS without evidence.

## 3. Unified message grammar

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §1. Not repeated here.

---

## 4. Handshake

Shape, field order, `proto` equality comparison, the gateway `Connected` gate, and
failed/malformed-handshake authorization revocation (cache preserved) are defined
in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §2. Mount-specific field values:

| Field | Value |
|---|---|
| `proto` | `2` |
| `device_type` | `0` (mount) |
| `device_id` | profile id (`nrm-ha`/`bft`/`monturita`) — the only identity |
| `firmware_version` | `0.1.0` |
| `boot_id` | decimal uint32 |

Example (compatible, id 1, proto 2, NRM-HA):

```
0,1,2\n            →  0,1,0,2,0,nrm-ha,0.1.0,383890973\n
```

Example (incompatible):

```
0,1,1\n            →  0,1,3,2\n
```

---

## 5. Command catalog (E157)

Every command has a fixed arity. Arity below is the number of fields after the
`cmd,id` prefix (request) or after `cmd,id,result` (success response).

| # | Command | Request args | Success args | Notes |
|---|---|---|---|---|
| 0 | HANDSHAKE | 1 (`client_proto`) | 5 | §4; failure carries `proto` |
| 1 | CAPABILITIES | 0 | 27 | §5.2 |
| 2 | STATE | 0 | 27 | §5.3 |
| 3 | CONFIG_GET | 0 | 7 | §5.4 |
| 4 | CONFIG_SITE | 3 | 1 | §5.5 |
| 5 | CONFIG_GUIDE | 2 | 1 | §5.6 |
| 6 | CONFIG_UTC | 1 | 1 | §5.7 |
| 7 | TRACKING | 1 | 0 | §5.8 |
| 8 | MOVE_AXIS | 2 | 0 | §5.9 |
| 9 | MOVE_AXIS_BOTH | 2 | 0 | §5.10 |
| 10 | STOP | 1 | 0 | §5.11 |
| 11 | GOTO | 4 | 0 | §5.12 |
| 12 | GUIDE | 2 | 0 | §5.13 |
| 13 | HOME | 0 | 0 | §5.14 |
| 14 | PARK | 0 | 0 | §5.14 |
| 15 | UNPARK | 0 | 0 | §5.14 |
| 16 | SYNC | 2 (`ra,dec`) | — | §5.15 (always rejects) |
| 17 | RESET | 0 | 0 | §5.16 |
| 18 | MOVE | 3 | 0 | §5.17 |
| 19 | LIMITS | 1 | 0 | §5.18 |
| 20 | QUERY_SIDE | 2 | 1 | §5.19 |

On failure every command responds `<cmd>,<id>,<result>` with no success fields
(except HANDSHAKE, which adds `proto` on `result=3`).

### 5.1 `0 HANDSHAKE` — see §4

### 5.2 `1 CAPABILITIES` (read)

Request: `1,<id>`

Response (success): `1,<id>,0,` then, in order:

`<name>,<geometry>,<gear_ratio>,<full_step_deg>,<canonical_microsteps>,<slew0>,<slew1>,<slew2>,<slew3>,<move0>,<move1>,<move2>,<move3>,<move4>,<move_max>,<accel_dps2>,<decel_dps2>,<gentle_distance_deg>,<ra_hard_min>,<ra_hard_max>,<dec_hard_min>,<dec_hard_max>,<ra_def_min>,<ra_def_max>,<dec_def_min>,<dec_def_max>,<flags>`

- `name` — display name (text; `NRM-HA` / `BFT` / `Monturita`).
- `geometry` — §6.2. `gear_ratio`, `full_step_deg` — float, 4 decimals.
- `canonical_microsteps` — uint (256, `AXIS_CANONICAL_MICROSTEPS`; the internal
  position unit, not the physical driver resolution).
- `slew0..3` — the four slew speed ceilings (deg/s, 6 decimals).
- `move0..4` — the five predefined MoveAxis speeds (2x/8x/32x/128x/256x sidereal,
  6 decimals). Interface options only; the continuous range is `move_max`.
- `move_max` — `MOTORS_MOVE_AXIS_MAX_DPS` (2.0, 6 decimals). The true MoveAxis
  limit; the gateway advertises Alpaca `AxisRates` from this.
- `accel_dps2`, `decel_dps2` — float, 4 decimals.
- `gentle_distance_deg` — float, 4 decimals.
- `ra_hard_*`, `dec_hard_*`, `ra_def_*`, `dec_def_*` — mechanical and default
  limits (deg, 4 decimals).
- `flags` — a bitfield of the boolean capabilities, LSB first: bit 0 `guide`,
  1 `home`, 2 `park`, 3 `unpark`, 4 `move_axis`, 5 `slew`, 6 `tracking`, 7 `sync`
  (always 0 — deferred), 8 `meridian_flip`.

Identity (`device_type`, `device_id`, `firmware_version`, `boot_id`) is in the
handshake and is not repeated here. `name` is the only display field kept in
CAPABILITIES. The former `axes` (`["ra","dec"]`) and `tracking_modes` lists are
**removed**: the axis enum (§6.6) is fixed at exactly RA/DEC, and the tracking
modes are the fixed enum (§6.4); the gateway does not consume either list.

### 5.3 `2 STATE` (read)

Request: `2,<id>`

Response (success): `2,<id>,0,` then, in order:

`<state>,<tracking>,<boot_id>,<ra_steps>,<dec_steps>,<ra_axis_deg>,<dec_axis_deg>,<ra>,<dec>,<lst>,<pier_side>,<ra_speed_dps>,<dec_speed_dps>,<microsteps>,<guiding>,<guide_truncated>,<at_home>,<at_park>,<position_uncertain>,<power>,<time_valid>,<ra_min>,<ra_max>,<dec_min>,<dec_max>,<config_rev>,<uptime_ms>`

- `state` — §6.3. `tracking` — §6.4. `pier_side` — §6.5.
- `boot_id` — **decimal uint32** (same representation everywhere; E148). Present in
  STATE so the gateway can detect a restart on every poll without re-handshaking.
- `ra_steps`, `dec_steps` — int64 canonical steps (exact).
- `ra_axis_deg`, `dec_axis_deg`, `ra`, `dec`, `lst` — float, 6 decimals (§11).
- `ra_speed_dps`, `dec_speed_dps` — float, 6 decimals. Preserved **commanded**
  velocity telemetry; not verified instantaneous signed velocity (MA06 is deferred).
- `microsteps` — uint (active physical driver resolution, 2..128).
- `guiding`, `guide_truncated`, `at_home`, `at_park`, `position_uncertain`, `power`,
  `time_valid` — `0`/`1`.
- `ra_min/ra_max/dec_min/dec_max` — float, 4 decimals (operational limits).
- `config_rev` — uint. `uptime_ms` — uint64.

### 5.4 `3 CONFIG_GET` (read)

Request: `3,<id>`

Response (success): `3,<id>,0,<config_rev>,<lat>,<lon>,<elevation>,<guide_rate_ra>,<guide_rate_dec>,<utc>`

- `lat`, `lon` — float, 6 decimals. `elevation` — int (no range enforced).
- `guide_rate_ra`, `guide_rate_dec` — float, 6 decimals, [0,1].
- `utc` — text, ISO-8601 `YYYY-MM-DDTHH:MM:SSZ` (safe ASCII; §10.3).

### 5.5 `4 CONFIG_SITE` (write)

Request: `4,<id>,<lat>,<lon>,<elevation>`

Response (success): `4,<id>,0,<config_rev>`

Writes the site atomically (all three fields, all-or-nothing). Replaces the old
per-field site write; the gateway's single-field setters become read-modify-write.
`lat` ∈ [-90,90], `lon` ∈ [-180,180].

### 5.6 `5 CONFIG_GUIDE` (write)

Request: `5,<id>,<guide_rate_ra>,<guide_rate_dec>`

Response (success): `5,<id>,0,<config_rev>`

Writes both guide rates atomically against the active resolution (rejects if either
is outside [0,1] — `OUT_OF_RANGE` — or incompatible with the committed resolution —
`GUIDE_RATE_TOO_HIGH`). A value of `0` means "guiding disabled for that axis".

### 5.7 `6 CONFIG_UTC` (write)

Request: `6,<id>,<utc>`

Response (success): `6,<id>,0,<utc>`

`utc` is applied (sets the system clock, marks `time_valid`) but **not persisted**.
The response returns the current clock the firmware now holds, so the gateway can
confirm the clock. `config_rev` is incremented on a successful UTC write, unchanged
from the JSON protocol (decision 5).

### 5.8 `7 TRACKING` (write)

Request: `7,<id>,<mode>` (`mode` §6.4)

Response: `7,<id>,0`

### 5.9 `8 MOVE_AXIS` (write, single axis)

Request: `8,<id>,<axis>,<dps>` (`axis` §6.6; `dps` signed float,
`|dps| ≤ MOTORS_MOVE_AXIS_MAX_DPS` = 2.0, decimal grammar in §10; `0` stops that axis, leaving
the other axis's rate unchanged)

Response: `8,<id>,0`

### 5.10 `9 MOVE_AXIS_BOTH` (write, both axes atomically)

Request: `9,<id>,<ra_dps>,<dec_dps>`

Response: `9,<id>,0`

Atomic both-axis update; a value outside ±2.0 rejects the whole request (never
clamps). `(0,0)` stops the manual session and restores the saved tracking. This is
one of the combined atomicities the gateway relies on.

### 5.11 `10 STOP`

Request: `10,<id>,<scope>` (`scope`: 0 = all, 1 = manual)

Response: `10,<id>,0`

`all` stops every motion including tracking; `manual` stops the manual session and
restores the saved tracking.

### 5.12 `11 GOTO`

Request: `11,<id>,<ra>,<dec>,<speed>,<side>`

- `ra` hours [0,24), `dec` deg [-90,90], `speed` 1..4, `side` §6.7 (0 = auto).

Response: `11,<id>,0`

Rejected without a valid clock (`TIME_NOT_SYNCED`), when no axis solution exists
(`TARGET_UNREACHABLE`), or when an explicit side is invalid on a fork
(`MERIDIAN_FLIP_UNSUPPORTED`).

### 5.13 `12 GUIDE`

Request: `12,<id>,<direction>,<duration_ms>` (`direction` §6.8; `duration_ms`
1..30000)

Response: `12,<id>,0`

Rejected outside READY/TRACKING (`NOT_READY`), with `duration_ms` outside
1..30000 (`DURATION_OUT_OF_RANGE`), or toward an axis whose guide rate is zero
(`GUIDE_RATE_ZERO`).

### 5.14 `13 HOME`, `14 PARK`, `15 UNPARK`

Request: `13,<id>`, `14,<id>`, `15,<id>` — Response: same with `,0`.

### 5.15 `16 SYNC`

Request: `16,<id>,<ra>,<dec>` — always `16,<id>,22` (`SYNC_UNSUPPORTED`; deferred feature).
The gateway never issues it and maps Alpaca `Sync` to `NotImplemented`.

### 5.16 `17 RESET`

Request: `17,<id>` — Response: `17,<id>,0` (then the firmware reboots ~200 ms later).

### 5.17 `18 MOVE`

Request: `18,<id>,<axis>,<degrees>,<speed>` — relative finite move on one axis.

- `axis` §6.6; `degrees` nonzero signed float (deg); `speed` 1..4.

Response: `18,<id>,0` (rejects `degrees == 0` with `DEGREES_ZERO`).

### 5.18 `19 LIMITS`

Request: `19,<id>,<param>` (`param` §6.9) — Response: `19,<id>,0`.

### 5.19 `20 QUERY_SIDE`

Request: `20,<id>,<ra>,<dec>` — Response (success): `20,<id>,0,<side>` (`side` §6.5,
never `unknown`). Read-only prediction; no motion. On a fork it is rejected
(`MERIDIAN_FLIP_UNSUPPORTED`); without a valid clock it returns `TIME_NOT_SYNCED`;
with no axis solution it returns `TARGET_UNREACHABLE`.

### 5.20 Exact examples

```
# HANDSHAKE (compatible):      0,1,2\n            →  0,1,0,2,0,nrm-ha,0.1.0,383890973\n
# HANDSHAKE (incompatible):    0,1,1\n            →  0,1,3,2\n
# STATE (tracking + sidereal): 2,2\n              →  2,2,0,2,1,383890973,123456789,-987654321,-12.345000,45.670000,5.500000,-33.400000,3.141500,0,0.004178,0.000000,128,0,0,0,0,0,1,1,-100.0000,100.0000,-150.0000,150.0000,3,123456\n
# CONFIG_SITE (write site):    4,3,-32.890800,-68.827200,750\n  →  4,3,0,4\n
# MOVE_AXIS_BOTH (joystick):   9,4,0.534793,-0.133698\n  →  9,4,0\n
# GOTO without a clock:        11,5,5.500000,-33.400000,3,0\n  →  11,5,10\n
```

---

## 6. Stable numeric enumerations

Wire-stable, independent of any internal C enum numbering. A change to an internal
enum must not change the wire value.

### 6.1 device_type
Common enumeration (PROTO01_COMMON §3): `0` mount, `1` accessory. The mount
reports `0`.

### 6.2 geometry
`0` german, `1` fork.

### 6.3 state
`0` ready, `1` slewing, `2` tracking, `3` parked, `4` error.

### 6.4 tracking
`0` none, `1` sidereal, `2` lunar, `3` solar.

### 6.5 pier_side
`0` east, `1` west, `2` unknown (fork, or no settled side).

### 6.6 axis
`0` ra, `1` dec.

### 6.7 GOTO side
`0` auto, `1` east, `2` west.

### 6.8 guide direction
`0` north, `1` south, `2` east, `3` west.

### 6.9 LIMITS param
`0` set_home, `1` set_ra_left, `2` set_ra_right, `3` set_dec_left, `4` set_dec_right,
`5` clear_limits.

### 6.10 STOP scope
`0` all, `1` manual.

---

## 7. Request identity and idempotency

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §4 (bounded idempotency
cache, complete-response replay, lookup/collision precedence, rejected-action
caching, handshake-before-replay, no auto-retry). Mount-specific scope: the ten
action handlers — STOP(10), GOTO(11), GUIDE(12), HOME(13), PARK(14), UNPARK(15),
SYNC(16), RESET(17), MOVE(18), LIMITS(19) — are cached; reads and
CONFIG/TRACKING/MOVE_AXIS writes are not.

---

## 8. Result codes (E150)

One authoritative catalog. `0` = success. All nonzero values are stable and are
mapped to Alpaca errors and human-readable messages **in the gateway**; the
human-readable text is never transmitted.

Common codes `0–4` (`OK`, `INVALID_REQUEST`, `HANDSHAKE_REQUIRED`,
`INCOMPATIBLE_PROTOCOL`, `INTERNAL`) are defined in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §10. **Discrepancy to resolve before
execution:** the mount firmware does not yet use `4 INTERNAL` — it maps its
internal failures (e.g. "Stop failed") to `13 ERROR_STATE`
(`main/proto/proto_csv.c` `proto_mount_result_code`). Adopting `4` is a
firmware change, not a wire-shape change. Mount-domain codes:

| Code | Name | Meaning |
|---|---|---|
| 10 | TIME_NOT_SYNCED | GOTO/QUERY_SIDE without a valid clock |
| 11 | TARGET_UNREACHABLE | no valid axis solution (goto / side-of-pier) |
| 12 | MERIDIAN_FLIP_UNSUPPORTED | explicit goto side, or pier-side query, on a fork (no pier side) |
| 13 | ERROR_STATE | mount in unrecoverable error (motor fault / no power) |
| 14 | NOT_READY | PulseGuide outside READY/TRACKING, or motors not ready |
| 15 | GUIDE_RATE_ZERO | PulseGuide toward an axis whose guide rate is zero |
| 16 | DURATION_OUT_OF_RANGE | guide `duration_ms` outside 1..30000 |
| 17 | DEGREES_ZERO | `MOVE` with zero degrees |
| 18 | OUT_OF_RANGE | a well-formed field value outside its documented range, or a requested motion exceeding a mechanical limit (rate, RA, DEC, lat, lon, guide rate, invalid UTC, guide crossing a limit/pole) |
| 19 | PARKED | operation refused while parked |
| 20 | BUSY | mount busy with another operation |
| 21 | INVALID_AXIS | axis not RA(0)/DEC(1) |
| 22 | SYNC_UNSUPPORTED | sync is deferred / rejected |
| 23 | GUIDE_RATE_TOO_HIGH | guide-rate pair incompatible with the active resolution |

Parsing failures collapse to `INVALID_REQUEST` (1) — the gateway is a single client
and needs no per-parse-cause distinction. Domain errors (10–23) are preserved and
map to Alpaca (`ErrInvalidValue` for value errors, `ErrNotImplemented` for
`SYNC_UNSUPPORTED`/`MERIDIAN_FLIP_UNSUPPORTED`, `ErrNotConnected` for
`HANDSHAKE_REQUIRED`). Raw internal enums (`MotorResultCode`, `MountResult`
strings) are never serialized; there is no extra translation layer.

**Unrecoverable `cmd`/`id`.** When `cmd` and `id` are both parseable, a bad line
answers `<cmd>,<id>,1`. When either cannot be recovered, the firmware answers the
uncorrelated sentinel `0,0,1`; the gateway treats `id=0` responses as protocol
errors and discards them (it never correlates against id 0). No misleading
correlation identifier is generated.

---

## 9. Maximum line size

`PROTO_MAX_LINE = 512` and checked serialization are defined in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §5. Mount text bounds (decoded):
`name`/`device_id` ≤ 16, `firmware_version` ≤ 32, `utc` ≤ 40. The
CAPABILITIES/STATE worst-case budgets (≈ 250 / ≈ 240 bytes) are unchanged and
stay under half of `PROTO_MAX_LINE`.

---

## 10. Parser

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §6: framing, numeric/boolean/
empty-field grammar, the 24-byte inclusive numeric bound, percent-encoding, strict
UTF-8, control bytes, incomplete-line timeout, error correlation, and checked
serialization. Not repeated here.

---

## 11. Numeric precision

Precision rules (exact int64 steps, fixed-decimal float serialization) are in
[`PROTO01_COMMON.md`](PROTO01_COMMON.md) §7. The per-field decimal counts are
stated in §5 (six decimals for angles/speeds/rates/coordinates/LST; four for
gear/full-step/limits/accel-decel).

Celestial RA and LST are periodic with period 24 h and are normalised to
`[0, 24)`; a stored value of `24.0` is emitted as `0.0` so the wire never
carries the out-of-range boundary. This normalisation is mount-specific and does
not apply to mechanical counters or axis angles, which are transmitted exactly.


---

## 12. Session lifecycle and recovery

Defined in [`PROTO01_COMMON.md`](PROTO01_COMMON.md) §8: `handshake_done`,
DTR-deassert teardown, reconnect, failed-handshake authorization revocation
(cache preserved), `HANDSHAKE_REQUIRED`, `boot_id` restart detection, stale
responses, and gateway invalidation. Not repeated here.

---

## 13. Migration strategy (E155, E158)

- **No build flag** and no dual JSON/CSV protocol. The migration lives on a
  dedicated `proto01` branch, branched from the current MA05 checkpoint.
- Firmware, gateway and tests migrate in coordinated, reviewable steps; the final
  build contains exactly one wire protocol and no compatibility layer.
- The external Alpaca REST and web JSON interfaces are unchanged; only the internal
  USB wire protocol changes.
- The gateway keeps the three accessory firmwares on their existing JSON protocol;
  the mount connection uses CSV. The shared `internal/proto` transport gains a CSV
  framing path; the accessories keep the JSON path (out of scope).
- After migration the gateway's mount client reads typed CSV fields instead of
  `encoding/json` structs; the firmware's JSON parser and length framing are removed.

### Implementation checklist (after approval)

**Firmware (`mount_firmware`):** CSV framing, parser/serializer, dispatch, numeric
ids and result codes, handshake + versioning, host + CDC tests, remove JSON.

**Gateway (`mount_panel`):** CSV transport and client, handshake on connect and
reconnect, compatibility validation, typed requests/responses, numeric error
mapping, `boot_id` restart detection (invalidate stale state), updated caps/state
models, advertise the true MoveAxis range through Alpaca `AxisRates` as `[0, move_max]`
(nonnegative magnitude bounds; MoveAxis accepts signed rates within ±`move_max`), expose
the five sidereal presets (2x/8x/32x/128x/256x) from `move0..4`, tests. The
firmware remains authoritative for capabilities, mechanical parameters and limits
— no hardcoded per-profile values in the gateway.

Remove from the gateway the stale `MountCaps`/`SlewRamp` fields the firmware no
longer sends — `slew_microsteps`, `caps.pier_side`, `slew.min_speed_dps`,
`slew.short_distance_deg`, `slew.gentle_max_dps`, `slew.accel_distance_deg`,
`slew.decel_distance_deg` — and the hardcoded `Microsteps = 64` display value
(`internal/mount/status.go`), which the firmware now reports dynamically as
`state.microsteps`.

Validation: build and test both repos, then an end-to-end CDC run between the new
firmware and the new Go client. Report changes separately per repository. No commit
without owner approval.

---

## 14. Validation plan

Convert the existing CDC tests and add parser cases:

- Every command, success and rejection.
- Wrong field count, empty/extra fields, unknown command, unknown enum.
- Overflow, `NaN`/`inf`, embedded NUL, malformed percent-encoding.
- CR/CRLF, truncated line, line > `PROTO_MAX_LINE`.
- Fragmented reads (one field split), several lines in one read, recovery after an
  invalid line.
- Correlation by `id`; unrecoverable `id`; handshake mismatch; reconnect; firmware
  reset; stale pending response; `HANDSHAKE_REQUIRED` before handshake.
- Numeric precision round-trips and the RA 24 h boundary.
- Functional equivalence to the old protocol (MoveAxis 2 deg/s, exact HOME, STOP,
  tracking, PulseGuide, GoTo, PARK, limits, chopper, per-profile limits).

Existing JSON tests to convert: `test_capabilities.py`, `test_state.py`,
`test_cfg.py`, `test_csv.py`, `test_man.py`, `test_got*.py`, `test_mer.py`,
`test_prk.py`, `test_ref.py`, `test_stp.py`, `test_trk*.py`, `test_val.py`,
`test_move_axis_continuous.py`, `test_phd_calibration.py`,
`test_position_diagnostic.py`. Coverage is not dropped. The CDC suite keeps the
HOME-preservation rules from the project `CLAUDE.md` unchanged.

### Gateway protocol unit tests (mandatory)

Extend the existing `mount_panel` unit suite (`internal/*_test.go`). Existing
command-level coverage is limited to `DestinationSideOfPier`
(`internal/mountproto/query_test.go`); the migration extends it to the whole §5
catalog. Reuse the existing `fakePort` (`internal/proto/client_test.go`) and
`scriptedPort` (`internal/mountproto/query_test.go`) patterns and the
`go.bug.st/serial.Port` interface. No mocking framework, no dependency-injection
rework, no test-only interfaces, no firmware emulator, no hardware, no coverage
targets.

**Transport (`internal/proto`).** CSV line framing: a `Read` is never a message
boundary (lines split across reads), several complete lines in one read, the exact
`PROTO_MAX_LINE` boundary, over-long lines rejected, malformed lines (embedded NUL,
stray `\r`, bad numeric field) rejected, resync to the next LF. A `Write` returning
`n < len` with `err == nil` is a transport failure, never silently accepted (E161).
Timeout, context cancellation, disconnect, and blocked-write interruption all
surface as distinct transport errors — never as a fabricated device response (E160).
Duplicate and stale responses: a second response for an already-satisfied request is
dropped without blocking the reader (E159); a response for an unknown or completed
id is discarded. Correlation is keyed on **both** `cmd` and `id`: a response whose
`id` matches but whose `cmd` differs is never delivered to that request. Concurrent
callers are serialised (one request in flight) with correct id allocation.

**Wire contract (`internal/mountproto`).** Table-driven tests for every command in
§5. Expected wire bytes are literal strings derived from this specification, never
produced by the production encoder. Each case asserts the exact request line and
decodes the response: fixed arity, field order, types, numeric ranges (sign,
overflow and boundary values), enum values, booleans, precision (six/four decimals)
and result codes (0 and every applicable §8 code). Separate cases for truncated and
malformed responses.

**Session lifecycle (`internal/mount`, `internal/mountproto`).** Handshake success;
`INCOMPATIBLE_PROTOCOL` (and the reported `proto`); incorrect `device_type`/
`device_id`; a command before a successful handshake (`HANDSHAKE_REQUIRED`);
disconnect; reconnect (fresh handshake); firmware restart detected via a changed
`boot_id` (stale state invalidated); stale pending response discarded. Alpaca must
not report `Connected` without a valid protocol session (E162): physical port open ≠
valid session ≠ Alpaca Connected. Motion commands are never auto-retried after an
ambiguous timeout.

**Functional translation (`internal/mount`, `internal/alpaca_mount`).** Capability
flags → Alpaca `can*`; the continuous MoveAxis range advertised as `[0, move_max]`
(nonnegative magnitude bounds; MoveAxis accepts signed rates within ±`move_max`),
not from the presets (E163); the five manual presets
(2x/8x/32x/128x/256x) as options; active `microsteps` from `state.microsteps` (not a
hardcoded constant); German vs fork geometry (pier side, meridian flip, fork
pier-side `unknown`); numeric result codes mapped to Alpaca error numbers.
Concurrent single-field site/guide setters serialise their read-modify-write;
`MOVE_AXIS_BOTH`, `CONFIG_SITE` and `CONFIG_GUIDE` stay atomic.

**Accessory regression (`internal/eafproto`).** The EAF/FAN/AMB devices keep their
JSON protocol. Their detection, framing, request correlation and error handling must
pass unchanged after the mount switches to CSV; the shared transport must not regress
`eafproto`. Preserve the existing JSON accessory tests and add a guard that the CSV
mount path and the JSON accessory path do not interfere.

**Review findings (verified against the current gateway, fixed in this migration).**

- **E159** — `internal/proto/client.go` `dispatch` uses a blocking `ch <- body` on a
  buffered-1 channel; a duplicate response for the same id blocks the reader.
- **E160** — `failAll` fabricates `{"ok":false,"error":…}` and delivers it as a
  device response; `mountproto.request` then surfaces a transport failure as a
  device `*Error`.
- **E161** — `RoundTrip` ignores the `n` returned by `port.Write`; a short write
  corrupts the frame silently.
- **E162** — the gateway treats "serial port open + capabilities read" as connected;
  no handshake/version/identity gate separates the three states.
- **E163** — `alpaca_mount/properties.go:247` derives `AxisRates` from
  `move_axis_speeds_dps` (≈0.008…1.07) instead of the continuous limit
  `move_max` (±2.0).

**Run and report.** `go test ./internal/...` and `go test -race ./internal/...` must
pass, and the full unit suite plus the project build run on the appropriate platform
commands. The `test/alpaca` integration suite stays separate (build tag
`integration`, real hardware). Record exact results and any platform restrictions;
set no coverage percentage targets.

---



## 15. Approved decisions (resolved)

The PROTO01 specification is approved with the following decisions, all final:

1. **Protocol version** — initial CSV protocol version `2` (the JSON revision is `1`).
2. **Command and result catalog** — the §5 command ids and §8 result codes are approved, verified against existing domain behavior during implementation.
3. **CONFIG/CONTROL split** — the explicit command split (§5.4–§5.10) is approved; no consumer combines CONFIG groups or TRACKING with MoveAxis.
4. **Redundant lists removed** — `axes` and `tracking_modes` are removed from CAPABILITIES; the axis (§6.6) and tracking (§6.4) enums are authoritative.
5. **UTC `config_rev`** — preserved: `CONFIG_UTC` increments `config_rev` on success, unchanged from the JSON protocol.
6. **SYNC** — the `ra,dec` request arguments are preserved, and SYNC remains rejected with `SYNC_UNSUPPORTED`.
7. **Precision and cap** — six-decimal coordinate serialization and `PROTO_MAX_LINE = 512` (§9, §11).
8. **Idempotency** — collision rejection (cached id with a different command or arguments → `INVALID_REQUEST`) and no automatic ambiguous motion retries (§7).
9. **Accessories** — the EAF/FAN/AMB JSON protocols are preserved unchanged (§13).
10. **Gateway tests** — all gateway unit test requirements in §14 are mandatory.

No open owner decisions remain. Implementation-time verifications (not decisions):
exact per-command result codes and error precedence, TinyUSB/Go
disconnect/session semantics, and text bounds are covered by §14's tests.

## 16. Acceptance and reporting

Build three firmware profiles; run host/CDC suites; build and test mount_panel including accessory regressions and concurrent site/guide setters. Exercise real Go client against CDC, incompatible versions, reset/reconnect, malformed/fragmented/oversized lines, stale responses, same-ID collisions, unknown outcomes after timeout, signed elevation and uint64 boundaries, precision and periodic wrap. Preserve permanent motion regression coverage. Report exact results and commands per repository; measure message lengths, code and buffer reductions. No changing tolerances or product rules to pass tests.

Update this specification in place after owner decisions. Consolidate architectural decisions in PRODUCT_AND_ARCHITECTURE.md without duplicating wire catalog. Remove temporary report only after consolidation. Do not start MA06 or MA08. No commit or flash without owner authorization.
