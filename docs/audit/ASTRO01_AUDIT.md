# ASTRO01 — Astronomical / Mechanical Control Decoupling: Architecture Contracts

**Status:** revision 24 — **ASTRO01.2 (D01–D11), ASTRO01.3 (D12–D20), ASTRO01.4
(D21–D26), ASTRO01.5 (D27–D37 + refinements) closed**; **ASTRO01.6 foundational work
closed (Go astronomical calculations owner-validated, live migration pending)**;
**ASTRO01.7 in progress** (SlewTo generalized fine positioning complete; ASTRO01.7.2
unified continuous tracking implemented and validation-pending; ASTRO01.7.3+ deferred).

**Repositories:** `~/Dev/mount_firmware` (ESP32-S3 C) and `~/Dev/mount_panel` (Go
gateway). Reference date 2026-12-06.

**Legend:** **[Owner-approved]** (D01–D37 + owner refinements); **[Contract]**
(normative rule in `docs/PRODUCT_AND_ARCHITECTURE.md`); **[Impl]** (verified on disk);
**[Defect]** (confirmed discrepancy, Part F); **[Proposal]** (Part I, not implemented);
**[Open]** (unresolved).

> ASTRO01 is **not** `AST01` (Sync). ASTRO01 precedes MA08.

**Superseded / revised (listed only to avoid confusion):** relative positioning
(→ absolute-only, D14); exact-position flag/mode (→ fine correction, D13); manual/
guided mechanisms (→ one continuous mechanism, D15); continuation descriptors +
firmware astro tracking restoration (→ SlewAndTrack, D17); sum-of-absolute velocity
admission (→ four-combination, D22); firmware CONFIG_GUIDE (→ gateway guide rates,
D34); gateway quantization model / gear-MRES-canonical on wire (→ D31); separate
MoveAxis-cancel / GO-HOME / relative / tracking-mode commands (→ D27); the 1°
`at_home` proximity tolerance (→ exact canonical origin, E373); position-based
reconstruction of historical completion (→ `positioning_completed`, E375);
`VERSION_MISMATCH` naming (→ `INCOMPATIBLE_PROTOCOL`, E384).

---

# Part A — Historical baseline (self-contained evidence)

Pre-migration implementation inventory. The target architecture is Part B; conformance
findings are Part F.

## A.1 Architecture [Impl]

**Firmware:** `usb_cdc (TinyUSB) → proto (CSV) → mount (orchestration) → motors
(admission + coordination + GPTimer generator) → tmc (TMC2209 UART)`, with `geometry`
(sky↔axis), `motion` (units + ramp), `profiles` (build-time data).

**Gateway:** `N.I.N.A./PHD2 (HTTP) → alpaca → mountaplaca (ITelescopeV4)` and
`UI (Wails) → ui`, both `→ mount → mountproto → proto (CSV)`.

**Boundary today [Impl]:** the astronomical model lives almost entirely in the
firmware (`geometry/`, `mount/`). Go's only astronomy is `horizontal()` (alt/az
display, `internal/mount/astronomy.go:38`) plus a host-clock GMST fallback
(`astronomy.go:9-34`).

## A.2 Source references [Impl]

**Firmware geometry** — `geometry_common.c` (`geometry_gmst_hours` `:12`,
`geometry_lst` `:23`); `geometry_german.c` (`geometry_equatorial_to_axis` `:59`,
`geometry_axis_to_equatorial` `:154`, `geometry_plan_goto` `:187`);
`geometry_fork.c` (`geometry_axis_to_equatorial` `:81`,
`geometry_equatorial_to_axis` `:114`, `geometry_plan_goto` `:247`, `pole_sign` `:48`).

**Firmware mount** — `mount_coordinate_tools.c` (`context_at` `:18`,
`equatorial_to_axis` `:36`, `axis_to_equatorial` `:45`);
`mount_slew_to_coordinates.c` (`:14`); `mount_destination_side_of_pier.c` (`:14`);
`mount_get_lst.c` (`mount_unix_now` `:15`, `mount_get_lst` `:22`);
`mount_set_system_time.c` (`:119`); `mount_pulse_guide.c` (`:21`); plus `mount_home.c`,
`mount_park.c`, `mount_unpark.c`, `mount_stop.c`, `mount_move_axis.c`,
`mount_set_move_axis_speed.c`, `mount_limits.c`, `mount_settings_update.c`,
`mount_set_tracking.c`, `mount_tools.c`.

**Firmware motors/motion/profiles** — `motors.h` (`MotorsStatus`, `TrackingMode`,
`MotorsState`, `MotorResultCode`, `TRACKING_SPEED_*_DPS` `:56-58`,
`MOTORS_MAX_GUIDE_RATE_DPS` `:67`, `MOTORS_MOVE_AXIS_MAX_DPS` `:75`,
`MOTORS_MOVE_AXIS_MRES_DPS` `:83`); `motors_admission.c` (`motors_motion_admit` `:74`,
`motors_guide_admit` `:87`, `motors_stop_begin` `:36`); `motors_motion_task.c`
(`motors_motion_slew` `:223`, `motors_motion_tracking` `:437`,
`motors_motion_move_axis` `:532`, `move_axis_apply` `:475`, `motors_motion_guide`
`:614`, `coordinator_finalize` `:711`); `motors_curve.c` (Q28.36);
`motors_step_generator.c`/`_hw.c` (`GEN_EMIT_US=25`, `GEN_NORMAL_PULSE_HZ=20000`,
`GEN_TIMER_HZ=80000`); `axis_units.c` (`axis_deg_per_step` `:16`,
`axis_deg_to_steps` `:22`); `slew_ramp.c` (`slew_ramp_duration` `:21`);
`motors_microsteps.c` (`motors_microsteps_select` `:42`, `motors_steps_per_pulse`
`:28`); `mount_profile.h` + `profile_{nrm_ha,bft,monturita}.c`.

**Firmware protocol** — `proto_dispatch.c`, `proto_session.c`, `proto_line.c`/
`proto_frame.c`/`proto_csv.c`, `proto_state.c` (`:16`), `proto_capabilities.c`
(`:22`), `proto_config.c`, `proto_control.c`, `proto_action.c`, `proto_query.c`.
Wire spec: `docs/specifications/PROTO01_SPECIFICATION.md` + `docs/specifications/PROTO01_COMMON.md`.

**Gateway** — `internal/mount/astronomy.go`; `internal/mount/mount.go`; `internal/
mount/*`; `internal/mountproto/*`; `internal/mountaplaca/*`; `internal/alpaca/*`;
`internal/statecache/cache.go`; `internal/proto/*`.

## A.3 Astronomical calculation ownership (pre-migration) [Impl]

| # | Calculation | Current owner |
|---|---|---|
| 1 | Julian date | Both (C `geometry_common.c:13` double; Go `astronomy.go:9` whole sec) |
| 2 | GMST | Both (C `:12`; Go `:14`) |
| 3 | LST | Both (C `:23`+`mount_get_lst.c:22`; Go `:27` fallback) |
| 4 | UTC | C `mount_set_system_time.c:119`; Go `time.go:17`/`mount.go:595` |
| 5 | Hour angle | C only (`geometry_german.c:86-90`, `geometry_fork.c:170`) |
| 6 | Equatorial→axis | C only (`geometry_german.c:59`, `geometry_fork.c:114`) |
| 7 | Axis→equatorial | C only (`geometry_german.c:154`, `geometry_fork.c:81`) |
| 8 | Altitude/azimuth | Go only (`astronomy.go:38`) |
| 9 | German geometry | C only (`geometry_german.c`) |
| 10 | Fork geometry | C only (`geometry_fork.c`) |
| 11 | Hemisphere | C `geometry_fork.c:48`; Go `horizontal` uses lat |
| 12 | `ra_reference_offset_deg` | C `geometry_german.c:98,104,164,168` (not on wire) |
| 13 | Pier-side selection | C `mount_destination_side_of_pier.c:14`; Go delegates |
| 14 | GOTO arrival prediction | C only (`geometry_plan_goto`) |
| 15 | Tracking-rate selection | C `motors.h:56-58`+`motors_get_tracking_speed.c:9`; Go maps enum |
| 16 | Guide-direction→sign | C `mount_pulse_guide.c:44-114` |

## A.4 Mechanical movement matrix [Impl]

One shared engine: admission gate, one control mutex (`motors_stop.c:17`), GPTimer
generator, coordinator (`motors_motion_task.c:711`), degrees↔canonical scale
(`axis_units.c`), Q28.36 planner (`motors_curve.c`). MRES:
`motors_microsteps_select` (`motors_microsteps.c:42`) halves from 128 (finest) toward
2 (coarsest). Chopper: SpreadCycle above `slew.gentle_distance_deg`, else StealthChop.

| Mechanism | Entry | Speed/accel | MRES | Chopper | Completion / tracking | Comm-loss |
|---|---|---|---|---|---|---|
| GoTo/slew | `motors_slew_to_angle.c:11`→`motors_motion_slew` `:223` | slew ceiling+ramp, cap `max_slew_dps` | plan peak (`:335-354`) | distance threshold | finite; coordinator restores tracking (`:819-833`) | completes |
| Relative (MOVE) | `motors_slew_axis.c`→`motors_motion_slew(relative)` | as GoTo | plan peak | distance threshold | as GoTo | completes |
| HOME | `motors_home.c:6`→STOP then `motors_motion_slew(0,0,home=true)` | `max_slew_dps`, ramp | refine until quantum divides both (`:309-334`) | distance threshold | finite to `(0,0)` | completes |
| MoveAxis | `motors_move_axis_speed.c`→`motors_motion_move_axis` `:532` | no ramp; reject `>2.0` | once/session @3.0 dps (`:506`) | StealthChop | continuous; zero/STOP/limit restores tracking | continues |
| Tracking | `motors_start_tracking.c`→`motors_motion_tracking` `:437` | constant `TRACKING_SPEED_*`, DEC=0 | `fmax(rate+guide)` (`:159`) | StealthChop | continuous | continues |
| PulseGuide | `motors_pulse_guide.c`→`motors_motion_guide` `:614` | constant offset, no ramp | active or `fmax(guides)` | StealthChop if idle | temporal | self-expires |
| PARK | `motors_park.c:11` | none | unchanged | unchanged | stop + `PARKED`; no park move | n/a |
| UNPARK | `motors_unpark.c:11` | none | unchanged | unchanged | `PARKED`→`READY` | n/a |
| STOP | `motors_stop.c:128` | none | unchanged | unchanged | confirm rest→`READY`; clears tracking-restore | n/a |
| SET HOME | `motors_limits.c:181` | none | unchanged | unchanged | stop→rest→zero counters+re-reference+clear uncertainty | n/a |
| Limits | `motors_limits.c` `:212-286`/`:288` | none | unchanged | unchanged | stop→rest→validate→persist | n/a |

## A.5 Protocol inventory [Impl]

21 commands (IDs 0–20). Families: mechanical authority (CAPABILITIES `1`, STOP `10`,
HOME `13`, LIMITS `19`, CONFIG_GUIDE `5`); astronomical authority (CONFIG_GET `3`,
CONFIG_SITE `4`, CONFIG_UTC `6`, SYNC `16` rejected); operational intent (TRACKING `7`,
MOVE_AXIS `8`, MOVE_AXIS_BOTH `9`, GOTO `11`, GUIDE `12`, PARK `14`, UNPARK `15`,
MOVE `18`, RESET `17`); execution-state observation (HANDSHAKE `0`, STATE `2`);
redundant after migration (QUERY_SIDE `20`).

**STATE — 27 fields** (`proto_state.c:51-77`): `state`, `tracking`, `boot_id`,
`ra_steps`, `dec_steps`, `ra_axis_deg`, `dec_axis_deg`, `ra`, `dec`, `lst`,
`pier_side`, `ra_speed_dps`, `dec_speed_dps`, `microsteps`, `guiding`,
`guide_truncated`, `at_home`, `at_park`, `position_uncertain`, `power`, `time_valid`,
`ra_min/ra_max/dec_min/dec_max`, `config_rev`, `uptime_ms`.

**CONFIG_GET — 7 fields** (`proto_config.c:47-53`): `config_rev`, `lat`, `lon`,
`elevation`, `guide_rate_ra`, `guide_rate_dec`, `utc`.

**CAPABILITIES — 27 fields** (`proto_capabilities.c:35-62`): `name`, `geometry`,
`gear_ratio`, `full_step_deg`, `canonical_microsteps`, `slew0..3`, `move0..4`,
`move_max`, `accel_dps2`, `decel_dps2`, `gentle_distance_deg`, `ra_hard_min/max`,
`dec_hard_min/max`, `ra_def_min/max`, `dec_def_min/max`, `flags`.

**Field authority:** mechanical (STATE `ra_steps/dec_steps/ra_axis_deg/dec_axis_deg/
microsteps/at_home/position_uncertain/power/limits`; CAPS mechanical fields; CONFIG
guide rates); astronomical (CAPS `geometry`; CONFIG `lat/lon/elevation/utc`; STATE
`time_valid`); execution-state observation (STATE `state/tracking/at_park/guiding/
guide_truncated/boot_id/speeds/config_rev/uptime_ms`; CAPS `name`); redundant after
migration (STATE `ra/dec/lst/pier_side`); requires analysis (CAPS `flags`).

**Corrected [Impl]:** `at_park` is an interlock observation (`state==PARKED`), not
reconstructable from axis position. `ra/dec/lst/pier_side` are reconstructable once
`ra_reference_offset_deg` is exposed.

## A.6 Profile data requirements [Impl]

Missing field for gateway astronomy: `ra_reference_offset_deg` (`mount_profile.h:70`;
90/0/90 for NRM-HA/BFT/Monturita). **Documentation drift (flagged, not changed):**
master-doc IRUN/IHOLD table (`PRODUCT_AND_ARCHITECTURE.md:131` → 16/8, 14/10, 12/7)
vs profile files (`profile_nrm_ha.c:60-61` = 15/8, `profile_bft.c` = 15/10,
`profile_monturita.c` = 15/10).

## A.7 Test ownership [Impl]

Migrate-to-Go (astronomical): `test/host/test_fork.py`, `test_fork_bft.py`,
`test_fork_mount_bft.py` (geometry/sign); CDC `test_got_sites.py`, `test_got_meridian.py`,
`test_got_flip.py`, `test_mer.py`, `test_got_seq.py` (cross-meridian), `test_got.py`
(arrival), `test_guide_effect.py` (sign), `test_cfg.py` (LST); gateway
`got_meridian_test.go`, `got_sites_test.go`, `mer_test.go`, `cfg_test.go` (LST),
`got_seq_test.go`. Stays firmware (mechanical/safety/protocol): all host curve/
generator/home/microsteps/peak/tracking-res/slew/move-axis/stop/profile tests; CDC
mechanical/safety/protocol tests; `test/proto_unit/*`; gateway `internal/**/*_test.go`.

---

# Part B — Normative target architecture (D01–D37 + refinements)

## B.0 Decision register

| Id | Decision (summary) |
|---|---|
| D01 | Expose `ra_reference_offset_deg` in capabilities; firmware owns physical characteristics; no Go duplication |
| D02 | Finite move may complete after gateway loss if mechanically safe |
| D03 | Base tracking may continue after loss subject to limits/safety |
| D04 | GO HOME = gateway op via SlewTo(0,0); SET HOME exclusively firmware |
| D05 | Generalized exact positioning (refined by D13) |
| D06 | GO HOME completes without restoring tracking |
| D07 | Gateway owns intent; firmware owns deterministic execution (refined by D17) |
| D08 | Remove firmware astronomical UTC/site after migration |
| D09 | Conditional recovery during faults (refined by D25) |
| D10 | Manual-movement temporal authorization (refined by D24) |
| D11 | Classify defects per stage; MA06 deferred |
| D12 | Angular interface (degrees/dps/dps²/ms); canonical internal |
| D13 | Generalized fast positioning + fine correction; no exact flag |
| D14 | **Absolute positioning only** (revised) |
| D15 | One continuous velocity mechanism; base+manual+timed |
| D16 | Independent signed base velocities on both axes |
| D17 | SlewAndTrack composite; no per-primitive continuation descriptors |
| D18 | Global stop on limits; no auto-restore |
| D19 | Timed correction replacement; no queue |
| D20 | Movement termination; minimal session lifecycle |
| D21 | Five execution states REST/SLEWING/TRACKING/PARKED/ERROR |
| D22 | Four-combination velocity admission (B, B+M, B+P, B+M+P) |
| D23 | Tracking session lifecycle (maintained vs MoveAxis-initiated) |
| D24 | Renewable MoveAxis authorization (250 ms/100 ms experimental) |
| D25 | Fault recovery and mechanical reference authority |
| D26 | Defect scheduling per stage |
| D27 | Command inventory (18 commands; no CONFIG_GUIDE/GO-HOME/relative/fine-correction/tracking-mode/MoveAxis-cancel) |
| D28 | Explicit transitions (required-state admission; no implicit replacement) |
| D29 | `TrackingParams {ra,dec velocity, max_expected_velocity_dps}` (single dimensioning) |
| D30 | MoveAxis authorization identity (reuse transaction id; per-axis renewal) |
| D31 | CAPS: no gear/MRES/canonical/chop/pulse on wire |
| D32 | STATE snapshot (minimal; no components/astro/canonical) |
| D33 | Operation identity (`operation_id` = transaction id; termination reasons) |
| D34 | Configuration ownership (guide rates → gateway; `PULSE_GUIDE {axis, velocity_dps, duration_ms}`) |
| D35 | Precision (position 6, velocity 9, accel 6, limits 6, duration integer) |
| D36 | Minimal result codes (`INTERNAL=4`; OUT_OF_RANGE/INVALID_STATE/POSITION_UNCERTAIN/INVALID_AUTHORIZATION) |
| D37 | MOUNT protocol version 2→3; accessories unchanged |

**Owner-approved refinements:** MoveAxis-from-REST session dimensioning; exact
`at_home` (E373); `positioning_completed` STATE field (E375); accepted SlewAndTrack
observation ambiguity (E375 closure).

## B.1 Angular interface (D12/D14-revised) [Owner-approved]

Physical angular quantities at the boundary: position/displacement in degrees, velocity
in degrees/second, acceleration in degrees/second² where required, duration in
milliseconds. **Canonical integer coordinates are internal firmware detail**; the
gateway does **not** implement a quantization model (E357/D31). Firmware owns angular↔
canonical conversion, quantization, motor step angle, gear reduction, MRES, chopper,
pulse generation. **Preserve REF02 canonical position authority.**

**D14 revised — absolute positioning only [Owner-approved]:** SlewTo always receives
absolute mechanical angular destinations `{ra_deg, dec_deg}`, starting from REST. For a
relative displacement the gateway must: confirm REST → acquire a fresh executed
position → compute the absolute destination → submit SlewTo, serialized so no other
movement invalidates the position (never a stale cached position). **No** mode flags,
separate relative commands, gateway canonical calculation, or firmware relative logic.
Legacy relative functionality is preserved at the gateway/testing interface using
absolute destinations until migration.

## B.2 Primitive set [Owner-approved]

| # | Primitive | Kind |
|---|---|---|
| P1 | SlewTo | movement (finite): absolute destination, primary + fine correction |
| P2 | Tracking | movement (continuous): one velocity mechanism, base + manual + timed |
| P3 | PulseGuide | correction (component of P2): signed timed correction |
| P4 | Global STOP | control |
| P5 | SET HOME | control |
| P6 | Interlock (PARK/UNPARK) | control |

`SlewAndTrack` (D17) is a composite of P1+P2, not a new mechanism.

## B.3 SlewTo — finite positioning with fine correction (D13) [Owner-approved]

Gateway sends the absolute angular destination at highest precision; firmware performs
primary fast move → residual evaluation → fine correction → final verification, for
**all** finite moves. Fine correction is internal to SlewTo. **No speed parameter**
(E358): firmware owns finite velocity and planning policy (`max_slew_dps`, accel/decel,
chopper). Preserve REF02 + finite planner, finite accel/decel, finite chopper, MRES
reconfiguration at safe stop, no slowing to erase residual, no unbounded iterations,
limit-safe target quantization, never modify counters/SET HOME.

## B.4 Tracking — one continuous velocity mechanism (D15/D16/D29) [Owner-approved]

`TrackingParams { ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps }`.
Independent signed base velocities; a single nonnegative dimensioning value for both
axes. Firmware selects the finest MRES for the dimensioning + constraints; StealthChop;
fixed config; hot updates (TRACKING_UPDATE = two velocities only); reject incompatible
updates atomically. **Dimensioning vs admission (no double-count):** MRES sized from
`max_expected_velocity_dps` (gateway accounts for correction capacity); actual
combinations validated per D22. **MoveAxis-from-REST dimensioning:** base=0; dimension
to the maximum admitted manual velocity + timed-correction capacity; StealthChop; fixed
config. D23 lifecycle.

## B.5 Continuous velocity composition [Owner-approved]

`effective_velocity = base + manual + timed` per axis, one continuous movement, never
competing generators.

- **Base** — fixed/variable, per axis, gateway intent, firmware execution, may persist
  after loss (D03).
- **MoveAxis (manual)** — maintained correction `{axis, velocity_dps}`; may run during
  tracking, start a session from REST (base=0), ±, per axis, updated, cancelled by a
  zero velocity (which also invalidates the authorization, D30); **not during SlewTo**;
  a new valid correction replaces the prior; on end remove only its contribution.
- **PulseGuide (timed)** — `{axis, velocity_dps, duration_ms}` (D34); valid during an
  active session; rejected during global rest and SlewTo; zero base ≠ global rest.

## B.6 SlewAndTrack composite (D17) [Owner-approved]

`SlewAndTrackParams { slew: SlewToParams; tracking: TrackingParams }` — exactly the
same definitions, no duplicate fields/planner. Validate both → SlewTo (incl. fine
correction) → confirm success → revalidate safety → start tracking locally. No gateway
round trip in the transition. Unsuccessful positioning never triggers tracking.
STOP/fault/limit cancel pending tracking. GO HOME = SlewTo(0,0) without tracking.

## B.7 Global stop on limits (D18) [Owner-approved]

On a mechanical/operational limit, terminate the whole movement: stop both axes, cancel
the finite move, pending fine correction, base velocities, MoveAxis corrections/
authorizations, PulseGuide corrections, and pending SlewAndTrack continuation; report
the reason; no auto-restore. Anticipate stopping distance where the mechanism requires.
Three distinct cases (E383): (a) **rejection** of an invalid movement request (never
silently becomes a different movement); (b) **limit-safe target quantization** of an
admitted destination to a reachable position inside the domain; (c) **unexpected limit
termination** during execution → global STOP. Rejection does not cancel a prior valid
movement; reaching a limit does not imply reference loss; a manual recovery movement
from a position outside newly configured limits must stay within physical mechanical
limits and must not move farther into the prohibited domain; no automatic escape,
reference change, or recovery.

## B.8 Timed corrections (D19) [Owner-approved]

PulseGuide: independently timed signed correction per axis; a new valid request on an
axis replaces the prior (and its remaining duration); an invalid replacement preserves
the existing; axes independent; no accumulation/queue; on expiry remove only its
contribution. Firmware owns deterministic timing. Global STOP, limit termination,
fault, or explicit tracking termination cancels all corrections.

## B.9 Movement termination (D20) [Owner-approved]

Global STOP cancels all components and continuations without clearing faults or
interlocks. Normal component termination is distinct: MoveAxis zero/expiry removes the
manual correction; PulseGuide expiry removes the timed correction; zeroing base does
not necessarily end the session. Explicit tracking termination closes the whole
session. A temporary zero-velocity condition does not force MRES reconfiguration.
Minimal session-lifecycle representation per D23.

---

# Part C — Execution state, admission and termination

## C.1 Mechanical execution states (D21) [Owner-approved]

Five states: **REST, SLEWING, TRACKING, PARKED, ERROR.** TRACKING = continuous session;
SLEWING = finite movement (primary + fine correction); no separate correction states; a
MoveAxis-initiated session is TRACKING. Independent status properties distinguish
active components. Reference validity is independent of execution state. REST does not
imply movement permission. Do not publish REST before safe stop. STOP preserves
PARKED/ERROR. Mapping [Impl]: READY→REST; SLEWING(finite)→SLEWING; TRACKING→TRACKING;
SLEWING(MoveAxis)→TRACKING; PARKED→PARKED; ERROR→ERROR.

## C.2 Velocity admission (D22) [Owner-approved]

`effective = B + M + P` per axis. Validate all four reachable combinations `B`, `B+M`,
`B+P`, `B+M+P` within the admissible domain. Apply per axis. Validate the complete
candidate before accepting; atomic reject (preserve prior references, corrections,
authorizations; no reconfigure; no clamp). Preserve pulse/MRES/StealthChop/combined-
axis/limits/direction/abrupt-change/replacement-under-load validation. No continuous-
motion ramps without evidence + approval.

## C.3 Tracking session lifecycle (D23) [Owner-approved]

Maintained session stays until explicit termination/STOP/fault/limit; base may be zero
temporarily. MoveAxis-initiated session ends automatically when the last correction
ends (REST after safe stop); a surviving timed correction is preserved to completion.
Minimal internal distinction (`tracking_maintained`, D32); no separate state machine.
Explicit termination cancels the whole session.

## C.4 Motion admission (D28) [Owner-approved]

Required execution state per operation (necessary but not sufficient):

| Operation | Required state |
|---|---|
| SLEW_TO | REST |
| SLEW_AND_TRACK | REST |
| TRACKING_START | REST |
| TRACKING_UPDATE | TRACKING |
| TRACKING_STOP | TRACKING |
| MOVE_AXIS | REST or TRACKING |
| MOVE_AXIS_RENEW | any (per-axis outcome; no active session required, E381) |
| PULSE_GUIDE | TRACKING |
| STOP | any |
| SET_HOME | REST + D25 conditions (§C.6) |
| PARK | REST / SLEWING / TRACKING |
| UNPARK | PARKED |
| CONFIG_LIMITS | REST (§C.6) |
| RESET / diagnostics | any |

**Independent safety constraints always apply:** `position_uncertain` refuses all normal
movement (E348); ERROR refuses normal movement except diagnostics/STOP/D25-SET-HOME;
PARKED refuses movement; limits + D22 apply.

**No implicit replacement (D28):** to SlewTo/SlewAndTrack during an active session, the
gateway must TrackingStop → confirm REST → SlewTo. Incompatible requests rejected
(`INVALID_STATE`) without modifying the valid movement. The only automatic finite↔
continuous transition is SlewAndTrack. No queues/sequence engines.

**Transaction replay vs new identical request (E354):** a replay of the same transaction
id is idempotent (no repeat/extend/renew); a new transaction with identical parameters
is a distinct operation.

## C.5 Termination matrix (E343/E350/E366/E368/E375) [Owner-approved]

Columns: Terminated / Preserved / Auth invalidation / Continuation / State / Recovery.
`positioning_completed` (E375) accompanies `operation_id`+`termination_reason` (§C.7).

| Event | Terminated | Preserved | Auth invalidation | Continuation | State | Recovery |
|---|---|---|---|---|---|---|
| Successful SlewTo completion | finite move | n/a | none | none (SlewAndTrack consumes pending tracking) | REST | none |
| Fine-correction completion | fine phase | n/a | none | n/a (internal) | SLEWING until both done | none |
| SlewAndTrack transition | SlewTo phase | n/a | none | tracking started | TRACKING | none |
| Failed positioning / fine correction | SlewTo (abort) | none | none | pending tracking cancelled | REST / ERROR | report reason |
| MoveAxis cancellation (zero) | manual component | base + timed | that axis's auth | none | TRACKING or REST (D23) | none |
| MoveAxis authorization expiration | manual component | base + timed | (expired) | none | TRACKING or REST (D23) | none |
| PulseGuide expiration | timed component | base + manual | none | none | TRACKING or REST (D23) | none |
| Explicit tracking termination | base+manual+timed | none | all auths | none | REST (safe stop) | none |
| Correction-only session completion | (last correction removed) | n/a | any remaining | none | REST (safe stop) | none |
| Global STOP | all + continuations | fault/interlock latch | all auths | cancelled | REST / PARKED / ERROR | no latch clear |
| Unexpected limit termination | all (D18) | fault latch (if any) | all auths | cancelled | REST + limit reason | no auto-restore |
| Safety fault | all | n/a | all auths | cancelled | ERROR | explicit intervention |
| Ordinary communication loss | none | finite move, base tracking, pending SlewAndTrack, timed correction | none | none | unchanged | none |
| Communication-session replacement | manual component + auth | base tracking, timed correction (to expiry), pending SlewAndTrack, **finite move in progress (stays SLEWING)** | all auths | none | SLEWING / TRACKING / REST (D23) | reconcile (issues STOP) |

## C.6 SET HOME and CONFIG_LIMITS admission (E378) [Owner-approved]

**SET_HOME**: requires explicit user authorization; mechanical inactivity is necessary
but not sufficient. Admitted only when all hold: (a) confirmed mechanical rest; (b) **no
active electrical/driver/generator fault** (not ERROR — SET HOME must not bypass an
active safety condition); (c) explicit user-authorized operation. `position_uncertain`
does **not** block SET HOME. PARKED blocks SET HOME (UNPARK first). A latched fault
blocks SET HOME until resolved. SET HOME is not a generic fault-clear.

**CONFIG_LIMITS**: requires mechanical rest (REST). During SLEWING/TRACKING/PARKED the
request is rejected (`INVALID_STATE`). Validation: finite, `min < max`, within hard
physical bounds. The current executed position is **not** required to lie inside the new
limits (the mount may subsequently move back into the permitted domain; a motion toward
the excluded region is rejected or limit-terminated per D18/B.7). Atomic rejection on
any invalid field; persist to NVS and increment `config_rev` on success. No automatic
corrective movements or reference changes.

## C.7 Operation identity and positioning completion (D33/E375/E382) [Owner-approved]

`operation_id` = the transaction id of the last admitted principal movement (SLEW_TO,
SLEW_AND_TRACK, TRACKING_START, or MOVE_AXIS initiating a session from REST).

`positioning_completed` (boolean, E375):
- initialized **false** when a new principal operation is accepted;
- set **true** when its complete finite positioning phase succeeds (primary displacement
  + any required fine correction);
- **preserved** during subsequent tracking and when that tracking later terminates;
- **reset** only when a new principal operation replaces the observation;
- remains **false** for principal operations without a finite positioning phase.

`termination_reason` = NONE at admission; updated on termination to COMPLETED/STOPPED/
LIMIT/FAULT. Termination events update `termination_reason` but do **not** replace
`operation_id`. Queries, TRACKING_UPDATE, corrections, MOVE_AXIS_RENEW, and rejected
requests never overwrite the three fields. The triple persists until the next principal
movement admission.

**Completed-result preservation (E382):** a termination command (STOP, PARK, etc.) that
does **not** actually terminate an active principal operation must not retrospectively
change an already-completed result. Example: SlewTo id=120 completes; a later STOP
id=121 while REST leaves `operation_id=120, positioning_completed=true,
termination_reason=COMPLETED` unchanged. Historical successful completion is not
overwritten by a subsequent command or safety observation; current safety state remains
independently observable.

**Observation examples (E375):**

| Event | State | positioning_completed | termination_reason |
|---|---|---|---|
| SlewTo accepted | SLEWING | false | NONE |
| SlewTo completed | REST | true | COMPLETED |
| STOP during positioning | REST | false | STOPPED |
| Limit during positioning | REST | false | LIMIT |
| Fault during positioning | ERROR | false | FAULT |
| SlewAndTrack accepted | SLEWING | false | NONE |
| Positioning + tracking initiated | TRACKING | true | NONE |
| STOP during tracking | REST | true | STOPPED |
| Limit during tracking | REST | true | LIMIT |
| Fault during tracking | ERROR | true | FAULT |

**Positioning succeeds but tracking cannot start:** `positioning_completed` stays true;
the composite is not reported as successfully executed (never COMPLETED); the actual
execution state and failure reason are reported. `positioning_completed` proves finite
positioning success, not tracking initiation.

**Accepted observation ambiguity (E375 closure) [Owner-approved]:** the owner accepts
the remaining ambiguity between "positioning succeeded + tracking failed to start" and
"positioning succeeded + tracking started + a fault terminated it" — both may report
`positioning_completed=true, state=ERROR, termination_reason=FAULT`. Their operational
treatment is identical (positioning completed; tracking not active; mount inactive due
to fault; explicit user intervention required), so no additional STATE field, completion
flag, operation history, independent identifier, asynchronous notification or result
queue is introduced.

---

# Part D — Autonomy, authorization and recovery

## D.1 Communication-loss behaviour

| Component | Post-loss behaviour | Rule |
|---|---|---|
| Finite move (SlewTo) | completes (incl. fine correction) | D02 |
| Base tracking velocity | continues, subject to limits/safety | D03 |
| Manual correction | expires by authorization; removed | D24 |
| Timed correction | self-expires | D19 |
| SlewAndTrack pending tracking | if slew completes, tracking starts locally | D17 |

Ordinary communication loss is **not** a mechanical safety fault and does not
auto-cancel otherwise-authorized autonomous finite movement or base tracking (D25).
Firmware limits/safety stay active. No global communication watchdog; external Alpaca
client failure is out of scope.

## D.2 Renewable MoveAxis authorization (D24/D30) [Owner-approved]

Duration 250 ms, renewal 100 ms (experimental; not proven). Firmware monotonic time;
per-axis. `MoveAxis {axis, velocity_dps}` creates/replaces the authorization; zero
velocity cancels and invalidates it. `MoveAxisRenew {ra_authorization_id,
dec_authorization_id}` reuses the originating MoveAxis transaction id as the
authorization id (no independent generator); id `0` = no renewal (→ outcome `0`, not
`13`); nonzero valid → `0`; nonzero invalid/expired/cancelled/superseded → `13`. Each
axis evaluated independently; renewal never modifies velocity or creates a correction;
renewal does not require an active TRACKING state (E381). Expired/cancelled/replaced
authorizations cannot be reactivated; duplicate renewals must not extend more than once.
Invalidate on cancellation/expiration/replacement/tracking-termination/STOP/fault/limit/
session-replacement. `boot_id` alone does not identify session replacement. No watchdog,
no external-client monitoring.

## D.3 Fault recovery and mechanical reference authority (D25) [Owner-approved]

- Initial reference: mount physically at HOME; HOME = origin; reference firmware-owned.
- SET HOME only via explicit user operation; never auto. Reference validity ≠ fault
  condition; a safety fault leaves the mount inactive requiring explicit intervention;
  fault disappearance does not auto-resume. SET HOME establishes reference, not
  fault-clear, and must not bypass an active safety condition.
- **Motor power loss (E347):** [Impl] auto-READY on power return (`motors_power.c:77-91`);
  [Owner-approved D25] power return must not auto-authorize normal operation; driver
  reinit ≠ fault recovery. Resolved with DEF-01/DEF-04 in ASTRO01.7.
- Position uncertainty → refuse all normal movement (E348). Driver/generator faults →
  ERROR. PARKED → STOP does not unpark. Limit termination → global STOP, no auto-escape.
  STOP available during fault, no latch/interlock clear; diagnostics preserved; no
  auto-recovery.

## D.4 Gateway reconciliation sequence

1. Establish session + validate identity. 2. Acquire capabilities. 3. Global STOP.
4. Confirm rest. 5. Fresh mechanical snapshot. 6. Validate reference + safety.
7. Reconcile gateway state. 8. Enable permitted operations. No operable mount before
reconciliation; manual reconnect; no auto resume/GO HOME/SET HOME; GO HOME available
when permitted; firmware safe if gateway never reconnects; D02/D03 autonomy preserved.

---

# Part E — Position representability and quantization (E341/E351)

`canonical_quantum = 256 / MRES`; MRES `{128,64,32,16,8,4,2}` → quanta
`{2,4,8,16,32,64,128}`. Finest MRES 128 (quantum 2); coarsest 2 (quantum 128). Pulse
angle = `full_step_deg·3600 / (gear_ratio·MRES)` arcsec.

| MRES | quantum | NRM-HA (0.9°,300:1) | BFT (0.9°,500:1) | Monturita (1.8°,4:1) |
|---|---|---|---|---|
| 2 | 128 | 5.4″ | 3.24″ | 810″ |
| 4 | 64 | 2.7″ | 1.62″ | 405″ |
| 8 | 32 | 1.35″ | 0.81″ | 202.5″ |
| 16 | 16 | 0.675″ | 0.405″ | 101.25″ |
| 32 | 8 | 0.34″ | 0.202″ | 50.6″ |
| 64 | 4 | 0.17″ | 0.101″ | 25.3″ |
| 128 | 2 | 0.084″ | 0.0506″ | 12.7″ |

Arbitrary destination may not be exactly representable; firmware selects the closest
reachable position inside the allowed domain (fine correction), relative to the actual
executed starting coordinate. E351: limit-safe target quantization (not "clamping")
selects the closest reachable representable position inside the domain for primary +
fine correction; the current pre-quantization clamp (`motors_motion_task.c:277-284`) is
implementation, not compliance proof (impl ASTRO01.7, validation ASTRO01.8). No general
odd-destination rejection (only exact HOME rejects an unrepresentable origin). Never
falsify counters or SET HOME to conceal residual; resolution ≠ physical accuracy.

---

# Part F — Confirmed defects (E346/E353/E364/E379)

Defect ids distinct from D01–D37. **No defect is resolved merely because its target
contract is approved** — status distinguishes identified / resolution-contract-defined /
implementation-pending / implementation-completed / validation-pending /
validation-completed.

| # | Finding | Contract | Implementation [Impl] | Discrepancy | Safety | Stage (impl/validation) | Status |
|---|---|---|---|---|---|---|---|
| DEF-01 | `position_uncertain` not enforced | SAFE-002 | never checked by admission | confirmed | high | ASTRO01.7 / 1.8 | contract defined; implementation pending |
| DEF-02 | `guide_truncated` never set | FUNC-003 | only cleared (`motors_motion_task.c:695`) | confirmed | low-medium | ASTRO01.7 / 1.8 | contract defined; implementation pending |
| DEF-03 | Tracking during active MoveAxis | FUNC-004/CON-002 | `motors_motion_tracking` ignores `motors_manual_move` (`:445-455`) | confirmed | medium | ASTRO01.7 / 1.8 (obsolete via D15/D23) | obsolete through migration |
| DEF-04 | Power sensing skipped during motion | SAFE-002/003, DRV-001 | probe skipped while `motors_is_slewing()` (`runtime_loop.c:38-42`) | confirmed | high | ASTRO01.7 / 1.8 | contract defined; implementation pending (safety) |
| DEF-05 | STOP blocked during ERROR | D09/D25 | `mount_is_error()` gates STOP (`mount_stop.c:12`) | confirmed | medium | ASTRO01.7 / 1.8 | contract defined; implementation pending |
| DEF-06 | Requested (uncapped) velocity as commanded | PROTO01 §5.3 | `motors_motion_task.c:427-429` | confirmed | low-medium | ASTRO01.7 / 1.8 | contract defined; implementation pending |
| DEF-07 | `fabsf` sign loss in MoveAxis telemetry | PROTO01 §5.3 | `motors_motion_task.c:524-526` | confirmed | low-medium | ASTRO01.7 / 1.8 | contract defined; implementation pending |

**Protocol conformance (F1–F10, individual evidence):**

| # | Finding | Contract | Implementation [Impl] | Discrepancy | Classification | Stage | Validation |
|---|---|---|---|---|---|---|---|
| F1 | Idempotency collision precedence | COMMON §4 (same-id/different-args → `INVALID_REQUEST` before static range) | handlers validate range before `proto_action_admit` (GOTO `proto_action.c:107-118`, GUIDE `:149-159`, STOP `:71-77`, MOVE `:268-278`, LIMITS `:307-313`) | confirmed | defect | ASTRO01.5 (D33 replay) | proto_unit collision vector |
| F2 | Cached replay stores result byte only | COMMON §4 (complete-response replay) | ring `uint8_t result` (`proto_session.c:31-37`), replay only it (`proto_action.c:24-27`) | confirmed (latent) | defect | ASTRO01.5 | proto_unit complete-response |
| F3 | `guide_truncated` never set | = DEF-02 | = DEF-02 | = DEF-02 | alias of DEF-02 | = DEF-02 | = DEF-02 |
| F4 | Text decoder accepts ≤ bound−1 | COMMON §6.3 | `proto_csv.c:275-277` rejects the `cap`-th decoded byte | confirmed (latent) | defect | ASTRO01.5 | proto_unit boundary |
| F5 | Pier-side convention duplicated | DOM-002 | `proto_state.c:32-33` vs `geometry_german.c:162-169` | confirmed | defect | ASTRO01.5/1.6 | geometry equivalence |
| F6 | `at_home` 1° tolerance | none (target: exact canonical, E373) | `proto_state.c:34-36` (1.0° + READY) | confirmed | non-safety | ASTRO01.5 (E373) / 1.7 / 1.8 | state coherence; **contract defined, implementation + validation pending** |
| F7 | CONFIG_GET plausible UTC when unset | DOM-004 | `proto_config.c:13-18` | confirmed | non-safety | ASTRO01.6 | config test |
| F8 | STATE coherence spans two snapshots | CON-002 | position vs limits snapshots | confirmed | low-medium | ASTRO01.7 | state coherence |
| F9 | One-outstanding-request not enforced | COMMON (gateway contract) | firmware processes each line | not a defect | non-defect | n/a | n/a |
| F10 | `4 INTERNAL` unused by mount | SPEC §8 / D36 | maps to `13` (`proto_csv.c:403-467`) | confirmed | non-safety | ASTRO01.5 (D36) / 1.7 | result-code test |

**E364/E379 note:** the target uses common code `4 INTERNAL` for internal failures; the
current `13`-mapping is a confirmed defect, not a redefinition. F6's target (E373 exact
`at_home`) is an approved contract; its implementation and validation remain pending.

**Velocity telemetry (E356/E370/E376):** instantaneous generated velocity is
MA06-deferred (not a defect). Component-level telemetry is not in the target STATE
(D32). Three quantities — requested / admitted-commanded / instantaneous-generated —
only the first two are in scope (DEF-06/DEF-07).

**Critical-safety note (D26):** out-of-sequence correction of DEF-01/DEF-04 requires
explicit report + owner approval. This audit does not request any.

---

# Part G — Required validation and remaining questions

## G.1 Required validation (ASTRO01.8)

Host: fine-correction; closest-reachable-inside-domain; four-combination admission;
component replacement/expiry; D18 limit; D23 lifecycle; D24 auth; E375
`positioning_completed`. CDC: STOP-during-ERROR (DEF-05), SET HOME gating (D25/E378),
CONFIG_LIMITS-at-rest (E378), MoveAxis renewal/expiry, SlewAndTrack transition +
`positioning_completed`. Gateway: angular translation, reconciliation, renewal timing,
capability derivation. Physical/bench: start-from-rest, direction reversal, max manual
correction, base updates, expiry, timed replacement, combined corrections, under load.

## G.2 Remaining questions

1. StealthChop admissible velocity domain (physical validation input, D22).
2. Fine-correction physical feasibility for every profile/destination (D13).
3. MoveAxis authorization timing after transport measurement (D24).

---

# Part H — Roadmap

| Stage | Scope | Status |
|---|---|---|
| ASTRO01.1 | Baseline audit | done |
| ASTRO01.2 | Responsibility boundaries | done — D01–D11 |
| ASTRO01.3 | Mechanical primitives | done — D12–D20 |
| ASTRO01.4 | Execution state, safety, autonomy, recovery | done — D21–D26 |
| ASTRO01.5 | Mechanical protocol design | **done — D27–D37 + refinements (closed)** |
| ASTRO01.6 | Incremental astronomical migration | **in progress — initial increment implemented, validation pending** |
| ASTRO01.7 | Firmware mechanical changes + simplification | pending |
| ASTRO01.8 | Equivalence, safety, regression validation | pending |
| ASTRO01.9 | Consolidation and closure | pending |
| MA08 | External Tracking | after ASTRO01 |

MA07 real-sky pending (weather); MA06 deferred. **Do not advance to ASTRO01.7 before
owner review of the initial ASTRO01.6 increment.**

---

# Part I — MOUNT v3 protocol specification (approved target; final closure done)

## I.1 Principles [Owner-approved]

CSV over USB CDC; LF framing; positional fields; request `id` echo; handshake + session
identity; explicit result codes; strict decimal grammar; bounded messages ≤
`PROTO_MAX_LINE` = 512; one outstanding request; safe duplicate handling; no auto-replay
of ambiguous motion commands. MOUNT protocol version **3**; accessories (EAF/FAN/AMB)
unchanged; handshake rejects incompatible versions; no dual protocol, no permanent
compatibility layer.

## I.2 Command catalog [Owner-approved]

| ID | Command | Request (after `cmd,id`) | Success (after `cmd,id,result`) |
|---|---|---|---|
| 0 | HANDSHAKE | `client_proto` | `proto, device_type, device_id, firmware_version, boot_id` |
| 1 | CAPS | — | 15 fields (§I.6) |
| 2 | STATE | — | 18 fields (§I.7) |
| 3 | CONFIG_GET | — | `config_rev, ra_min, ra_max, dec_min, dec_max` |
| 4 | CONFIG_LIMITS | `ra_min, ra_max, dec_min, dec_max` | `config_rev` |
| 5 | SLEW_TO | `ra_deg, dec_deg` | — |
| 6 | TRACKING_START | `ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps` | — |
| 7 | TRACKING_UPDATE | `ra_velocity_dps, dec_velocity_dps` | — |
| 8 | TRACKING_STOP | — | — |
| 9 | SLEW_AND_TRACK | `ra_deg, dec_deg, ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps` | — |
| 10 | MOVE_AXIS | `axis, velocity_dps` | — |
| 11 | MOVE_AXIS_RENEW | `ra_authorization_id, dec_authorization_id` | `ra_outcome, dec_outcome` |
| 12 | PULSE_GUIDE | `axis, velocity_dps, duration_ms` | — |
| 13 | STOP | — | — |
| 14 | SET_HOME | — | — |
| 15 | PARK | — | — |
| 16 | UNPARK | — | — |
| 17 | RESET | — | — |

Every command responds `<cmd>,<id>,<result>` on failure (HANDSHAKE failure adds `proto`).

## I.3 Handshake [Owner-approved]

`0,<id>,3` → `0,<id>,0,3,0,<device_id>,<firmware_version>,<boot_id>`. Incompatible →
`0,<id>,3,3`.

## I.4 Enumerations [Owner-approved]

`device_type` 0/1; `geometry` 0 german / 1 fork; `state` 0 REST / 1 SLEWING / 2 TRACKING
/ 3 PARKED / 4 ERROR; `axis` 0 RA / 1 DEC; `termination_reason` 0 NONE / 1 COMPLETED /
2 STOPPED / 3 LIMIT / 4 FAULT; renewal outcome 0 renewed / 13 INVALID_AUTHORIZATION.

## I.5 Result codes (D36/E372/E384) [Owner-approved]

Common: `0` OK, `1` INVALID_REQUEST, `2` HANDSHAKE_REQUIRED, `3` INCOMPATIBLE_PROTOCOL,
`4` INTERNAL. Mount: `10` OUT_OF_RANGE, `11` INVALID_STATE, `12` POSITION_UNCERTAIN,
`13` INVALID_AUTHORIZATION.

**INVALID_REQUEST (1)** = malformed syntax, wrong field count, invalid field type,
unsupported enumeration, structurally invalid request. **OUT_OF_RANGE (10)** = a
well-formed numerical value outside its permitted operational domain. `11`/`12`/`13`
for their approved purposes. Immediate acceptance (result) is distinct from later
mechanical completion (observed via STATE).

## I.6 CAPS response [Owner-approved]

`1,<id>,0,<name>,<geometry>,<ra_reference_offset_deg>,<ra_hard_min>,<ra_hard_max>,
<dec_hard_min>,<dec_hard_max>,<ra_def_min>,<ra_def_max>,<dec_def_min>,<dec_def_max>,
<max_slew_dps>,<max_continuous_dps>,<accel_dps2>,<decel_dps2>`

| Field | Type | Precision | Class |
|---|---|---|---|
| `name` | text (≤16 decoded) | — | identity |
| `geometry` | enum | — | required geometry |
| `ra_reference_offset_deg` | float deg | 6 | required geometry (D01) |
| `ra_hard_min/max`, `dec_hard_min/max` | float deg | 6 | mechanical limits |
| `ra_def_min/max`, `dec_def_min/max` | float deg | 6 | default operational limits |
| `max_slew_dps` | float | 9 | max finite velocity |
| `max_continuous_dps` | float | 9 | max continuous velocity |
| `accel_dps2`, `decel_dps2` | float | 6 | accel/decel capability |

**Excluded (internal, D31):** gear ratio, full-step angle, canonical resolution, MRES,
chopper, pulse frequency, quantization rules, `slew0..3`, `move0..4`,
`gentle_distance_deg`. No gateway quantization model.

## I.7 STATE response [Owner-approved]

`2,<id>,0,<state>,<ra_deg>,<dec_deg>,<tracking_maintained>,<move_axis_ra_active>,
<move_axis_dec_active>,<pulse_guide_ra_active>,<pulse_guide_dec_active>,<at_home>,
<position_uncertain>,<power>,<operation_id>,<positioning_completed>,
<termination_reason>,<config_rev>,<boot_id>,<ra_velocity_dps>,<dec_velocity_dps>`

| Field | Meaning |
|---|---|
| `state` | enum (D21) |
| `ra_deg`, `dec_deg` | executed mechanical angular position (deg, 6 dec) |
| `tracking_maintained` | 1 = maintained session; 0 = correction-only / none (D23/D32) |
| `move_axis_ra_active`, `move_axis_dec_active` | manual correction active per axis |
| `pulse_guide_ra_active`, `pulse_guide_dec_active` | timed correction active per axis |
| `at_home` | **exact canonical origin** (E373) |
| `position_uncertain` | reference validity |
| `power` | driver liveness |
| `operation_id` | originating transaction id (D33/E368/E375/E382) |
| `positioning_completed` | finite positioning phase completed (E375) |
| `termination_reason` | enum (D33/E368/E375/E382) |
| `config_rev`, `boot_id` | config identity + reboot identity |
| `ra_velocity_dps`, `dec_velocity_dps` | **admitted commanded velocity** (E370/E376), 9 dec |

**`at_home` (E373):** `at_home = position_valid && ra_canonical==0 && dec_canonical==0`,
firmware-internal; gateway receives only the boolean. No tolerance, no gateway canonical
calculation, no angular approximation. Distinct from GO HOME success.

**`positioning_completed` (E375):** see §C.7.

**Velocity fields (E370/E376):** `ra_velocity_dps`/`dec_velocity_dps` report the
**admitted commanded velocity reference**, never instantaneous measured/generated
velocity: primary finite positioning → the admitted signed cruise-velocity planning
reference (constant); fine correction / safe stopping / REST / PARKED / ERROR → **0**;
TRACKING → effective `B+M+P`. MA06 deferred; no component-level telemetry.

**Excluded (D32/E360):** `continuous_session_active`, `at_park`, astronomical RA/DEC,
LST, SideOfPier, `time_valid`, canonical `ra_steps`/`dec_steps`, `microsteps`.
Operational limits come from CONFIG_GET.

## I.8 Configuration commands [Owner-approved]

`CONFIG_GET` → `3,<id>,0,<config_rev>,<ra_min>,<ra_max>,<dec_min>,<dec_max>`.
`CONFIG_LIMITS` `4,<id>,<ra_min>,<ra_max>,<dec_min>,<dec_max>` →
`4,<id>,0,<config_rev>`; requires REST (§C.6); atomic; validated finite, `min < max`,
within hard bounds. Site/UTC/guide-rate configuration is gateway-owned (D34) and absent.

## I.9 Movement commands [Owner-approved]

- **SLEW_TO** `5,<id>,<ra_deg>,<dec_deg>` — absolute; REST; no speed param.
- **TRACKING_START** `6,<id>,<ra_velocity_dps>,<dec_velocity_dps>,<max_expected_velocity_dps>`
  — `max_expected_velocity_dps` nonnegative, `≤ max_continuous_dps`, and
  `≥ max(|ra_velocity_dps|, |dec_velocity_dps|)`.
- **TRACKING_UPDATE** `7,<id>,<ra_velocity_dps>,<dec_velocity_dps>` — TRACKING; no session
  creation/reconfiguration; validated per D22.
- **TRACKING_STOP** `8,<id>` — TRACKING; closes the session.
- **SLEW_AND_TRACK** `9,<id>,<ra_deg>,<dec_deg>,<ra_velocity_dps>,<dec_velocity_dps>,
  <max_expected_velocity_dps>` — REST; reuses SlewTo+Tracking fields.
- **MOVE_AXIS** `10,<id>,<axis>,<velocity_dps>` — signed; REST or TRACKING; nonzero
  creates/replaces manual correction + authorization; zero cancels + invalidates.
- **MOVE_AXIS_RENEW** `11,<id>,<ra_authorization_id>,<dec_authorization_id>` →
  `11,<id>,0,<ra_outcome>,<dec_outcome>` — id 0 = no renewal (→ `0`); nonzero valid → `0`;
  nonzero invalid → `13`; per-axis independent; command-level result `0` for a
  structurally valid processed renewal; renewal never establishes a session; no active
  TRACKING state required (E381).
- **PULSE_GUIDE** `12,<id>,<axis>,<velocity_dps>,<duration_ms>` — signed; TRACKING;
  replaces the prior on that axis; `duration_ms` ∈ 1..30000.

Representative examples:

```
0,1,3                                                    → 0,1,0,3,0,nrm-ha,0.1.0,383890973
5,2,90.000000,0.000000                                   → 5,2,0
9,3,90.000000,0.000000,0.004178074,0.000000000,0.010000000 → 9,3,0
10,4,0,-0.500000000                                      → 10,4,0
11,5,4,0                                                 → 11,5,0,0,0
11,6,999,0                                               → 11,6,0,13,0
12,7,1,0.001000000,250                                   → 12,7,0
```

## I.10 Reference / interlock / maintenance [Owner-approved]

`SET_HOME` `14,<id>` (REST + §C.6); `PARK` `15,<id>`; `UNPARK` `16,<id>` (PARKED only);
`RESET` `17,<id>`.

## I.11 Operation identity and completion (D33/E368/E375/E382) [Owner-approved]

See §C.7. `operation_id` + `positioning_completed` + `termination_reason` form the
principal-operation observation. The gateway reconciles positioning success from
`positioning_completed` (not current coordinates), and tracking activity from `state`.
No operation history, async messages, result queues, or independent id generator.

## I.12 Numerical precision (D35/E362) [Owner-approved]

Position 6 dec (0.0036″); limits 6 dec; velocity 9 dec; accel 6 dec; duration integer
ms. Strict decimal grammar; no scientific notation; incoming may carry fewer decimals;
outgoing formatted at declared precision. Wire precision ≠ float conversion ≠ REF02
Q28.36 ≠ physical accuracy.

## I.13 Exact maximum message lengths (E371/E377/E380) [Owner-approved]

`payload_length = Σ(serialized field widths) + number_of_separators`. Framing overhead
(LF, optional CR, internal NUL terminator) is **excluded** and documented separately.

Field maxima (chars): cmd 1 (0–9)/2 (10–17); id/boot_id/operation_id/config_rev/
authorization_id/duration_ms u32 → 10; result 2; client_proto u32 → 10; proto (fixed
3) → 1; device_type 1; device_id (text ≤16 decoded, 3× encoded) → 48;
firmware_version (text ≤32, 3×) → 96; position/limit/ra_ref_offset (deg, 6 dec, ±180)
→ 11; velocity (9 dec, magnitude <100) → 13; accel (6 dec, magnitude <100) → 10; enums/
booleans → 1; outcome (0/13) → 2; name (text ≤16, 3×) → 48.

| Message | Payload (bytes) | | Message | Payload (bytes) |
|---|---|---|---|---|
| HANDSHAKE request | 23 | | HANDSHAKE success | 175 |
| HANDSHAKE version-mismatch | 16 | | CAPS success | 223 |
| CAPS request | 12 | | STATE success | 121 |
| STATE request | 12 | | CONFIG_GET success | 73 |
| CONFIG_GET request | 12 | | CONFIG_LIMITS success | 25 |
| CONFIG_LIMITS request | 60 | | SLEW_TO request | 36 |
| TRACKING_START request | 54 | | TRACKING_UPDATE request | 40 |
| SLEW_AND_TRACK request | 78 | | MOVE_AXIS request | 29 |
| MOVE_AXIS_RENEW request | 35 | | MOVE_AXIS_RENEW success | 21 |
| PULSE_GUIDE request | 40 | | no-arg request (cmd 8) | 12 |
| no-arg request (cmd 13–17) | 13 | | no-arg success (cmd 8) | 14 |
| no-arg success (cmd 13–17) | 15 | | error response (cmd 0–9) | 15 |
| error response (cmd 10–17) | 16 | | | |

All payloads ≤ 223 bytes, well under `PROTO_MAX_LINE = 512`. Framing overhead: +1 LF
(or +2 CRLF); the trailing NUL is internal and excluded. STATE was rechecked against its
18-field inventory (prefix 15 + fields 89 + 17 separators = 121).

## I.14 Migration (D37/E369) [Owner-approved]

Existing = MOUNT v2 (command ids conflict with v3). Do not publish an intermediate v3
layout with conflicting ids. Sequence: develop + validate gateway astronomy and firmware
mechanical changes behind the current v2 wire; then a coordinated transition to complete
v3; then remove legacy astronomical commands/fields. No permanent dual protocol, dynamic
negotiation, or compatibility adapter; incompatible version → handshake reject.
Accessories unchanged. CLEAN01 removed the obsolete JSON client.

## I.15 Protocol defect resolution (F1–F10, DEF) [Owner-approved]

| Id | Target contract | Change | Validation |
|---|---|---|---|
| F1 | collision precedence | admit before range | proto_unit |
| F2 | complete-response replay | store/replay full | proto_unit |
| F3/DEF-02 | limit truncation observable | set reason | CDC |
| F4 | full `bound` decode | fix decoder | proto_unit |
| F5 | single pier-side source | remove firmware derivation | geometry |
| F6 | `at_home` exact canonical | remove 1° tolerance (E373) | state coherence |
| F7 | no fabricated UTC | drop `utc` from target | config |
| F8 | single coherent snapshot | one `motors_current_state()` | state coherence |
| F9 | (valid) gateway contract | none | n/a |
| F10 | use `4 INTERNAL` | map internal failures to 4 | result-code |
| DEF-05 | STOP during ERROR | relax gating (no latch clear) | host/CDC |
| DEF-06 | commanded-after-cap velocity | publish admitted (capped) value | CDC |
| DEF-07 | signed telemetry | publish signed value | CDC |

No defect is implemented or validated here.

## I.16 Required validation [Owner-approved]

proto_unit; CDC (admission matrix, MoveAxis authorization lifecycle, STOP-during-ERROR,
SET HOME gating, CONFIG_LIMITS-at-rest, SlewAndTrack transition + `positioning_completed`);
gateway; Alpaca end-to-end; physical/bench.

---

# Part J — ASTRO01.6 astronomical migration plan

## J.1 Objective [Owner-approved]

Migrate astronomical calculations, geometry and high-level astronomical operation
decisions from firmware to the gateway. The gateway becomes authoritative for
astronomical interpretation and intent; firmware remains authoritative for mechanical
position, reference, movement execution and physical safety. This is a migration of
responsibilities, not a redesign of astronomical mathematics — preserve existing
conventions (normalization, signs, hemisphere, mount-specific geometry) unless a
confirmed defect requires correction.

## J.2 Astronomical implementation inventory [Impl]

| Calculation | Firmware function | Callers | Dependencies | Existing tests | Initial increment |
|---|---|---|---|---|---|
| Julian date | `geometry_gmst_hours` (inline) `geometry_common.c:13` | LST/GMST/geometry | unix seconds | host fork tests | **ported** (`julianDate`) |
| GMST | `geometry_gmst_hours` `geometry_common.c:12` | geometry, LST | unix seconds | host fork tests | **reused** (`gmstHours`) |
| LST | `geometry_lst` `geometry_common.c:23` + `mount_get_lst.c:22` | geometry, STATE | GMST + lon | host fork tests, CDC `test_cfg.py` | **ported** (`lstHours`) |
| UTC handling | `mount_set_system_time.c:119` | CONFIG_UTC, GOTO gate | libc time | CDC `test_cfg.py`, `test_got_time.py` | deferred (gateway owns UTC, D08) |
| Observer site | `mount_settings_update.c` / `mount_internal_state` | geometry context | NVS | CDC `test_cfg.py` | deferred (gateway owns site, D08) |
| Hour angle | `geometry_german.c:86-90`, `geometry_fork.c:170` | eq↔axis | LST + RA | host fork tests | **ported** (in German reverse) |
| German axis→eq | `geometry_axis_to_equatorial` `geometry_german.c:154` | STATE RA/DEC, mount tools | ref offset + LST | `test_fork.py` forward | **ported** (`germanAxisToEquatorial`) |
| German eq→axis | `geometry_equatorial_to_axis` `geometry_german.c:59` | GOTO, DestinationSideOfPier | ref offset + LST + limits | `test_fork.py` reverse/flip | **ported** (`germanEquatorialToAxis`) |
| Fork axis→eq | `geometry_axis_to_equatorial` `geometry_fork.c:81` | STATE RA/DEC | hemisphere + LST | `test_fork_bft.py` forward | **ported** (`forkAxisToEquatorial`) |
| Fork eq→axis | `geometry_equatorial_to_axis` `geometry_fork.c:114` | GOTO | slew-ramp + quantization | `test_fork_bft.py` reverse | deferred (slew-ramp model) |
| Horizontal (alt/az) | Go `horizontal` `astronomy.go:38` | Altitude/Azimuth | firmware RA/DEC/LST | none (untested) | deferred (needs tests) |
| GOTO arrival prediction | `geometry_plan_goto` (german `:187`, fork `:247`) | GOTO | slew_ramp_duration | `test_got_*` | deferred (slew-ramp model) |
| Tracking rates | `motors.h:56-58` + `motors_get_tracking_speed.c:9` | tracking | constants | `test_trk*` | deferred (gateway computes velocity) |
| Guide direction→sign | `mount_pulse_guide.c:44-114` | PulseGuide | geometry + pier side | `test_guide_effect.py`, `test_fork.py` guide | deferred (direction mapping) |
| SideOfPier | derived from `dec_axis_deg` sign (`proto_state.c:32`) | STATE | German convention | `test_mer.py` | deferred (gateway derives) |
| DestinationSideOfPier | `mount_destination_side_of_pier.c:14` + plan | QUERY_SIDE | German eq→axis + plan | `test_fork.py` destination side | deferred (with goto plan) |

## J.3 Existing Go astronomy [Impl]

`internal/mount/astronomy.go` already implements `unixToJD`, `gmstHours`, `lstHours`,
`horizontal` (alt/az). The time foundation and alt/az are present; the equatorial↔
mechanical geometry and pier-side selection were absent. The initial increment adds the
missing geometry and a fractional-precision time foundation, reusing the existing
`gmstHours` USNO formula (DRY).

## J.4 Test coverage inventory [Impl]

Migrate to Go (astronomical): `test_fork.py` (German forward/reverse/flip/policy),
`test_fork_bft.py` (fork forward/reverse/oracles), `test_fork_mount_bft.py`
(geometry/sign); CDC `test_got_sites.py`, `test_got_meridian.py`, `test_got_flip.py`,
`test_mer.py`, `test_got_seq.py` (cross-meridian), `test_got.py` (arrival),
`test_guide_effect.py` (sign), `test_cfg.py` (LST). Stay firmware: all mechanical/
safety/protocol tests (Part A.7). The initial increment ports the German forward/reverse
and fork forward oracles into Go (`geometry_test.go`).

## J.5 Meridian flip and pointing-solution ownership [Owner-approved]

- **External client (NINA/PHD2)** determines when its sequence needs a flip and requests
  the operation.
- **mount_panel** owns: astronomical interpretation of the current mechanical position,
  SideOfPier, DestinationSideOfPier, alternative pointing-solution calculation, solution
  selection, mechanical destination calculation, high-level operation coordination.
- **mount_firmware** owns: movement admission, slew execution, fine correction, tracking
  continuation (SlewAndTrack), limit enforcement, global STOP, safety.

A meridian flip is mechanically a positioning operation followed by tracking when
requested. **No** dedicated FLIP firmware command; **no** automatic meridian-flip
initiation in firmware; **no** new automatic flip policy in Go. DestinationSideOfPier and
subsequent GOTO selection must remain consistent for equivalent inputs — the existing
selection policy (asymmetric AUTO, §B.1/geometry) is preserved; the initial increment
ports it verbatim, and equivalence tests verify the Go selection matches the firmware.

## J.6 High-level operation ownership [Owner-approved]

- **GOTO** — Go computes the mechanical destination and issues SlewTo or SlewAndTrack
  (respecting the explicit REST requirement; no implicit replacement).
- **GO HOME** — Go issues `SlewTo(0,0)` without tracking; exact canonical HOME preserved;
  SET HOME is never a positioning operation.
- **Tracking** — Go computes astronomical rates → signed mechanical velocities; firmware
  executes the continuous mechanism; sidereal/lunar/solar preserved; no MA08.
- **MoveAxis** — preserve external Alpaca semantics; analyze the external-rate →
  additive-manual-correction translation; no silent semantic change.
- **PulseGuide** — Go owns guide-rate configuration and direction→sign translation;
  firmware receives signed velocity + duration; replacement and independent-axis
  preserved.
- **Sync** — remains deferred.

## J.7 Equivalence strategy [Owner-approved]

Use the current validated firmware implementation and its regression cases as the
baseline. Known discrepancies to track: UTC precision (whole-second Go vs fractional
firmware), subsecond handling, floating-point precision (firmware `float32` vs Go
`float64`), angle normalization, coordinate transforms, geometry solution selection.
Do not treat existing output as universally correct where a confirmed defect exists.
For each intentional correction: identify discrepancy, contract, change, affected tests,
expected validation. The gateway must not implement a hardware quantization model (D31);
the fork reverse and goto plan (which depend on the slew-ramp model) are deferred.

## J.8 Initial implementation increment [Implemented — validation pending]

**Scope (bounded, non-breaking):** the time foundation and the pure equatorial↔
mechanical geometry in Go, with equivalence tests. No firmware change, no protocol
change, no gateway operation change — the MOUNT v2 interface is untouched.

**Review corrections applied (E385–E397):**

- **E385/E389 — time consolidation:** `unixToJD` was replaced by the fractional
  `julianDate`; `lstHours` was consolidated to a single fractional-signature
  `lstHours(lonDeg, unixSeconds)` used by both the German and fork geometry (removing
  the duplicated `gmstHoursAt`/`lstHoursAt` and the inline GMST+longitude expressions);
  the existing `gmstHours` USNO formula is reused unchanged; the two disconnected-UI
  callers in `status.go` now pass a fractional unix instant.
- **E393 — pier-side representation:** `AxisCoordinates.PierSide` is documented as an
  output of solution selection only; the current side is always derived from the sign
  of `DecAxisDeg` (matching the firmware convention, including the `DecAxisDeg == 0`
  pole degenerate reading as east). No contradictory second source of authority.
- **E390/E391/E392 — test strengthening:** the German forward oracle tolerance was
  tightened from 2e-2 (≈1080″ RA / ≈72″ DEC, the firmware float32 integration
  tolerance) to 1e-9 (pure float64 self-consistency); fork forward to 1e-6; RA
  comparisons use a shared circular-difference helper; added deterministic mechanical
  limit-boundary (inclusive) tests, east/west longitude, reference-offset 0, HA
  ±12h antimeridian, the historical HA=-15 flip regression, and RA-normalization
  boundary cases.
- **E394 — circular RA assertions:** the two 24h/0h wraparound assertions in
  `TestRACircularDifference` now compare `raCircularDiff` against the expected 0.002 h
  with a 1e-9 tolerance (they previously compared the distance against 1e-6).
- **E395 — longitude shift:** `TestLSTLongitudeShift` compares the actual normalized LST
  against the expected `geoNormHours(zero + lon/15)` via `raCircularDiff`, and adds
  ±180° longitude wraparound cases.
- **E396 — RA limit boundaries:** `TestGermanRaLimitBoundaries` extended with
  immediately-inside and immediately-outside cases at both RA bounds (explicit side,
  no fallback), mirroring the DEC boundary test.
- **E397 — documentation consistency:** the final verification statement now lists the
  actual mount_panel changes (see below).

**Files modified / created:**

- `mount_panel/internal/mount/astronomy.go` (modified) — `julianDate` (replaces
  `unixToJD`), `lstHours` fractional signature; removed the now-unused `time` import.
- `mount_panel/internal/mount/status.go` (modified) — the two host-clock LST fallback
  callers pass `float64(time.Now().UnixNano())/1e9`.
- `mount_panel/internal/mount/geometry.go` (new) — `normalizeDeg`, `normalizeHours`,
  `germanAxisToEquatorial`, `germanEquatorialToAxis`, `forkAxisToEquatorial` (all use
  the shared `lstHours`).
- `mount_panel/internal/mount/geometry_test.go` (new) — German forward/known/flip/
  round-trip/meridian-policy/explicit-side/limit-fallback/rejection/limit-boundary/
  antimeridian/regression + fork forward oracle/known + time-foundation + longitude +
  circular-RA, using the independent USNO and vector oracles.

**Deferred (not in this increment):** goto plan (arrival compensation), fork reverse
(minimum-travel), horizontal/alt-az tests, tracking-rate and guide-direction migration —
these depend on the slew-ramp model or later increments. The firmware geometry is not
removed.

**Validation:** owner-confirmed — the owner executed the first-increment Go geometry
tests and confirmed they pass. No further claim is made beyond the owner's report; the
second increment remains pending validation.

## J.9 Remaining migration work

1. Add horizontal/alt-az equivalence tests (retained for the next increment).
2. Migrate tracking-rate and guide-direction→sign translation.
3. Wire the Go geometry into the gateway operations (GOTO, SideOfPier, DestinationSideOfPier).
4. Coordinate the MOUNT v3 transition; remove firmware astronomy (ASTRO01.7).

## J.10 Second increment — fork reverse geometry and GOTO planning [Implemented — validation pending]

**Scope (bounded, non-breaking):** the finite-slew duration estimate, fork reverse
geometry and GOTO arrival-time compensation, as pure Go functions. No firmware, protocol
or live-operation change; the MOUNT v2 interface and the firmware algorithms are
untouched.

**E386 — duration estimation:** `slewDuration` estimates the single-axis finite-slew
duration under the closed-form trapezoidal/triangular profile (constant acceleration,
zero start/end velocity), mirroring the continuous model the firmware's
`slew_ramp_duration` estimates through its tick-quantized planner. It does **not**
reproduce MRES selection, motor reduction, canonical coordinates, pulse generation,
chopper/driver configuration or REF02 execution. The two-axis duration is the max of
the two single-axis durations (the slower axis wins), matching the firmware plan. The
estimate is an arrival-time estimate, not an actual completion time (the future
generalized fine correction adds execution time; no hardware-dependent correction model
is introduced).

**Fork reverse geometry:** `forkEquatorialToAxis` ports `geometry_fork.c` reverse —
hemisphere pole sign, celestial-pole handling, alternative solutions, minimum-travel
selection with the firmware's three-level tie-break, arrival advance, and limit
admission — **without hardware quantization** (the gateway returns the unquantized
destination; the firmware performs quantization and representability admission at
execution). The tie-break tolerance is sub-arcsecond (`tieEpsDeg`); the firmware's
canonical-microstep tolerance is hardware-derived and unavailable to the gateway.

**GOTO arrival compensation:** `germanPlanGoto` (solve at request, lock the side,
estimate duration, re-solve at the arrival instant on the locked side) and
`forkPlanGoto` (the fork reverse already advances each candidate) port
`geometry_plan_goto` for both geometries. The selected solution and the arrival
destination stay consistent (the side is locked at the request instant);
DestinationSideOfPier remains expressible by the same plan function.

**Historical regression cases preserved:** the NRM-HA German flip/policy/side-lock cases
(from `test_fork.py`) and the BFT fork reverse cases (from `test_fork_bft.py`), plus the
6.65 s trapezoid slew-duration case.

**Files modified / created:**
- `mount_panel/internal/mount/geometry.go` (extended) — `SlewPlan`, `slewDuration`,
  `forkEquatorialToAxis`, `germanPlanGoto`, `forkPlanGoto`.
- `mount_panel/internal/mount/geometry_plan_test.go` (created) — duration (zero/triangle/
  trapezoid/transition/invalid/two-axis), fork reverse (poles/limits/periodicity/
  round-trip/invalid), German plan (side-lock, arrival advance, explicit-side rejection),
  fork plan.

**Review corrections (E398–E403):**
- **E398** — `noAdv` fixture now uses valid accel/decel (2/2) with zero speed, so the
  fork-reverse tests exercise the intended "no arrival compensation" rather than NaN
  durations; zero accel/decel remains physically impossible and is rejected.
- **E399** — fork pole expectations corrected: reference-pole targets map to DEC axis 0
  in both hemispheres; opposite-pole targets map to DEC axis ±180 (reachable only with
  wide limits). All four hemisphere/pole combinations are covered.
- **E400** — `validSlewPlan` added; the German and fork planners explicitly reject
  invalid planning inputs and nonfinite durations/arrival destinations instead of
  relying on NaN range comparisons. Invalid-plan regression tests added.
- **E401** — the sub-arcsecond tie-break tolerance is documented as differing from the
  firmware's canonical-microstep tolerance (only sub-arcsecond-tied costs can differ); a
  deterministic equal-cost tie-break test was added.
- **E402** — arrival compensation now has independent numerical assertions (hand-computed
  German and fork arrival RA), asymmetric accel/decel duration, and a non-polar northern
  fork reverse case.
- **E403** — geometry.go's "deferred" comment updated to reflect the implemented state.

**Deferred:** horizontal/alt-az tests, tracking-rate and guide-direction migration,
wiring into live operations, MOUNT v3 transition, firmware astronomy removal.

**Validation:** owner-confirmed — the owner executed the second-increment Go geometry
tests and confirmed they pass. No further claim is made beyond the owner's report; the
third increment remains pending validation.

## J.11 Third increment — remaining astronomical calculations [Implemented — validation pending]

**Scope (bounded, non-breaking):** horizontal-coordinate validation, astronomical
tracking rates, guide-direction translation, and SideOfPier / DestinationSideOfPier
consolidation — all pure Go functions, independent of live operations. No firmware,
protocol or live-operation change.

**E404 — geometry input validation:** added `validGeometryContext` (finite observer
coordinates, UTC instant, mechanical limits, ordered limits) and explicit validation of
finite current and arrival coordinates in `germanEquatorialToAxis`,
`forkEquatorialToAxis` and `germanPlanGoto`; the fork reverse no longer relies on
ordinary range comparisons to reject invalid arrival coordinates. Valid geometry
behavior is unchanged.

**E405 — arrival-compensation regression coverage:** added deterministic tests for a
German destination becoming unreachable by arrival compensation (explicit WEST at
HA=+10° drifts past the RA limit) and a fork candidate becoming reachable by arrival
compensation (a candidate just below ra_min advances into the domain). The sub-arcsecond
tie-break tolerance differs from the firmware's canonical-microstep tolerance; a
different selected solution may represent a substantially different mechanical position,
so no exact historical candidate-selection equivalence is claimed for sub-arcsecond-tied
costs.

**E406 — documentary consistency:** geometry.go's remaining "deferred" descriptions are
corrected; the owner-confirmed second-increment result is recorded.

**Horizontal coordinates:** the existing `horizontal` (alt/az) implementation is reused
unchanged; independent numerical tests added (zenith, cardinal azimuths, meridian
transit, celestial pole, hemispheres, and the documented azimuth/altitude conventions).

**Tracking rates:** `trackingRaRateDps` maps sidereal/lunar/solar to the signed RA rate
(reusing `siderealDps`); DEC is 0 for these fixed rates; positive RA = westward, for both
geometries and hemispheres; the electrical DIR polarity is firmware-owned.

**Guide direction:** `guideDirectionCorrection` ports `mount_pulse_guide.c` — East = −RA,
West = +RA; German North/South sign follows the DEC-axis sign (pier side); fork DEC sign
= −p·sign(sin D). Guide rates are gateway-owned; firmware owns timing/execution.

**SideOfPier / DestinationSideOfPier:** `pierSideFromDecAxis` is the pure SideOfPier
convention (DEC-axis sign; fork → −1); DestinationSideOfPier reuses `germanPlanGoto`
(no second flip algorithm). Consistency tests added.

**Historical regression cases preserved:** guide signs (German + fork, all four
hemisphere/sin-D combinations), tracking-rate constants, and the side-consistency cases.

**Files modified / created:**
- `mount_panel/internal/mount/geometry.go` (extended) — `GeometryGerman`/`GeometryFork`,
  `validGeometryContext`, `pierSideFromDecAxis`, and E404 validation.
- `mount_panel/internal/mount/tracking_rates.go` (created) — `trackingRaRateDps` +
  rate constants.
- `mount_panel/internal/mount/guide_direction.go` (created) — `guideDirectionCorrection`
  + guide direction constants.
- `mount_panel/internal/mount/horizontal_test.go` (created) — alt/az tests.
- `mount_panel/internal/mount/tracking_guide_test.go` (created) — tracking/guide/
  side-of-pier tests.
- `mount_panel/internal/mount/geometry_plan_test.go` (extended) — E405 arrival-
  compensation reachability tests.

**Review corrections (E407–E412):**
- **E407** — guide-direction tests now assert axis, success, sign and magnitude for all
  four directions across both geometries, using distinct RA/DEC guide rates (0.5/0.7);
  German pier-side and fork hemisphere/zero-axis conventions are covered.
- **E408** — horizontal tests corrected: the celestial pole azimuth is defined (≈180
  south, ≈0 north, not NaN) but numerically ill-conditioned (≈1° float error); the
  zenith azimuth is genuinely undefined (arbitrary finite value). Assertions explicitly
  reject NaN/Inf; azimuth-range and nonzero-longitude coverage added.
  **Reported discrepancy (owner review required):** `horizontal`'s pole azimuth carries
  a ~1° numerical error from ill-conditioning of the closed-form acos ratio; the
  production algorithm was not changed.
- **E409** — `germanEquatorialToAxis` and `guideDirectionCorrection` now reuse
  `pierSideFromDecAxis` as the single German pier-side convention (no duplicate
  DEC-sign derivation); DestinationSideOfPier continues to reuse `germanPlanGoto`.
- **E410** — `TestGeometryRejectsInvalidContext` added: nonfinite observer coordinates,
  UTC, limits, reversed limits, and nonfinite current coordinates are rejected by the
  German/fork/plan functions.
- **E411** — the German arrival-unreachable test now first establishes reachability
  without arrival compensation; the fork arrival-reachable test asserts the independent
  numerical expectation (≈0.06286°); the sub-arcsecond tie-break tolerance and its
  candidate-selection caveat are documented (a different selected solution can be a
  substantially different mechanical position).
- **E412** — obsolete "deferred" and "physically indistinguishable" comments corrected.

**Test corrections (E413–E415):**
- **E413** — the owner's `go test ./internal/mount/...` and `go test ./...` runs failed
  in the horizontal tests because the test fixtures had the hour-angle sign backwards
  (HA = LST − RA). Corrected `east = LST+6h` (HA −6h) and `west = LST−6h` (HA +6h) in
  `TestHorizontalCardinalAzimuths` and `TestHorizontalNonzeroLongitude`; the production
  `horizontal` function was not changed.
- **E414** — numerical assertions in `horizontal_test.go` and `tracking_guide_test.go`
  now use `isFinite` to reject NaN/Inf; guide-direction coverage completed with fork
  zero-DEC and northern-hemisphere South cases.
- **E415** — removed the unsupported "sub-`tieEpsDeg` differences occur only as exact
  float ties" statement; added `TestForkReverseTieBreakThreshold` covering equal,
  within-tolerance and beyond-tolerance candidate costs. The horizontal pole-azimuth ~1°
  numerical limitation remains an outstanding finding (production algorithm unchanged).

**Deferred:** wiring into live operations (GOTO, SideOfPier/DestinationSideOfPier,
tracking, PulseGuide commands), MOUNT v3 transition, firmware astronomy removal.

**Validation (E417):** owner-confirmed — the owner executed `go test ./internal/mount/...`
and `go test ./...` after the E413 corrections and confirmed they pass. This confirms Go
unit-test equivalence only; it is **not** hardware validation nor complete
firmware-to-gateway numerical equivalence.

**E416 (outstanding):** the horizontal pole-azimuth ~1° numerical limitation remains an
outstanding finding; the production `horizontal` algorithm is unchanged.

---

## J.12 Operational integration analysis (ASTRO01.6 → ASTRO01.7 boundary)

The foundational Go astronomical calculations are complete and owner-validated. This
section inventories which live operations can become gateway-authoritative using the
existing MOUNT v2 contract, and which require MOUNT v3.

| Operation | Current (MOUNT v2) | Reusable Go function | Missing requirement | MOUNT v2? |
|---|---|---|---|---|
| Altitude / Azimuth | Go `horizontal` (already live) | `horizontal` | — | already integrated |
| SiderealTime | `STATE.lst` (firmware) | `lstHours` | host clock + site longitude | possible, source shift |
| SideOfPier | `STATE.pier_side` (firmware) | `pierSideFromDecAxis` | `geometry` + `dec_axis_deg` | possible, equivalent |
| RightAscension / Declination | `STATE.ra`/`dec` (firmware) | `german/forkAxisToEquatorial` | `ra_reference_offset_deg` (not on v2) | **no** |
| DestinationSideOfPier | `QUERY_SIDE` (firmware) | `germanPlanGoto` | `ra_reference_offset_deg` | **no** |
| GOTO | `goto` (firmware astronomy) | `german/forkPlanGoto` | `ra_reference_offset_deg` + `SLEW_TO` | **no** |
| GO HOME | `home` (firmware) | `SlewTo(0,0)` | `SLEW_TO` | **no** |
| Tracking | `tracking` mode (firmware rate) | `trackingRaRateDps` | `TRACKING_START` | **no** |
| MoveAxis | `move_axis` (firmware) | (additive model) | `MOVE_AXIS` v3 | **no** |
| PulseGuide | `guide` direction (firmware sign) | `guideDirectionCorrection` | `PULSE_GUIDE` | **no** |
| Site configuration | `config_site` (firmware persists) | — | gateway-owned (D34) | **no** |
| UTC handling | `config_utc` (firmware clock) | — | gateway-owned (D08) | **no** |
| Connection / reconciliation | MOUNT v2 connect + handshake + `provideTime` (partial) | — | target STOP-and-reconcile sequence | **partial (v2 only; target contract not implemented)** |

**Conclusion:** the only live Go astronomy is altitude/azimuth (`horizontal`), integrated
in a prior increment. All meaningful astronomical authority — RA/DEC, GOTO, GO HOME,
DestinationSideOfPier, tracking rates, guide direction — requires MOUNT v3: specifically
`ra_reference_offset_deg` in CAPS (D01) and the mechanical movement commands (D27). The
marginal candidates (SiderealTime via the host clock, SideOfPier via
`pierSideFromDecAxis`) are read-only source-of-truth shifts without clear benefit and
risk inconsistency with the firmware's still-authoritative GOTO clock; they are **not**
forced before MOUNT v3.

**Recommended coordinated boundary:** ASTRO01.6 is closed at the foundational-calculation
level. ASTRO01.7 is the single coordinated MOUNT v3 transition (mechanical commands +
`ra_reference_offset_deg`), at which point the Go geometry/planning/tracking/guiding
functions become authoritative for live operations and the firmware astronomy is removed.
No temporary wire commands, compatibility adapters, duplicate astronomy paths, second
motion planner, hardware quantization, or duplicated profile constants are introduced.

**No code changes in this increment:** no safe, meaningful operational integration exists
before MOUNT v3; none is forced. The next reviewable step is the coordinated ASTRO01.7
MOUNT v3 transition.

## Part K — ASTRO01.6 closure and ASTRO01.7 first mechanical increment

### K.1 ASTRO01.6 foundational closure [Owner-confirmed]

- Foundational astronomical calculations (time foundation, German and fork geometry,
  GOTO planning, tracking rates, guide-direction translation, SideOfPier convention)
  are implemented in Go and their unit tests were executed and confirmed by the owner.
- Live astronomical operation migration remains **pending** until the coordinated
  MOUNT v3 transition; no additional operational integration is justified under
  MOUNT v2 (the only live Go astronomy is altitude/azimuth via `horizontal`).
- Firmware astronomical implementations remain available until their replacements are
  operational (AST-000).
- **E416 (outstanding):** the historical horizontal-coordinate pole-azimuth ~1°
  numerical limitation is retained as an outstanding finding; the production
  `horizontal` algorithm is unchanged.
- **E418:** `lstHoursAt` references corrected to the consolidated `lstHours` (and
  `gmstHoursAt` to the reused `gmstHours`).
- **E419:** the connection/reconciliation inventory now distinguishes the existing
  MOUNT v2 connect+handshake+`provideTime` behaviour from the approved target
  STOP-and-reconcile contract (which is **not** yet implemented).
- **E420:** status distinguishes foundational Go calculations (owner-tested),
  operational integration (pending), physical validation (pending), and historical
  defects (implementation/validation pending).

### K.2 ASTRO01.7 implementation checkpoints [Proposal]

1. Absolute SlewTo with generalized fine positioning (this increment).
2. Unified continuous Tracking and velocity composition.
3. Renewable MoveAxis authorization and session lifecycle.
4. SlewAndTrack composition, execution states, safety and recovery.
5. Coordinated MOUNT v3 protocol implementation.
6. Activation of gateway-owned astronomical operations.
7. Removal of obsolete firmware astronomical responsibilities.

These are implementation checkpoints, not new architectural layers or mechanisms.

### K.3.1 Review corrections (E421–E426) [Implemented — validation pending]

- **E421** — `fine_correction_publish` now returns a three-way `FineResult`
  (`FINE_NONE` / `FINE_PUBLISHED` / `FINE_FAILED`). A failed correction is no longer
  treated as successful positioning: it discards the tracking restore and does not
  publish a success (a hardware failure additionally latches the fault).
- **E422** — exact HOME representability is restored inside the generalized mechanism
  (no flag, no separate planner): a target of `(0,0)` with an odd displacement (odd
  starting position, unreachable at the finest quantum 2) is rejected at admission with
  `MOTOR_ERR_OUT_OF_RANGE`, preserving the odd-origin rejection regression test. General
  odd destinations keep the closest-reachable policy.
- **E423** — final position verification is explicit: the admitted final destination
  (`s_fine_final_ra/dec`, the primary's or fine correction's destination) is recorded,
  and after the final phase the executed canonical coordinates are compared against it;
  a mismatch latches a hardware fault and suppresses tracking restore.
- **E424** — cancellation and lifecycle verified against the actual paths:
  `motors_enter_hardware_fault` and `motors_stop_begin` both clear `motors_active_op`
  via `admission_close_unlocked`, so a STOP/fault during the primary or the fine
  correction prevents a subsequent fine correction; a cancelled correction never reports
  success; a new operation overwrites the pending fine-correction state.
- **E425** — the unproven "residual is at most half the primary quantum" claim is
  removed; the fine trajectory's pulse rate is explicitly verified and a marginal
  exceedance reduces the correction speed (no unnecessary primary-speed reduction). The
  primary's chopper is retained across the fine correction (consistent with the prior
  HOME behaviour); no additional chopper switching is introduced.
- **E426** — `test_slew_completion.py` is adapted to the fine-correction destination
  (primary + fine, quantum 2) and its grid-alignment assertion now checks evenness;
  `test_home_exact.py` docstrings are corrected (assertions unchanged); a new
  `test_fine_positioning.py` covers odd-target closest-even, negative slew, exact HOME,
  odd HOME rejection, finest-resolution reconfigure and clean completion.

### K.3.2 Implemented increment: SlewTo with generalized fine positioning [Implemented — validation pending]

**Objective (D05/D13):** generalize exact canonical positioning from a HOME-only
mechanism to every finite move, without a separate command or an exact-position flag.
The finite movement is now two phases:

1. Primary displacement at the speed-policy resolution (plan-peak MRES, unchanged).
2. A fine correction at the finest resolution (MRES 128, quantum 2) that removes the
   residual left by snapping the destination onto the primary quantum grid.

**Changes (`main/motors/`):**

- `motors_internal.h` — `motors_motion_slew` signature: the `bool home` parameter is
  removed (the exact-position flag is gone).
- `motors_motion_task.c` — `motors_motion_slew` no longer branches on `home`: all
  finite moves select the resolution from the plan peak and snap the destination to the
  primary quantum. Added the fine-correction state (`s_fine_ra_target`,
  `s_fine_dec_target`, `s_fine_armed`) and `fine_correction_publish()`, which is invoked
  by `coordinator_finalize` after the primary move completes. The home-only MRES
  refinement and its speed cap are removed.
- `motors_slew_to_angle.c`, `motors_slew_axis.c`, `motors_home.c` — updated to the new
  signature (no `home` argument).

**Reused mechanisms (no new planner/generator):** REF02 GPTimer generator,
`curve_plan_finite`/`curve_peak_velocity` (Q28.36), `motors_microsteps_select/apply`,
`motors_chop_apply`, `reachable_distance`/`round_to_multiple`, and the existing
coordinator. No relative positioning was added; no hardware quantization is exposed.

**Fine-correction rules:** after the primary lands on the snapped destination, the
residual `exact_target − executed` is snapped to quantum 2 (MRES 128) and executed as a
small triangular move. Even targets (including HOME `(0,0)`, since the executed position
is always even) are reached exactly; odd targets reach the closest even position with a
residual of ≤1 canonical step (0.5 physical pulse). The fine trajectory's peak pulse
rate is explicitly verified against the budget, and a marginal exceedance is absorbed by
reducing the correction speed (the resolution is already the finest).

**Exact HOME:** HOME is `motors_home` → STOP → `motors_motion_slew(0,0)`. The fine
correction reaches the exact canonical origin `(0,0)`; an odd displacement to the origin
(an odd starting position, unreachable at the finest quantum 2) is rejected at admission
(E422). SET HOME is never part of the positioning algorithm; the executed canonical
position remains authoritative. The historical HOME functionality is preserved (exact
`(0,0)`, tracking cleared by the preceding STOP).

**Safe reconfiguration:** the MRES change to 128 for the fine correction occurs only
under the control mutex with the generator confirmed at rest (the same conditions as the
primary's MRES/chopper application). The chopper mode is unchanged across the two phases.

**Cancellation:** a STOP, fault or unexpected limit termination during the primary or
during the fine correction terminates the complete positioning operation (the operation
stays active across the fine correction, so a STOP cancels it; a cancelled operation
never publishes a successful completion). No automatic recovery or reference
establishment is introduced.

### K.3.3 Review corrections (E427–E433) [Implemented — validation pending]

Completion-verification and regression corrections to the ASTRO01.7.1
fine-positioning increment. No new execution-state machine, planner or
position-verification subsystem was introduced; the finite motion planner and REF02
are unchanged.

- **E427 — failed fine correction is never success:** `FINE_FAILED` latches a hardware
  fault (when the failing step did not already) and returns without restoring tracking
  or publishing READY. The coordinator no longer falls through a failed correction into
  a final-position comparison that could read the primary destination and report a
  success the correction did not achieve.
- **E428 — invariant definitive destination:** the definitive destination
  (`s_fine_def_ra/dec`) is computed once at admission as the closest representable
  position to the clamped target on the finest-resolution grid anchored at the actual
  executed start, clamped to the operational limits. It is never re-derived from the
  executed position after movement; the fine correction targets it and the final
  verification compares both executed coordinates against it. The separate
  `s_fine_ra_target/dec` and `s_fine_final_ra/dec` fields were removed.
- **E429 — cancellation vs final verification:** final-position verification now runs
  only on normal completion (operation still active). A STOP, fault or non-finite limit
  termination (operation already cleared) drops any pending fine-correction state and
  returns without verification; an unexpected finite limit termination cancels the
  operation with no fine correction, no tracking restore and no success. A STOP never
  manufactures a hardware fault, and no pending correction survives into a subsequent
  operation.
- **E430 — fine-correction pulse-budget margin:** the correction velocity is sized from
  `GEN_NORMAL_PULSE_HZ` with the same ~10% headroom the refined HOME used (the 0.9
  factor), never the absolute ceiling; the resulting trajectory's peak pulse rate is
  verified against that headroom with a bounded retry for planner tick quantization
  only. The primary positioning speed is unaffected.
- **E431 — strengthened fine-positioning tests:** `test_fine_positioning.py` now asserts
  the exact definitive destination, displacement direction and magnitude, per-axis
  independence, reference validity and normal completion; it distinguishes
  fine-correction-required (coarser primary MRES, nonzero residual, MRES 128 after)
  from no-fine-correction, and covers failed fine correction (MRES-switch fault
  injection), STOP-before-fine-correction, and no-stale-correction-after-cancellation.
- **E432 — limit destination representability:** `test_slew_to_limit_lands_at_or_below_
  limit` now computes the expected destination from the actual executed start and the
  finest quantum, and a new odd-start limit case verifies the grid is anchored at the
  start rather than an assumed even floor of the limit.
- **E433 — audit consistency:** K.4 corrected (an odd HOME start is rejected, never
  approximated to closest-even); no cancellation, fine-correction-failure or
  physical-accuracy claim is made without owner-executed validation.

**Validation status:** none of this increment has been executed, built or claimed to
pass by this audit. The owner performs all execution manually.

### K.3.4 Review corrections (E434–E438) [Implemented — validation pending]

Localized corrections to the ASTRO01.7.1 test oracle and safety paths. No new
execution-state machine, planner or position-verification subsystem was introduced; the
finite motion planner, REF02 and exact HOME are unchanged.

- **E434 — non-mutating test helpers:** `_canonical_target` (which set and then reset
  the executed position to measure a canonical coordinate) is replaced by a non-mutating
  `_canonical` backed by a new harness entry `host_deg_to_steps` (the exact firmware
  conversion). Expected-destination calculation no longer moves the mount, so the
  stale-correction regression genuinely resumes from the executed position at which the
  previous operation stopped.
- **E435 — single-rounding oracle:** `test_slew_completion.py` now computes the expected
  destination directly on the finest grid anchored at the original start (single
  rounding), matching the production invariant, instead of quantizing the primary then
  its residual. A focused regression case (`test_definitive_uses_single_rounding_not_
  double`) drives a canonical target in the upper half of the primary grid where the
  obsolete double rounding selects a different destination.
- **E436 — profile-independent fixtures:** the fixed 20°/12° destinations are replaced by
  profile-derived targets (odd canonical for "fine correction required", on-primary-grid
  for "no fine correction") found via `_target_deg` + `host_deg_to_steps`, with fixture
  preconditions asserted explicitly. Scenarios that are physically impossible on a
  profile — a fine correction when the primary grid is already the finest (Monturita,
  `primary_q == 2`) and its double-rounding divergence — are skipped with an explicit
  reason, never hidden.
- **E437 — mechanical speed ceiling:** the fine-correction velocity is additionally
  capped at `mount_profile.max_slew_dps`, so the effective planning ceiling never exceeds
  either the physical slew speed or the pulse-budget headroom.
- **E438 — global termination on unexpected limits:** the coordinator now detects a
  finite axis finishing with `GEN_FINISH_LIMIT` *before* the "both axes at rest" check
  and issues an immediate `gen_hw_stop()` of both axes (D18), rather than waiting for the
  other axis to finish independently. Normal completion at an admitted representable
  boundary (finish `GEN_FINISH_DESTINATION`) is unaffected. The generator already
  notifies the coordinator the instant a finite trajectory finishes or truncates
  (`gen_timer_isr` finish-notification path).

**Validation status:** none of this increment has been executed, built or claimed to pass
by this audit. The owner performs all execution manually.

### K.3.5 Owner validation (NRM-HA) and corrections (E439–E442) [Implemented — validation in progress]

**Owner-reported host results** (`make -C test/host test-all`, NRM-HA): 209 tests
executed, 208 passed, 1 failed. All 10 fine-positioning tests passed, all exact-HOME
tests passed, and all finite-completion tests passed. The single failure was the
pre-existing regression `test_mount_guard.MountGuardTests.test_manual_stop_restores_
tracking_once` (tracking was never restored). Execution stopped before BFT and Monturita,
so those profiles are **not** validated.

- **E442 — manual tracking restoration regression (root cause + correction):** the E429
  `!active` early-return in `coordinator_finalize` skipped tracking restoration for
  MoveAxis session completion, which finishes with `motors_active_op == false` but a
  non-NONE `motors_resume_tracking`. The fine-correction + verification block is now
  guarded by `active` alone, while the tracking restore below runs for both finite and
  MoveAxis completions (`resume != TRACKING_NONE`), restoring the original MOUNT v2
  behaviour: MoveAxis termination restores the previously authorized tracking exactly
  once, and an explicit STOP (active false, resume NONE) still does not restore tracking.
- **E439 — deterministic fine-correction fixture:** the fine-correction fixtures now
  exclude the odd residue `primary_q - 1` (where the primary already lands on the
  definitive), so `primary_destination != definitive_destination` holds deterministically
  for `primary_q > 2`; the precondition is asserted explicitly.
- **E440 — verify actual primary resolution:** the tests read the actual primary MRES
  after admission and assert it equals `motors_microsteps_select(speed)` before using it
  to compute the primary destination, so the precondition reflects the resolution the
  finite planner actually selected.
- **E441 — global STOP on an unexpected limit (production-path regression):** added a
  minimal test-only harness hook `host_gen_set_ra_max_limit` (changes the generator's RA
  limit directly, without touching `motors_state.limits`, since the production setter
  cannot produce a mid-flight limit) and `test_unexpected_limit_stops_both_axes`, which
  drives a short-RA/long-DEC slew, injects a generator RA limit below RA's target, and
  asserts both axes stop, the pending fine correction is cancelled, tracking is not
  restored, no hardware fault is latched, and the executed positions remain authoritative.

**Remaining validation:** BFT and Monturita host suites (not yet run); CDC protocol
suite; PROTO01 unit tests; gateway `go test ./internal/...`; physical/bench validation
(including STOP-during-fine-correction and the injected final-position-verification
mismatch, which remain pending). ASTRO01.7.1 stays open.

No test was executed, built, flashed or claimed to pass by this audit; the owner's
NRM-HA host run above is reported verbatim and is not attributed to this audit.

### K.3.6 Owner validation (NRM-HA, round 2) and E443 corrections [Implemented — validation in progress]

**Owner-reported host results** (`make -C test/host PROFILE=nrm_ha test`): 210 tests
executed, 206 passed, 4 failed (236.8 s). The E442 (`test_manual_stop_restores_tracking_
once`) and E441 (`test_unexpected_limit_stops_both_axes`) regressions now pass, as do all
exact-HOME and REF02 generator tests. The four failures all timed out waiting for
`STATUS_READY`:

1. `test_fine_positioning.FinePositioningTests.test_fine_correction_when_target_off_primary_grid`
2. `test_fine_positioning.FinePositioningTests.test_negative_slew_lands_exact_direction_and_magnitude`
3. `test_fine_positioning.FinePositioningTests.test_no_fine_correction_when_primary_is_exact`
4. `test_slew_completion.SlewCompletionTests.test_slew_to_limit_from_odd_start_lands_on_odd_grid`

**E443 investigation (root cause unconfirmed):** the same target (e.g. 20°, or the odd
start → limit case) passes in one test and fails in another, which points to state
carried across tests rather than a per-target production defect. The investigation reviewed
`coordinator_finalize`, `fine_correction_publish`, `motors_motion_slew`, the generator
completion notification, `motors_active_op`/`motors_resume_tracking`/`s_fine_armed`, the
definitive-destination verification, unexpected-limit termination and `host_reset`. No
production defect was confirmed by source evidence, so no speculative production change
was made. The first failing test runs immediately after `test_failed_fine_correction_
latches_fault`, which injects an MRES failure — a plausible cross-test contamination
vector that requires runtime diagnostics to confirm or reject.

**E443 corrections (test-only):**

- **Improved diagnostics:** `Harness.state_summary()` and an enhanced `wait_status` now
  report the observed status, RA/DEC executed positions, active MRES, hardware-fault
  indication, position-uncertainty and tracking state on a state-wait timeout.
- **Direct fixture selection (E439/E440 completion):** the fine-correction fixtures now
  select targets by directly checking `primary_destination != definitive_destination`
  (`_target_off_grid`) and `primary_destination == definitive_destination`
  (`_target_on_grid`), instead of the residue-class condition `t % 2 == 1 and
  t % primary_q != primary_q - 1` (whose Python modulo differs from the firmware's
  magnitude residue for negative targets). The no-correction test now asserts the
  definitive destination and the applied primary MRES. The injected-failure test uses the
  same `_target_off_grid` guarantee.

**Remaining validation:** re-run the four failing tests in isolation (with the new
timeout diagnostics) to capture the observed execution state; then the BFT and Monturita
host suites, CDC protocol suite, PROTO01 unit tests, gateway `go test ./internal/...`, and
physical/bench validation (including STOP-during-fine-correction and the injected
final-position-verification mismatch, which remain pending). ASTRO01.7.1 stays open.

No test was executed, built, flashed or claimed to pass by this audit; the owner's
NRM-HA host run is reported verbatim.

### K.3.7 Owner validation (NRM-HA, round 3) and E443.1 fault-reason diagnostic [In progress]

**Owner-reported host results** (`make -C test/host PROFILE=nrm_ha test`): 210 tests
executed, 207 passed, 3 failed (194.8 s). Each failing test was observed with
`status=4 (ERROR)`, `fault=1`, `mres=8`, `uncertain=0`, `tracking=0`:

1. `test_fine_positioning.FinePositioningTests.test_negative_slew_lands_exact_direction_and_magnitude`
2. `test_slew_completion.SlewCompletionTests.test_slew_to_limit_from_odd_start_lands_on_odd_grid`
3. `test_tracking_resolution.TrackingResolutionTests.test_config_during_slew_then_tracking_restore`

The failing set differs from the previous round (two of the four E443 failures now pass,
one new test fails), which points to a non-deterministic / state-dependent cause. The root
cause remains **unconfirmed**.

**E443.1 diagnostic change (harness only):** `Harness.state_summary()` now also reports
`fault_reason` (the generator `gen_hw_fault_reason()` enum: 0 NONE / 1 EMISSION_DELAY /
2 PENDING_DEBT / 3 OVERFLOW / 4 POSITION_RANGE / 5 INTERNAL). All existing fields are
preserved.

**Fault-reason lifecycle inspection (facts):**
- `gen_hw_fault_reason()` (`motors_step_generator_hw.c:342`) returns `s_fault_capture.
  reason` unconditionally — it does not check `s_fault` or `s_fault_captured`.
- `gen_hw_clear_fault()` (`:351`, called by `host_reset`) resets `s_fault`,
  `s_fault_captured` and `s_fault_notified`, but **not** `s_fault_capture.reason` nor
  `s_fault_logged`. Therefore, after a harness reset, `fault_reason` can return a stale
  capture from a previous fault.
- A new generator fault overwrites `s_fault_capture.reason` (because `s_fault_captured`
  is reset), and the capture persists through `motors_enter_hardware_fault` →
  `gen_hw_enter_error`, so the reason stays available at STATUS_ERROR.
- `fault=1` (motors `s_hardware_fault`) and `fault_reason=0` are independent: the motors
  layer latches faults for many non-generator reasons (final-position verification,
  fine-correction failure, MRES-switch failure, trajectory-load failure, …) whose reason
  string is only emitted via `ESP_LOGE`, which the host stub disables
  (`test/host/stubs/esp_log.h` uses `if (0) fprintf`). So `fault_reason=0` must **not** be
  read as "no fault".

**Hypotheses for the three failures** (distinguished by the newly-reported `fault_reason`):
- `fault_reason=1` (EMISSION_DELAY) → host-scheduling artifact: the gptimer mock sleeps
  20 µs but `esp_timer_get_time()` can advance >5 ms under load (GEN_MAX_RECOVERY_TICKS),
  which is host-only (the real ESP32 ISR is a hard timer interrupt).
- `fault_reason=2` (PENDING_DEBT) → the generator fell behind by >8000 canonical steps.
- `fault_reason=0` (NONE) → a motors-layer fault (final verification / fine correction /
  MRES switch / load), whose specific reason is invisible in the host harness.

**Diagnostic limitation:** `fault_reason` resolves only the generator layer; the
motors-layer fault reason string is invisible (ESP_LOGE stubbed). If the re-run shows
`fault_reason=0`, a minimal further instrumentation would be to expose the last
`motors_enter_hardware_fault` reason string — proposed, not implemented.

**Remaining validation:** re-run the three failing tests in isolation to capture
`fault_reason`; then the BFT/Monturita host suites, CDC protocol suite, PROTO01 unit
tests, gateway tests, and physical/bench validation. E443 is not resolved and ASTRO01.7.1
remains open.

No test was executed, built, flashed or claimed to pass by this audit; the owner's
NRM-HA host run is reported verbatim.

### K.3.8 E444 generator-fault diagnostic, E445–E448 host-timing analysis [In progress]

**Owner results (E443, unchanged):** two NRM-HA runs — 210/210 then 207/210. The three
intermittent failures report `status=4 mres=8 fault=1 fault_reason=1 uncertain=0
tracking=0`, i.e. `GEN_FAULT_EMISSION_DELAY`. BFT/Monturita and the remaining host/timing
work stay open.

**E444 (implemented, host only):** `host_gen_fault()` wraps the existing `gen_hw_fault()`
active latch (distinct from `gen_hw_fault_reason()`, whose capture survives
`gen_hw_clear_fault()`). `Harness.state_summary()` now reports `fault` (motors layer),
`gen_fault` (active generator latch) and `fault_reason` (captured generator reason), so a
reader can tell whether `fault_reason` is current (`gen_fault==1`) or historical. Files:
`test/host/host_main.c`, `test/host/harness.py`. No production fault handling changed.

**E445/E446 (analysis, corrected):** `GEN_FAULT_EMISSION_DELAY` is a real production
protection (5 ms recovery ceiling against CPU stalls such as FLASH cache disabling — see
the REF02 cache-safe `s_pins`/DRAM contract at `motors_step_generator_hw.c`). The earlier
"exclusively host artifact" / "always 1-2 ticks" / "critical sections cannot contribute"
claims are withdrawn. The host triggering path (pthread timer mock `usleep(20)` falling
behind the real `CLOCK_MONOTONIC`) is a **hypothesis**, not yet measured.

**E447/E448 (design, not implemented):** preferred correction is a virtual clock advanced
by the simulated emission cadence (`GEN_EMIT_US` per emission phase), keeping
`CLOCK_MONOTONIC` for the RTOS waits; the three temporal tests (`test_no_burst_on_delay`,
`test_debt_limit_no_emission`, `test_overflow_fault`) are pure-layer and do **not** cover
the production emission-delay path, so a deterministic fast-forward test is proposed to
exercise it. Neither is implemented pending owner approval.

Full details in `docs/audit/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`. E443 and ASTRO01.7.1
remain open.

### K.3.9 Owner validation (all profiles) and E449 Monturita DIR-polarity [root cause confirmed — test correction implemented, validation pending]

**Owner results:** NRM-HA standalone 210/210; NRM-HA in `test-all` 210/210; BFT 210/210;
Monturita 203 passed, 1 failed, 6 skipped (154.875 s). **The previously reported
intermittent motion failures (E443) were not reproduced** — recorded without declaring
E443–E448 resolved.

**E449 (Monturita):** `test_profile_contract.test_dir_polarity_matches_declared` failed on
the RA axis (`0 != 1`): production `(RA=false, DEC=true)`, stale oracle `(1, 0)`. **Owner
confirmation:** Monturita underwent a motor replacement whose resulting rotation-direction
change was intentional, so the production profile is correct and the independent oracle was
stale — **E449 is a stale test expectation, not a production defect.** The oracle
(`test/host/test_profile_contract.py`) was corrected `(1, 0)` → `(0, 1)`; the independent
oracle, NRM-HA/BFT expectations and the improved diagnostic assertion are preserved. The
six Monturita skips remain supported by `gear_ratio=4.0`. Details in
`docs/audit/ASTRO01_E449_MONTURITA_DIR_POLARITY_ANALYSIS.md`.

No test was executed, built, flashed or claimed to pass by this audit; the owner's runs
are reported verbatim. ASTRO01.7.1 remains open.

### K.3.10 E447 virtual clock and E448 emission-delay coverage [Implemented — validation pending]

**New owner evidence:** `test-all` reproduced the intermittent failure on **BFT** —
`test_peak_selection.test_short_triangular_slew_selects_finer_resolution` failed with
`status=4 ra_steps=1076510 dec_steps=0 mres=16 fault=1 gen_fault=1 fault_reason=1
uncertain=0 tracking=0`. E444's `gen_fault` confirms the active generator fault and
`GEN_FAULT_EMISSION_DELAY` on both NRM-HA and BFT.

**E447 (host only):** the gptimer mock now honors `gptimer_new_timer(config)`
(`resolution_hz`) and `gptimer_set_alarm_action(config)` (`alarm_count`), and advances a
virtual clock (`host_time.c`) by `alarm_count` timer ticks per ISR instead of `usleep(20)`
against the real `CLOCK_MONOTONIC`. `esp_timer_get_time()` returns that virtual clock
(integer timer ticks → µs, exact fractional handling, atomic/monotonic). `usleep(5)` keeps
the simulated motion near/above 1× real time so existing timeouts are preserved. An OS
scheduling delay now only slows the simulation — it no longer raises `GEN_FAULT_EMISSION_
DELAY`. No production code or safety threshold changed.

**E448 (host only):** `test/host/test_emission_delay.py` injects a deterministic delay via
`host_advance_us(us)` (fast-forwards the virtual clock) and exercises the production
`gen_timer_isr` emission-delay path: below the 200-tick ceiling (no fault), at the boundary
(elapsed ≤ 200, no fault), and above it (fault, capture reason 1, global stop, preserved
positions, no STEP after fault, motors-layer ERROR). The pure generator tests
(`test_no_burst_on_delay`, `test_debt_limit_no_emission`, `test_overflow_fault`) are
unaffected (separate standalone artifact).

Details in `docs/audit/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`. E443, E449 and ASTRO01.7.1
remain open pending owner validation.

### K.3.11 Final regression coverage and consolidation [Owner-confirmed host + PROTO01 green]

**Owner-confirmed validation:** the host suite now runs 213 tests per profile with zero
failures — NRM-HA 213/213, BFT 213/213, Monturita 207 passed + 6 profile-specific skips.
PROTO01 passed. The previously intermittent `GEN_FAULT_EMISSION_DELAY` failures were not
reproduced after the E447 virtual-clock correction.

**E448 final test coverage observations (this revision):**
- *Exact recovery threshold:* confirmed the injection is deterministic — an injection of
  `us` µs yields exactly `elapsed = (us + 25) / 25` at the next emission phase (the
  injected time plus the 25 µs nominal emission period, with exact fractional handling),
  so `4975 µs` yields exactly 200 elapsed ticks (the largest non-faulting value) and
  `5000 µs` yields 201. The earlier "phase-dependent boundary" claim in the analysis
  document was incorrect and has been corrected; `test_at_boundary_no_fault` docstring
  updated.
- *Executed position preservation:* `test_above_recovery_ceiling_fault` now explicitly
  asserts that both `ra_steps` and `dec_steps` are frozen after the fault (in addition to
  the existing no-STEP and `position_uncertain` assertions), recorded after `wait_idle`
  and compared across a period with no legitimate motion.

**E443–E449 resolution summary:**
- E443/E447 — intermittent `GEN_FAULT_EMISSION_DELAY` was a host timing artefact (the
  gptimer mock ignored its configuration and drove the ISR from `usleep(20)` against the
  real clock). Corrected with a virtual clock advanced by the configured alarm period.
- E444 — the `gen_fault` diagnostic distinguishes the active generator latch from the
  stale captured reason.
- E448 — deterministic emission-delay regression coverage exercises the production ISR
  protection.
- E449 — Monturita DIR polarity was a stale test expectation (owner-confirmed intentional
  motor replacement); the independent oracle was corrected `(1, 0)` → `(0, 1)`.

**Modified files (ASTRO01.7.1, cumulative):** `main/motors/motors_motion_task.c`,
`main/motors/motors_internal.h`, `main/motors/motors_home.c`, `main/motors/motors_slew_axis.c`,
`main/motors/motors_slew_to_angle.c`; `test/host/host_time.c`, `test/host/host_gptimer.c`,
`test/host/stubs/esp_timer.h`, `test/host/host_main.c`, `test/host/harness.py`,
`test/host/test_fine_positioning.py`, `test/host/test_slew_completion.py`,
`test/host/test_home_exact.py`, `test/host/test_emission_delay.py`,
`test/host/test_profile_contract.py`, `test/README.md`; `docs/audit/ASTRO01_AUDIT.md`,
`docs/audit/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`,
`docs/audit/ASTRO01_E449_MONTURITA_DIR_POLARITY_ANALYSIS.md`.

**Remaining validation (not owner-confirmed):** the CDC serial-protocol suite on real
hardware, and physical/bench validation (slew smoothness, exact HOME, STOP-during-fine-
correction, MRES-transition drift). These are the remaining blockers to ASTRO01.7.1
closure. Do not advance to ASTRO01.7.2.

### K.3.12 ASTRO01.7.2 — Unified continuous tracking [Implemented — validation pending]

Checkpoint 2 of K.2 is implemented (internal additive mechanism, external activation
deferred to MOUNT v3).

**Mechanism:** one continuous-motion path per axis composing `effective = base + manual`
in the motors layer, with the timed correction remaining generator-owned. New functions
`motors_continuous_begin(max_expected_dps, maintained)` (session MRES/chopper/limits, D29
+ D23), `motors_continuous_apply(base_ra, base_dec, manual_ra, manual_dec)`
(four-combination admission + effective publication), `motors_continuous_set_base`/
`set_manual` (independent component updates) and `motors_continuous_start(max_expected_dps,
maintained, manual_ra, manual_dec)` (production session admission; the initial candidate is
validated before any side effect). The generator is unchanged except a minimal snapshot
extension `gen_axis_snapshot_t.guide_d1` (signed active guide velocity, 0 when inactive) for
the D22 `B+P`/`B+M+P` admission.

**E450–E453 resolution:** hot velocity updates reuse `gen_axis_load_velocity`, which
preserves the guide, its expiry/accrued displacement and STEP/DIR state (E450). The
authoritative signed `P` is read from `guide_d1` (E451). Rejection is validated before any
publication under the control mutex; a mid-publication failure is a hardware fault, not a
rollback (E452). MOUNT v2 entry points (`TRACKING`, `MOVE_AXIS`, `GUIDE`) are mapped onto
the unified mechanism preserving their legacy behavior — MoveAxis still replaces tracking
externally (E453).

**E454–E459 corrections (this revision):**
- **E455/E454** — the motors layer retains the authoritative admitted `s_base_ra/dec_dps`
  and `s_manual_ra/dec_dps`, committed only after successful admission + publication. A new
  `s_continuous_active` flag marks an admitted session, cleared by `motors_continuous_reset`.
  Cleanup is centralized in the existing termination points (STOP, park, manual finish, both
  coordinator limit branches, host reset) plus a new `motors_recover_to_ready()` call that
  closes the power-loss-recovery stale-component gap. All accesses stay under the control
  lock.
- **E456** — `s_continuous_maintained` is set and used: the coordinator terminates a
  non-maintained session once its last correction (manual + timed) ends and safe rest is
  confirmed, while a maintained session survives a temporary zero effective velocity.
  `motors_continuous_start` validates the dimensioning *and the complete initial candidate*
  before any side effect (an initial manual correction that exceeds the
  dimensioning-selected resolution is rejected with no configuration, movement-state or
  component change) and refuses an already-admitted session or active operation;
  `motors_continuous_apply`/`set_base`/`set_manual` refuse outside an admitted session
  (`NOT_READY`).
- **E457** — rejection fixtures derive the exceeding velocity from the *active* resolution
  capacity, and four discriminating fixtures isolate each D22 combination; the hard-coded
  `0.75` above-dimensioning case is replaced by a capacity-derived value.
- **E458** — regression assertions strengthened (signed B+M+P displacement, atomic
  rejection preserving the prior velocity, timed-replacement magnitude/lifetime/displacement,
  direction reversal across the DIR hold, independent per-axis expiry including the
  intermediate state, non-maintained lifecycle, global termination on STOP/unexpected
  limit/power-loss).
- **E459** — the pulse-budget check runs in double precision via a shared
  `motors_microsteps_fits`, the guide candidate is quantized to Q28.36 before admission, and
  the published effective velocity is computed in double (`(double) base + (double) manual`)
  so the admitted velocity matches the published velocity (no float-sum divergence).

**Open contract question (not resolved):** there is no approved StealthChop
admissible-velocity limit, so the applicable StealthChop admission constraint is reported
rather than substituted with an arbitrary margin (see G.2).

**MOUNT v2 compatibility preserved:** legacy `TRACKING`/`MOVE_AXIS`/`GUIDE` behavior,
dimensioning criteria (`rate + guide rates`, `3.0 dps`), tracking restoration, standalone
guiding, guide-rate admission, reported states and STATE velocity semantics are unchanged.
The additive composition and `TrackingParams` surface remain deferred to MOUNT v3.

**Modified files:** `main/motors/motors_step_generator_hw.h`, `.c` (guide_d1);
`main/motors/motors_internal.h`, `motors_motion_task.c` (continuous session + D23 lifecycle);
`main/motors/motors_microsteps.c` (`motors_microsteps_fits`); `main/motors/
motors_enter_error_state.c` (recovery cleanup); `test/host/host_main.c`, `harness.py`
(host surface + `host_continuous_begin_moveaxis`); `test/host/test_unified_tracking.py`
(new). Docs: this file and `docs/audit/ASTRO01_7_2_UNIFIED_TRACKING_ANALYSIS.md`.

**Added coverage (`test/host/test_unified_tracking.py`):** signed base velocities (opposite
signs), a velocity above the dimensioning accepted (capacity-derived), additive manual
reversal (accounting for the DIR hold), manual cancellation preserving base and timed,
simultaneous B+M+P (signed executed displacement), hot base/manual update while a timed
correction is active, invalid timed replacement preserving magnitude/lifetime/displacement,
independent per-axis timed-correction expiry, hot updates without MRES/chopper change, four
discriminating D22 fixtures (only the target combination exceeds), a strengthened atomic
two-axis rejection, maintained session surviving a zero effective velocity, non-maintained
session surviving a timed correction to safe rest, session precondition (apply without a
session refused), invalid-dimensioning rejection, rejected initial MoveAxis candidate with
no side effect, and global termination (STOP + unexpected limit + power-loss recovery)
clearing all admitted components.

**Validation:** the owner confirms that all executed tests pass after the latest
implementation and test corrections. No exact test count, execution duration, or additional
build/CDC/physical validation result is claimed here beyond that statement. ASTRO01.7.2 is
**not** closed prematurely — remaining validation (any build/CDC/physical checks the owner
has not reported) stays open. Do not advance to ASTRO01.7.3.

### K.3.13 ASTRO01.7.3 — Renewable MoveAxis authorization [Implemented — validation pending]

Checkpoint 3 of K.2 is implemented (the internal renewable authorization mechanism;
external activation deferred to MOUNT v3).

**Mechanism (D24/D30):** per-axis renewable authorization `motors_move_axis_auth_t
{ id, deadline_us }` (`s_auth[2]`), owned by the motors layer under the existing control
mutex, co-located with the admitted manual components. `motors_move_axis_authorize(axis,
velocity, auth_id)` establishes/replaces a manual correction and its authorization atomically
(reusing `motors_continuous_start` for the initial session); `motors_move_axis_renew(axis,
auth_id)` extends the deadline; `motors_move_axis_expire_check()` (called from the existing
motion-task loop) removes expired manual components; `motors_invalidate_move_axis_
authorizations()` removes only the renewable manual components + invalidates their
authorizations on communication-session replacement. `motors_continuous_reset` clears
`s_auth`, so STOP/park/manual-finish/limit/recovery/reboot invalidate authorizations; the
renewal additionally refuses during ERROR (fault invalidation).

**E460–E469 resolution:** half-open deadline (`now >= deadline` is expired, checked against
the actual monotonic time under the control mutex — E460); expiry requires a nonzero
authorization id so v2 manual movement is untouched (E461); end-to-end duplicate-renewal
protection is recorded as a MOUNT v3 PROTO01 idempotency dependency, not implemented here
(E462); atomic initial authorization + replacement (E463); coordinator integration on the
existing 50 ms poll with no new timer, and the poll is not described as a worst-case bound
(E464); deadline tests use bounded waits, normal simulated time progression and a read-only
clock accessor, not `host_advance_us` (E465); a nonzero velocity with `auth_id == 0` is
rejected before any side effect (E466); session invalidation removes only the renewable
manual components (E467); the entry points acquire the control mutex internally with a
consistent header/implementation contract, and the renewal reads ERROR status under
`motors_state_lock` (E468); cancellation and invalidation remove the manual component before
invalidating its authorization (E469).

**Files:** `main/motors/motors.h` (`MOTORS_MOVE_AXIS_AUTH_MS`,
`MOTOR_ERR_INVALID_AUTHORIZATION`), `main/motors/motors_internal.h`,
`main/motors/motors_motion_task.c`, `test/host/host_main.c`, `test/host/harness.py`,
`test/host/test_move_axis_authorization.py` (new); `docs/audit/ASTRO01_7_3_MOVE_AXIS_
AUTHORIZATION_ANALYSIS.md` and this file.

**Coverage (`test/host/test_move_axis_authorization.py`):** initial authorization, zero-id
nonzero-velocity rejection (from REST and during a session), valid renewal, zero-id no-op,
wrong-id rejection, renewal before/at-or-after expiry and after cleanup, late renewal not
resurrecting motion, replacement invalidating the previous, rejected replacement preserving
the previous, independent per-axis deadlines and renewal outcomes, one-axis expiry preserving
the other, base+timed surviving manual expiry, axis-specific cancellation preserving the
other, maintained-session survival, non-maintained-session termination after the final
correction (including survival while a timed correction remains active), STOP/limit/fault
invalidation, selective session-replacement invalidation and its no-op, no stale
authorization after reset, and MOUNT v2 manual movement unchanged.

**E470 (test-side, confirmed; E470 re-execution passed):** the owner executed
`make -C test/host test-all` (NRM-HA): 264 executed, 263 passed, 1 failed
(`test_valid_renewal_extends_deadline`, `assertGreater` with equal deadlines). Root cause:
the deterministic host virtual clock (`esp_timer_get_time`) advances only via the gptimer mock
ISR, and the test renewed before any ISR advanced the clock, so `now` was unchanged and the
production `deadline = now + 250 ms` legitimately yielded equal deadlines. Corrected
test-only: the test now waits ~100 ms of normal simulated time before renewing; the fixed
5000 µs tolerance was then replaced by bounding the new deadline within `[before, after] +
250 ms` around the renewal. Production code is unchanged. The latest owner execution reported
all 25 authorization tests passing (E470 re-execution passed).

**E471 (test/harness, confirmed; validation pending):** the owner executed
`make -C test/host test-all` (NRM-HA): 264 executed, 263 passed, 1 failed —
`test_emission_delay.EmissionDelayTests.test_at_boundary_no_fault`, whose initial
`host_enqueue_slew(5.0, 0.0, 4.0)` returned 0 (not 1), following `test_above_recovery_ceiling_fault`.
Root cause (source level): the coordinator (a background pthread) re-observes `gen_hw_fault()`
every poll and re-latches the fault, racing `host_reset()`, which previously set `status = READY`
*before* clearing the generator fault latch — so a stale re-latch left status ERROR and
`motors_admission_open()` refused, failing the next test's slew admission. This is a
test/harness isolation race, not a REF02 recovery-ceiling defect. Corrected (harness):
`host_reset()` clears the generator fault latch before waking the coordinator and re-asserts
`READY` after all fault/error clearing before reopening admission; the emission tests report
`state_summary()` on slew-admission failure. Production code is unchanged. E471 is not marked
resolved until the owner re-runs the suite.

**Remaining (not owner-confirmed):** the host suite (all three profiles) and the full
existing regression. ASTRO01.7.3 stays open pending patch review and owner validation;
§13 of the analysis (session-replacement trigger, expiry-boundary precision) and the E462
MOUNT v3 idempotency dependency remain open. Do not advance to ASTRO01.7.4.

### K.3.14 ASTRO01.7.4 — SlewAndTrack, safety, lifecycle and recovery [Implemented — validation pending]

Checkpoint 4 of K.2 is implemented (the internal SlewAndTrack composite; wire activation
deferred to MOUNT v3).

**Mechanism (D17/D29):** `motors_slew_and_track(ra_axis_deg, dec_axis_deg, tracking_ra_dps,
tracking_dec_dps, max_expected_dps, operation_id)` validates the finite destination and the
explicit tracking candidate before any side effect, runs the existing generalized finite
positioning (primary + fine correction + definitive verification) through a factored
`slew_body` (shared with `motors_motion_slew` under a single control-mutex acquisition), then —
on successful verification — establishes the maintained tracking session locally via
`tracking_establish` (`motors_continuous_start` + `motors_continuous_set_base`). A pending
tracking intent (`motors_slew_and_track_pending` + parameters, guarded by
`motors_admission_lock`) carries the admitted parameters to the coordinator and is cleared by
the shared termination paths.

**E472–E475 + DEF-01/DEF-05:** E474 (no gateway finite speed — firmware uses
`max_slew_dps`); E472 (`motors_move_axis_authorize` refuses during an active finite operation);
E475 (safe transition in the coordinator, legacy restore never run in addition); E473 (internal
`operation_id`/`positioning_completed`/`termination_reason`, updated on admission/verification/
STOP/limit/fault/completion, with an idle STOP not rewriting the prior outcome); DEF-01
(`position_uncertain` enforced on the new operation admission, the shared v2 path deliberately
unchanged); DEF-05 (`motors_stop_and_wait` terminates movement during ERROR without clearing the
fault latch; the MOUNT v2 `mount_stop` gate unchanged). DEF-04 remains explicitly pending.

**Files:** `main/motors/motors_internal.h`, `motors_admission.c`, `motors_motion_task.c`,
`motors_enter_error_state.c`, `motors_stop.c`; `test/host/host_main.c`, `harness.py`,
`test/host/test_slew_and_track.py` (new); `docs/audit/ASTRO01_7_4_SLEW_AND_TRACK_ANALYSIS.md` and this
file.

**Coverage (`test/host/test_slew_and_track.py`):** successful positioning then tracking,
independent signed base velocities, fine correction then tracking, invalid tracking/destination
rejection, parked rejection, tracking rejection, authorized MoveAxis rejection during
positioning, STOP during primary positioning, unexpected limit, later tracking fault preserving
positioning-completed, tracking-establish failure leaving positioning incomplete, idle STOP
preserving the outcome, legacy operation not inheriting the SlewAndTrack identity, manual
authorization during tracking, position-uncertainty rejection, and internal STOP during ERROR.

**E476–E480 (fixed at source level; validation pending):** E476 — `tracking_establish` compared
`!motors_continuous_start(...)` (a `MotorResultCode`) instead of `!= MOTOR_OK`, inverting
success/failure; corrected. E477 — `positioning_completed` is now published only after the full
SlewAndTrack composite succeeds (a failure during initial tracking establishment leaves it
false + FAULT). E478 — the lifecycle state is guarded by `motors_state_lock`, and
`motors_mark_termination_reason` publishes only the first (NONE → non-NONE) termination event so
a STOPPED/LIMIT/COMPLETED publication cannot overwrite a FAULT; `motors_stop` does not mark
`STOPPED` on error. E479 — state-dependent admission (including destination limits) is validated
under the control mutex, `slew_body` publishes the lifecycle reset only on successful
publication, and `motors_slew_and_track` re-checks the fault latch before publishing the pending
intent/lifecycle. E480 — the lifecycle is reset for a new tracking session, a MoveAxis-initiated
session from REST, and a legacy finite operation; auxiliary corrections do not reset it.

**Remaining (not owner-confirmed):** the host suite (all three profiles) and the full existing
regression. ASTRO01.7.4 stays open pending patch review and owner validation; §18 of the
analysis (transition-interrupt test seam, and the carried ASTRO01.7.3 §13 owner decisions) and
the MOUNT v3 wire projection of the lifecycle remain open. Do not advance to ASTRO01.7.5.

### K.3.15 E481 — profile-dependent tracking-establishment fault injection [root cause confirmed — test correction implemented, owner-confirmed]

**Owner-confirmed execution results (verbatim).** ASTRO01.7.3 baseline: NRM-HA 264/264
(127.500 s), BFT 264/264 (127.132 s), Monturita 258 passed + 6 skipped, zero failures
(118.131 s) — the successful complete host regression (including E470/E471). ASTRO01.7.4:
independent NRM-HA 283/283 (157.831 s); complete test-all NRM-HA 283/283 (157.692 s),
BFT 283/283 (158.484 s), Monturita 276 passed + 1 failed + 6 skipped (176.505 s). Total
849 tests: 842 passed, 1 failed, 6 skipped.

**The single failure** — `test_slew_and_track.SlewAndTrackTests.test_tracking_establish_
failure_leaves_positioning_incomplete` — timed out at `h.wait_status(STATUS_ERROR,
timeout=30.0)`, observed `status=2 ra_steps=14624 dec_steps=0 mres=128 fault=0 gen_fault=0
fault_reason=1 uncertain=0 tracking=0`. No PROTO01, embedded build, CDC or physical result
is inferred from this log.

**Root cause (confirmed, source level).** The test injects `host_tmc_set_microsteps_fail(1)`
and expects the positioning→tracking transition's MRES switch to fail.
`motors_microsteps_apply(m)` (`motors_microsteps.c:87`) is a no-op when `m ==
tmc2209_get_microsteps()`, so the injection is consumed only on a real MRES change. The MRES
sequence for `SlewAndTrack(5.0°, …, max_expected_dps=1.0)` is profile-dependent:

| Profile | primary | fine | tracking | post-arm switches |
|---|---|---|---|---|
| NRM-HA (300:1) | 16 | 128 | 32 | fine 16→128, tracking 128→32 |
| BFT (500:1) | 16 | 128 | 64 | fine 16→128, tracking 128→64 |
| Monturita (4:1) | 128 | none | 128 | none |

Two defects follow: **(1) NRM-HA/BFT** — the 5.0° destination is off the primary grid, so
the fine correction's 16→128 switch consumes the injection first: the fault is a
**fine-correction** failure, not a tracking-establishment failure, so the passing test did
not establish the D33 contract. **(2) Monturita** — MRES stays 128 across every phase (the
primary grid is already the finest, the fine correction is always a no-op, and
`motors_microsteps_select(1.0)` still yields 128), so no configuration change occurs and the
injection is never consumed; the operation completes normally as `status=2 (TRACKING)`.

`fault_reason=1` is the historical generator emission-delay capture (E444), not an active
fault (`fault=0 gen_fault=0`); it is not an active emission-delay fault.

**Correction (test-only).** `test/host/test_slew_and_track.py` — the fixture now uses a
**direct-primary-grid destination** (trapezoid at `max_slew_dps`, snapped onto the primary
grid via a `reachable_distance` replica) so the fine correction is a no-op, and a
**dimensioning value** that selects a tracking MRES strictly coarser than the primary MRES,
so the transition's MRES switch is the first (and only) switch after the injection is armed.
Assertions are strengthened: the definitive destination is actually reached before the
failure (`host_ra_steps() == definitive`), `positioning_completed == 0`,
`termination_reason == FAULT`, and no tracking is established.
`test/host/harness.py` — added the `host_max_slew_dps` read-only binding (the C function
already existed). No production code, profile constant, mechanical limit, timeout, admission
or synchronization semantic changed; the separate later-tracking-fault regression
(`positioning_completed == true`) is preserved.

**Validation (owner-confirmed):** the owner confirms all host tests pass after the E481
correction. No exact test count, execution duration, or unconfirmed embedded build, CDC,
protocol or physical validation result is claimed.

### K.3.16 ASTRO01.7.4 checkpoint closure — final safety and lifecycle consolidation

**Status:** E472–E481 implemented and host-validated; E478/E479 final safety assessment
complete; no genuine blocker. ASTRO01.7.4 is recommended for closure.

**Implementation and validation status (E472–E481):**

- **E472** finite-vs-continuous admission (D28), **E473** internal lifecycle, **E474**
  parameter contract, **E475** safe transition — implemented, host-validated.
- **E476** `MotorResultCode` interpretation, **E477** `positioning_completed` ordering,
  **E478** lifecycle synchronization (guarded by `motors_state_lock`, first-wins
  termination), **E479** atomic admission + fault ordering, **E480** lifecycle ownership —
  implemented, host-validated.
- **E481** profile-dependent tracking-establishment fault injection — root cause confirmed,
  test-only correction implemented, owner-confirmed.
- **DEF-01** `position_uncertain` enforced on the SlewAndTrack admission (shared v2 path
  deliberately unchanged); **DEF-05** internal STOP during ERROR. **DEF-04** (power probe
  skipped during slewing) remains explicitly deferred.

**Final E478/E479 safety assessment (source level):**

- Lock ownership: lifecycle triple and `motors_state` fields under `motors_state_lock`;
  pending intent, `motors_active_op` and `motors_resume_tracking` under `motors_admission_lock`;
  continuous-session components under the control mutex. Nested order is consistently
  `motors_state_lock → motors_admission_lock` (never reversed); the control mutex is always
  outermost. No deadlock or lock-order inversion.
- An ordinary termination cannot overwrite FAULT: `motors_mark_termination_reason`
  (`motors_motion_task.c:1120-1126`) is first-wins, and `motors_stop` (`motors_stop.c:126-171`)
  marks STOPPED only for a live, cleanly-stopped operation (never on error, never idle).
- A fault-invalidated operation cannot establish stale tracking: the coordinator consumes the
  pending intent only under `if (active && pending)` (`motors_motion_task.c:1631`), and a
  fault clears `motors_active_op` via `admission_close`, so a stale pending flag is never
  consumed.
- Residual theoretical race (documented, non-blocking): the fault re-check at
  `motors_motion_task.c:1071` is not atomic with `lifecycle_set_operation` at `:1085`, so a
  concurrent generator fault (the coordinator's `gen_hw_fault()` path, which does not take the
  control mutex) could, in a sub-microsecond window, have its FAULT reset to NONE. This is not
  a reachable defect: the fault stays observable via `s_hardware_fault` and `status == ERROR`,
  and no stale tracking is established. No production synchronization change is proposed
  (KISS/YAGNI).

**Remaining validation (not owner-confirmed):** the CDC serial-protocol suite on real
hardware, and physical/bench validation (slew smoothness, exact HOME, STOP-during-fine-
correction, MRES-transition drift, STOP during the positioning-to-tracking transition).

**Deferred (MOUNT v3, not started):** the wire projection of `operation_id` /
`positioning_completed` / `termination_reason`, the `SLEW_AND_TRACK` command dispatch/response,
the DTR-deassert → authorization-invalidation hook, gateway astronomical activation, and
firmware astronomy removal. §18 of the analysis (transition-interrupt test seam and the
carried ASTRO01.7.3 §13 owner decisions) and the E462 MOUNT v3 idempotency dependency remain
open.

**Closure recommendation:** proceed to ASTRO01.7.5. The approved development sequence
ASTRO01 → AST01 → AST02 → AST04 → AST05 is preserved; AST03 is excluded; MA08 remains a
dependency of AST05.

### K.3.17 ASTRO01.7.5.1 — MOUNT v3 migration analysis [analysis complete; no implementation]

The coordinated MOUNT v2 → MOUNT v3 migration is analyzed in
`docs/audit/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md`. Key findings:

- **Shared PROTO01 infra is reused unchanged** (CSV grammar, framing, line assembly,
  session identity + idempotency); the change is confined to the mount command catalog and
  the per-command handlers.
- **Both firmware and gateway already share the CSV transport** for all four devices
  (discriminated by `device_type`/`device_id`); the accessories are untouched (D37).
- **Full v2→v3 command mapping** and **v3 command → production `motors_*` entry point**
  established. Five incomplete internal contracts identified: an explicit-value
  `CONFIG_LIMITS` setter, an explicit `TRACKING_STOP`, `operation_id` threading into
  `SLEW_TO`, the STATE component accessors (`tracking_maintained`, per-axis
  `move_axis_*_active` / `pulse_guide_*_active`, exact `at_home`), and the `max_continuous_dps`
  capability value.
- **Result-code mapping** (`MotorResultCode` → v3 0/1/2/3/4/10/11/12/13) established,
  including the F10 `INTERNAL` resolution.
- **Blocker:** `max_continuous_dps` has no authoritative definition (§18.1 of the analysis);
  owner decision required (new per-profile field with a conservative 2.0 dps initial value
  vs. a non-conservative derived pulse-budget ceiling). Cutover staging (§18.8) is a
  scheduling decision. No production implementation begins before owner approval.

**E482–E487 registered (§18 of the analysis):**

- **E482 (confirmed defect, pending implementation):** the proposed two-call
  `motors_continuous_start` + `motors_continuous_set_base` is not atomic; a rejected base
  velocity would leave a session established. Requires a single `motors_tracking_start`
  entry; `TRACKING_UPDATE` needs a TRACKING-state guard (the §9/E472 D28 gap).
- **E483 (proposed decision):** a single `motors_state_snapshot()` accessor for the 18 STATE
  fields, with a coherent reference-velocity source (E370/E376 effective B+M+P).
- **E484 (analysis correction, applied):** `MOVE_AXIS_RENEW` is one wire request; no second
  scheduler; latency limitations and safe expiry documented.
- **E485 (analysis correction, applied):** astronomical rates stay in Go; only duplicated
  mechanical fallbacks are removed.
- **E486 (analysis correction, applied):** the no-double-renewal guarantee is the idempotency
  replay, not the absolute deadline; the cacheable set is all 14 write commands.
- **E487 (proposed decision):** the invalidation hook co-locates with the DTR-deassert
  `proto_session_reset()` (`proto_init.c:17`), not a new HANDSHAKE or a watchdog.

### K.3.18 ASTRO01.7.5.2 — BFT motor correction and experimental continuous limit [owner-confirmed; implemented]

**BFT motor step (owner-confirmed physical hardware correction):** the BFT mount physically
uses 0.9-degree stepper motors on both axes; the prior 1.8-degree configuration is obsolete.
`main/profiles/profile_bft.c` `full_step_deg` corrected `1.8f` → `0.9f`; reduction (500:1),
geometry, `max_slew_dps`, accel/decel, limits, GPIO/DIR and IRUN/IHOLD are unchanged. The
resulting BFT mechanical scale is 400 full steps/rev, 200 000 full steps/mount-rev,
~555.555556 full steps/deg and ~142 222.222 canonical units/deg (256 canonical units per
full step). No production code branches on the step angle — every conversion
(`axis_deg_per_step`, `motors_microsteps_fits`, the finite planner's `steps_per_deg`, the
fine-correction velocity) derives from `mount_profile.full_step_deg`/`gear_ratio`, so the
dynamic MRES selector re-dimensions automatically (BFT `select(3.0 deg/s)` = MRES8 ≈
13 333 STEP/s against the 20 000 Hz budget).

**Persistent-reference assessment:** no migration is required — persisted NVS values are in
degrees (operational limits via `motors_limits_save`, bit-cast floats) or are unitless
(`config_rev`); the canonical position counters are RAM-only and re-referenced via
SET_HOME. The scale change does not reinterpret any persisted canonical position.

**Experimental `max_continuous_dps` (owner-confirmed):** a per-profile
`MountProfile.max_continuous_dps` field (2.5 deg/s for NRM-HA, BFT and Monturita), profile-owned
and independently configurable — no shared global constant, no runtime config command, no
persistence. It is an experimental ceiling, **not** a physically validated maximum safe
velocity; MoveAxis functional limit (2.0), StealthChop, fixed per-session MRES/chopper and
D22 combinations are unchanged.

**E488 — continuous-velocity semantics (comment corrected):** `max_continuous_dps` is the
maximum **admitted** continuous velocity — it bounds the absolute value of each approved D22
combination (`B`, `B+M`, `B+P`, `B+M+P`) independently on both axes. It is **not** a bound on
the dimensioning input `max_expected_dps`, which may exceed it (3.0 deg/s MoveAxis sizing vs
2.5 deg/s ceiling) to reserve pulse-generation capacity margin. The `mount_profile.h` comment
is corrected; the 3.0 deg/s dimensioning parameter is not rejected, and this distinction is
preserved during MOUNT v3 continuous-admission implementation.

**E489 — host profile snapshot layout (ctypes struct corrected):** the added
`float max_continuous_dps` in the C `ProfileSnapshot` (`test/host/host_main.c`) misaligned the
mirroring Python `ctypes.Structure` in `test/host/test_profile_validate.py`, which lacked the
field. `("max_continuous_dps", C.c_float)` is inserted in the exact field order; no snapshot
mechanism is duplicated.

**Physical-evidence clarification:** the owner previously bench-tested several stepper motors
in StealthChop; some were unstable at or below ~3 deg/s, others exceeded it. The 2.5 deg/s
experimental value is based on that favorable prior experience, but the current StepperOnline
0.9° motors have **not** yet undergone those bench tests. The 2.5 deg/s per-profile
configuration is preserved; no runtime configuration, automatic chopper switching, StallGuard
monitoring or additional acceleration mechanism is introduced. The ceiling is **not**
described as production-enforced or CAPS-exposed until the corresponding MOUNT v3
implementation exists.

**Files modified:** `main/profiles/mount_profile.h` + `profile_{nrm_ha,bft,monturita}.c`;
`test/proto/profiles.py` (BFT `full_step_deg` 0.9), `test/host/test_profile_contract.py`
(BFT 0.9 + `max_continuous_dps` oracle), `test/host/host_main.c` (profile snapshot +
`host_max_continuous_dps`), `test/host/harness.py` (binding); docs (this file,
`PRODUCT_AND_ARCHITECTURE.md`, `docs/audit/Plan_Global_Mount_Firmware.md`, the migration analysis).

**Deferred physical bench validation (pending):** StealthChop resonance bands, direct-start
velocity limits, progressive velocity changes, direction reversals, loss of synchronism,
stalls and vibration (notably motors vibrating without rotating while STEP pulses continue),
position repeatability, and operation under representative load — both axes, all three
profiles. Successful pulse generation is **not** evidence of physical movement. No
StallGuard, automatic chopper switching, new acceleration mechanisms or other speculative
safety features are introduced here; the final per-profile continuous limits come from bench
evidence.

### K.3.19 ASTRO01.7.5.2 — firmware MOUNT v3 implementation [implemented; validation pending]

The firmware MOUNT v3 protocol (`PROTO_VERSION = 3`, 18 commands) and the mechanical
admission are implemented in `mount_firmware` only (mount_panel untouched).

- **E478/E479 closed:** `lifecycle_set_operation` now preserves a latched FAULT outcome
  (`motors_motion_task.c`): under `motors_state_lock` it resets `s_termination_reason` to
  NONE only when `status != ERROR`, so a fault-invalidated operation can no longer have its
  termination outcome reset by stale admission initialization.
- **Continuous ceiling (E488):** `continuous_combinations_fit` now rejects any D22
  combination whose absolute velocity exceeds `mount_profile.max_continuous_dps` (2.5 deg/s),
  independently of the pulse budget; the 3.0 deg/s dimensioning input remains valid.
- **New production entry points:** `motors_slew_to` (op-id threading), `motors_tracking_start`
  (atomic), `motors_tracking_update` (D28 guard), `motors_tracking_stop`, `motors_set_limits`
  (CONFIG_LIMITS), `motors_state_snapshot` (coherent 18-field snapshot) and
  `MOTOR_ERR_POSITION_UNCERTAIN` — all declared in `motors.h`.
- **Protocol layer:** command ids/result codes renumbered to v3 (`proto_csv.h`);
  `proto_motor_result_code` maps `MotorResultCode → wire` (INTERNAL=4, OUT_OF_RANGE=10,
  INVALID_STATE=11, POSITION_UNCERTAIN=12, INVALID_AUTHORIZATION=13); handlers rewritten for
  the 18 commands (`proto_action/control/config/state/capabilities.c`); `proto_query.c`
  removed; handshake/framing/parser reused unchanged.
- **Replay (E486):** the idempotency ring now stores and replays the **complete** response
  line (not just the result byte), and all 14 write commands are cached — a replayed
  `MOVE_AXIS_RENEW` returns the recorded outcomes without re-executing.
- **Session replacement (E487):** `proto_on_conn(false)` now co-locates
  `motors_invalidate_move_axis_authorizations()` with `proto_session_reset()`.
- **Result mapping** and the 15-field CAPS / 18-field STATE are serialized from
  `mount_profile` and `motors_state_snapshot` (no canonical/MRES/astronomical fields).

**Validation: not executed.** Full v3 wire-contract host/proto tests and host wrappers for the
new entry points remain to be added; the existing host suite needs
`MOTOR_ERR_POSITION_UNCERTAIN` in `test_slew_and_track.py` (done). The gateway (mount_panel),
astronomical activation (7.6) and C-astronomy removal (7.7) are deferred. No dual-protocol
compatibility layer exists.

### K.3.20 E493 — CDC regression suite migration to MOUNT v3 [root cause confirmed; client migrated; suite pending]

**Owner execution (verbatim):** `make -C test test-cdc` → 222 collected, 217 setup errors, 5
skipped, 2.35 s; every setup error `TransportError: handshake arity 4 != 8: '0,1,3,3'`.

**Root cause (confirmed):** the firmware is MOUNT v3 (`PROTO_VERSION = 3`) and correctly
answers the CDC client's v2 handshake (`0,<id>,2`) with the 4-field incompatibility response
(`0,<id>,3,3`); the obsolete v2 client expected the 8-field handshake and aborted before any
functional test. Not a production defect — no firmware change was made.

**Correction (test-only):** `test/proto/client.py` rewritten to MOUNT v3 (18 commands,
result codes `0/1/2/3/4/10/11/12/13`, 15-field `caps()`, 18-field degrees-based `state()`,
`config_limits`/`slew_to`/`slew_and_track`/`tracking_*`/`move_axis`/`move_axis_renew`/
`pulse_guide`/`stop`/`set_home`/`park`/`unpark`/`reset`), with a clear version-mismatch
diagnostic; `test/proto/profiles.py` migrated to the 15-field CAPS contract. The historical
coverage mapping and deferred astronomical integration are recorded in
`docs/audit/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md` §18.12.

**Remaining (not owner-confirmed):** `test/proto/conftest.py` fixtures and the ~30 CDC test
bodies must be migrated following the mapping (mechanical → v3; astronomical → Go in 7.6/1.8).
The five opt-in-skipped tests stay skipped. ASTRO01.7.5.2 stays open.

### K.3.21 E490/E494 + production integration corrections [implemented; validation pending]

- **E490 (confirmed defect, fixed):** `proto_seen_slot_t.args` was `double[4]` while
  SLEW_AND_TRACK passes five arguments. Enlarged to `PROTO_IDEM_MAX_ARGS` (5) and added
  `nargs` bounds checks in `proto_action_lookup`/`proto_action_record` before copying or
  comparing; the full-response replay ring is otherwise preserved.
- **E494 (test client, fixed):** `ProtoClient._request` is refactored into `_request_id`
  (returns the transaction id); `move_axis()` now returns the admitted authorization
  transaction id (D30) for `move_axis_renew()`. A rejected MOVE_AXIS raises `DeviceError`
  and yields no id.
- **E478/E479 (lifecycle):** `lifecycle_set_operation` is now a complete no-op when ERROR is
  latched — `operation_id`, `positioning_completed` and `termination_reason` are all
  preserved, so stale admission initialization cannot overwrite a fault's outcome.
- **E483 (snapshot):** `motors_state_snapshot` returns `bool`, acquires the control mutex
  across the generator + continuous-component + state/lifecycle reads (single boundary), and
  reports INTERNAL (never zero-valued components) when the mutex is unavailable. The finite
  positioning path now stores the admitted signed cruise reference (`slew_body`), and the
  snapshot reports it for SLEWING (E370/E376).
- **MoveAxis-from-REST operation identity (D33/D30):** `motors_move_axis_authorize` now sets
  `lifecycle_set_operation(auth_id)` (the originating MoveAxis transaction id) instead of `0`.
- **CDC fixtures:** `test/proto/conftest.py` migrated to MOUNT v3 (degrees-based
  `axis_position`, `slew_to(0,0)` homing, `at_home` exact-origin check, astronomy removed).

**Remaining (not owner-confirmed):** the ~30 CDC test-file bodies still reference removed v2
client methods and must be migrated following the §18.12 coverage mapping (mechanical → v3,
astronomical → Go). The signed MoveAxis telemetry (DEF-07) and the fine-correction velocity=0
phase distinction remain open. ASTRO01.7.5.2 stays open.

### K.3.22 E495/E496 + CDC test-body migration [in progress; validation pending]

- **E495 (fixture, fixed):** `_home_each_module` now invokes `unpark()` only when STATE is
  `parked` (UNPARK is admitted only from PARKED, D28); STOP, confirmed rest and the existing
  HOME reference are preserved.
- **E496 (fixture, fixed):** `_home_timeout` derives the HOME duration from the public
  capabilities (`max_slew_dps` + accel/decel) via the `goto_time` closed-form slew model plus
  a fixed 30 s fine-correction margin and a 60 s floor; no internal step scale is recreated
  and no timeout was inflated to conceal failures.
- **Test bodies migrated:** `test_capabilities.py` (15-field CAPS), `test_state.py` (18-field
  STATE), `test_val.py` (v3 result codes / invalid inputs), `test_prk.py` (PARK/UNPARK with
  conditional UNPARK).

**Remaining (not owner-confirmed):** `test_csv.py`, `test_stp.py`, `test_actions.py`,
`test_man.py` (renewable MoveAxis + renewal helper), `test_limits.py`, `test_ref.py`,
`test_trk.py`, `test_trk_preserve.py`, `test_session.py`, `test_move_axis_continuous.py`,
`test_gui.py`, `test_guide_effect.py`, `test_phd_calibration.py`, `test_position_diagnostic.py`,
`test_nvs_write.py` still reference removed v2 APIs; the 13 astronomical modules
(`test_got*`, `test_mer`, `test_cfg`) are deferred to Go. ASTRO01.7.5.2 stays open.

### K.3.23 E497–E500 + PARKED admission gap [in progress; validation pending]

- **E497 (exact result codes, done):** `test_val.py` asserts `DeviceError.code` against named
  constants (`RESULT_OUT_OF_RANGE`, `RESULT_INVALID_STATE`), not just "any rejection".
- **E498 (preconditions, done):** the PulseGuide-duration test establishes an admissible
  `tracking_start` session first, so the rejection is the duration, not the REST admission.
- **E499 (PARKED, done):** `test_prk.py` asserts exact `INVALID_STATE` for SLEW_TO,
  SLEW_AND_TRACK, TRACKING_START/UPDATE/STOP, and that STOP + CAPS/STATE/CONFIG_GET are
  permitted while PARKED.
- **E500 (config_rev, done):** `test_state.py` restores the revision regression — an accepted
  CONFIG_LIMITS write advances `config_rev` and CONFIG_GET/STATE agree; a rejected write does
  not (both under the `modify_limits` opt-in).
- **PARKED admission gap (production, documented — not fixed, production freeze):**
  `motors_move_axis_authorize` (no PARKED check), `motors_guide_admit`/PULSE_GUIDE and
  `motors_set_current_as_home` (sets READY, unparking) do not reject PARKED, while
  SLEW_TO/SLEW_AND_TRACK/TRACKING_* do. This violates D28/C.6 and requires owner approval
  before a production correction. The PARKED tests therefore do not assert these three.

### K.3.24 E501/E502 + E497/E500 completion [in progress; validation pending]

- **E501 (production, owner-authorized, implemented):** PARKED admission corrected —
  `motors_move_axis_authorize` rejects PARKED (`MOTOR_ERR_PARKED`), `motors_pulse_guide_start`
  requires TRACKING (`MOTOR_ERR_NOT_READY` outside TRACKING) and still rejects PARKED, and
  `motors_set_current_as_home` rejects PARKED without unparking. UNPARK (PARKED-only),
  TRACKING_UPDATE/STOP (TRACKING-only), STOP (every state) and read-only diagnostics were
  already correct.
- **E497 (done):** `test_val.py` asserts exact codes; a syntactically valid negative
  dimensioning is OUT_OF_RANGE, a NaN field is INVALID_REQUEST (strict decimal grammar).
- **E500 (done):** `test_state.py` applies a genuinely different valid CONFIG_LIMITS candidate
  (narrow RA), verifies `config_rev` advancement + CONFIG_GET/STATE agreement, restores the
  original limits, and verifies a rejected write leaves limits and `config_rev` unchanged.
- **E502 (done):** `test_state.py` compares STATE `boot_id` against the handshake identity
  (`ProtoClient.boot_id`); CAPS no longer carries `boot_id`.
- **E499 (completed):** `test_prk.py` now asserts exact `INVALID_STATE` for SLEW_TO,
  SLEW_AND_TRACK, TRACKING_START/UPDATE/STOP, MOVE_AXIS (both axes), PULSE_GUIDE and SET_HOME
  while PARKED, and that STOP + CAPS/STATE/CONFIG_GET remain available.

**Remaining (not owner-confirmed):** the ~15 mechanical test bodies (`test_csv.py`,
`test_stp.py`, `test_actions.py`, `test_man.py` + renewal helper, `test_limits.py`,
`test_ref.py`, `test_trk.py`, `test_trk_preserve.py`, `test_session.py`,
`test_move_axis_continuous.py`, `test_gui.py`, `test_guide_effect.py`,
`test_phd_calibration.py`, `test_position_diagnostic.py`, `test_nvs_write.py`) still reference
removed v2 APIs; the 13 astronomical modules are deferred to Go (mechanical assertions to be
recorded in the coverage mapping, not blanket-skipped). ASTRO01.7.5.2 stays open.

### K.3.25 E503 (SET_HOME REST) + E500 completion + E493 progress [in progress; validation pending]

- **E500 (completed):** `test_config_rev_advances_on_accepted_write` now verifies all four
  newly applied limits, wraps restoration in `try/finally`, and verifies restored limits and
  revision consistency; a failed assertion cannot leave modified limits behind.
- **E503 (verification — confirmed defect, correction proposed, NOT implemented):**
  `motors_set_current_as_home` rejects PARKED (E501) but does **not** require REST: it calls
  `motors_stop_and_wait()` from SLEWING/TRACKING, implicitly stopping an active operation and
  re-referencing it. This violates D28/C.6 ("SET_HOME | REST"; "mechanical inactivity is
  necessary"). Proposed smallest correction: after the PARKED check, reject
  `motors_state.status != MOTORS_STATUS_READY` with `MOTOR_ERR_NOT_READY` (INVALID_STATE)
  without stopping. Requires owner approval (E503 is verification-only).
- **E493 progress:** migrated `test_csv.py` (v3 raw command ids) and `test_ref.py`
  (SLEW_TO(0,0) HOME, SET_HOME deferred to host as destructive), bringing the migrated set to
  `test_capabilities`, `test_state`, `test_val`, `test_prk`, `test_csv`, `test_ref`.

**Remaining (not owner-confirmed):** `test_stp.py`, `test_actions.py`, `test_man.py`
(+ renewal helper), `test_limits.py`, `test_trk.py`, `test_trk_preserve.py`, `test_session.py`,
`test_move_axis_continuous.py`, `test_gui.py`, `test_guide_effect.py`, `test_phd_calibration.py`,
`test_position_diagnostic.py`, `test_nvs_write.py`; the 13 astronomical modules require an
explicit per-requirement Go disposition. ASTRO01.7.5.2 stays open.

### K.3.26 E503 implemented + E504 + E493 progress [in progress; validation pending]

- **E503 (production, owner-authorized, implemented):** `motors_set_current_as_home` now
  returns `MotorResultCode` and requires REST — it rejects SLEWING/TRACKING/PARKED with
  `MOTOR_ERR_NOT_READY` (→ INVALID_STATE) before any stopping or reference change, preserves
  the active-fault rejection (`MOTOR_ERR_HARDWARE_ERROR` → INTERNAL) and the
  position-uncertainty recovery (REST-only re-reference), and no longer implicitly stops an
  active operation. Callers updated (`mount_limits.c`, `proto_action.c`). Host regression
  added (`test_home_exact.py::test_set_home_rejected_while_slewing` and
  `::test_set_home_from_rest_references_origin`, via `host_set_home`).
- **E504 (done):** `test_ref.py` restores parameterized GO-HOME coverage from nonzero DEC and
  multiple positions (SLEW_TO(0,0)); GO-HOME during tracking/GOTO is recorded for Go
  integration validation.
- **E493 progress:** migrated `test_csv.py`, `test_ref.py` (earlier) — the migrated set is
  `test_capabilities`, `test_state`, `test_val`, `test_prk`, `test_csv`, `test_ref`.

**Remaining (not owner-confirmed):** `test_stp.py`, `test_actions.py`, `test_man.py`,
`test_limits.py`, `test_trk.py`, `test_trk_preserve.py`, `test_session.py`,
`test_move_axis_continuous.py`, `test_gui.py`, `test_guide_effect.py`,
`test_phd_calibration.py`, `test_position_diagnostic.py` (canonical-step based — requires
degrees-based rewrite), `test_nvs_write.py`; the 13 astronomical modules require an explicit
per-requirement Go disposition. ASTRO01.7.5.2 stays open.

### K.3.27 E505 + E493 continued [in progress; validation pending]

- **E505 (done):** `test_home_exact.py` adds SET_HOME rejection during TRACKING (session +
  reference preserved), reference preservation after rejection, and explicit recovery from an
  established `position_uncertain` condition while REST.
- **E504 (done):** `test_ref.py` verifies arrival at the intermediate mechanical destination
  before commanding the return HOME, over the parameterized signed destinations.
- **E493 progress:** migrated `test_stp.py` (STOP), `test_trk.py` (TRACKING_START/UPDATE/STOP)
  and `test_actions.py` (SLEW_TO absolute + SLEW_AND_TRACK composite). Migrated set:
  `test_capabilities`, `test_state`, `test_val`, `test_prk`, `test_csv`, `test_ref`,
  `test_stp`, `test_trk`, `test_actions`.

**Remaining (not owner-confirmed):** `test_man.py` (+ renewal helper), `test_limits.py`,
`test_trk_preserve.py`, `test_session.py`, `test_move_axis_continuous.py`, `test_gui.py`,
`test_guide_effect.py`, `test_phd_calibration.py`, `test_position_diagnostic.py` (canonical-step
→ degrees rewrite), `test_nvs_write.py`; the 13 astronomical modules (`test_got*`, `test_mer`,
`test_cfg`) need an explicit per-requirement Go disposition (mechanical assertions preserved).
ASTRO01.7.5.2 stays open.

### K.3.28 E506/E507 build integration corrections [in progress; validation pending]

**E506 (host linker, fixed):** the host harness lacked `motors_limits.c` (needed by
`host_set_home` → `motors_set_current_as_home`). Added `motors_limits.c` and
`main/utils/number_utils.c` (for `float_to_uint32`/`uint32_to_float`) to
`test/host/Makefile`, and added a host no-op NVS stub (`test/host/stubs/nvs.h`,
`nvs_open` → `ESP_ERR_NVS_NOT_FOUND`) so the production limit/validation logic runs
against profile defaults without FLASH. No production behavior changed.

**E507 (PROTO01 unit, fixed — partial):** `test/proto_unit/test_proto.c` referenced the
removed `proto_mount_result_code` (string mapping) and obsolete v2 result constants. The
string-mapping test was removed (the v3 mapping is `proto_motor_result_code(MotorResultCode)`,
a static inline in `proto_internal.h`) and replaced in `test/proto_unit/test_dispatch.c` with
the exact v3 mapping (0/1/2/3/4/10/11/12/13); `proto_query.c` was removed from the proto_unit
Makefile. The `test_dispatch.c` 21-command wire contract and `stubs.c` mount stubs still
require migration to the 18-command v3 catalog + motors stubs (remaining).

### K.3.29 E505/E508/E509 + E507 continued [in progress; validation pending]

- **E505 (done):** `test_set_home_rejected_while_tracking` is deterministic — it establishes
  the position before starting a zero-base-velocity maintained session via the new
  `host_tracking_start` wrapper (`motors_tracking_start(0,0,1,id)`), so the executed position
  is stable while TRACKING; SET_HOME returns `MOTOR_ERR_NOT_READY` and the reference is
  unchanged.
- **E508 (restored):** `test_trk.py` regains tracking restart after stop, sustained tracking
  with interleaved STATE queries, and executed mechanical displacement (±3%) — not merely the
  commanded reference velocity.
- **E509 (restored):** `test_stp.py` regains the actual-displacement precondition before STOP,
  the STOP barrier (a new operation immediately after STOP), and repeated idle STOP preserving
  the D33 lifecycle outcome.
- **E507 (partial):** `test_proto.c` string mapping removed; `test_dispatch.c` gains the
  `proto_motor_result_code` v3 mapping test; `proto_query.c` removed from the proto_unit
  Makefile. The `test_dispatch.c` 21-command wire contract and `stubs.c` mount stubs still need
  the 18-command v3 + motors-stub migration.

**Remaining (not owner-confirmed):** the full `test_dispatch` migration (18-command wire
contract + motors stubs), and the 10 mechanical CDC modules (`test_man`, `test_limits`,
`test_trk_preserve`, `test_session`, `test_move_axis_continuous`, `test_gui`,
`test_guide_effect`, `test_phd_calibration`, `test_position_diagnostic`, `test_nvs_write`) plus
the 13 astronomical dispositions. ASTRO01.7.5.2 stays open.

### K.3.30 E508/E509 completion + E493 continued [in progress; validation pending]

- **E508 (completed):** `test_trk.py` now covers low-velocity and signed executed displacement
  (±3%), the historical ~5 s sustained-tracking window, rejected updates preserving the active
  session and admitted velocity, and tracking termination at a narrowed operational limit.
- **E509 (completed):** module teardown fixtures no longer swallow STOP exceptions
  (`_quiet` fixtures now propagate), and the restored STOP regressions (actual-displacement
  precondition, STOP barrier, idle-STOP lifecycle) are preserved.
- **E493 progress:** migrated `test_limits.py` (CONFIG_LIMITS apply/restore/reject),
  `test_man.py` (renewable MOVE_AXIS: combined renewal, expiry without renewal, independent
  axes) and `test_trk_preserve.py` (manual/timed corrections preserving the maintained
  session). Migrated set (12): `test_capabilities`, `test_state`, `test_val`, `test_prk`,
  `test_csv`, `test_ref`, `test_stp`, `test_trk`, `test_actions`, `test_limits`, `test_man`,
  `test_trk_preserve`.

**Astronomical disposition (13) — deferred to Go, not blanket-skipped:**

| Modules | Requirement | Go coverage |
|---|---|---|
| `test_got.py`, `test_got_sites/speed/time/tracking/seq/guide/limits/flip/meridian.py` | GOTO, arrival, sites, UTC, tracking modes, meridian/flip, guide direction | ASTRO01.6 geometry/planning/rates/guide (validated); ASTRO01.7.6 activation; ASTRO01.8 end-to-end |
| `test_mer.py` | pier side / meridian convention | ASTRO01.6 `pierSideFromDecAxis` |
| `test_cfg.py` | site/UTC config (removed from wire) | D08/D34 (Go owns site/time) |

Mechanical assertions inside these (executed-position accuracy, STOP, HOME) are preserved in
the migrated mechanical modules.

**Remaining (not owner-confirmed):** `test_session.py`, `test_move_axis_continuous.py`,
`test_gui.py`, `test_guide_effect.py`, `test_phd_calibration.py`, `test_position_diagnostic.py`
(canonical-step → degrees rewrite), `test_nvs_write.py`; and the `test_dispatch`/`stubs.c`
18-command v3 migration (E507). ASTRO01.7.5.2 stays open.

### K.3.31 E510–E512 correction [in progress; validation pending]

- **E510 (done):** `_assert_displacement` now uses `abs(delta - expected) <= 0.03 *
  abs(expected)`, and `test_tracking_signed_velocity` reuses it — the negative-displacement
  bound-reversal is removed.
- **E508 (completed):** `test_tracking_terminates_at_limit` now verifies REST, terminated
  maintained tracking, `termination_reason == limit` and position within the narrowed limit.
- **E511 (done):** `test_limits.py` restores DEC MoveAxis limit enforcement — the manual
  correction is renewed with its original authorization id until the limit terminates it, and
  the limit is verified to genuinely narrow the envelope.
- **E512 (done):** `test_trk_preserve.py` restores parameterized per-axis manual corrections,
  simultaneous both-axis manual corrections, signed timed corrections, and manual/redundant
  cancellation preserving the maintained session.

**Remaining (not owner-confirmed):** `test_session.py`, `test_move_axis_continuous.py`,
`test_gui.py`, `test_guide_effect.py`, `test_phd_calibration.py`, `test_position_diagnostic.py`
(degrees rewrite), `test_nvs_write.py`; the `test_dispatch`/`stubs.c` 18-command v3 migration
(E507); the 13 astronomical dispositions remain deferred (not validated). ASTRO01.7.5.2 stays
open.

### K.3.32 E513–E515 host regression corrections [in progress; validation pending]

**Owner execution (verbatim):** `make -C test/host test-all` (NRM-HA) → 287 executed, 280
passed, 7 failed, 167.891 s. Compilation/linking succeeded (E506 validated for NRM-HA). All
four SET_HOME tests passed (E503/E505 favorable host evidence). BFT/Monturita not run.

- **E513 (fixtures migrated):** `test_unexpected_limit_invalidates_authorizations` uses an
  admissible 2.0 deg/s (with a 0.4° limit); `test_power_loss_recovery_clears_admitted_components`
  uses an effective B+M of 2.0 deg/s; `test_simultaneous_bmp_composition` uses
  B=M=P=0.5 deg/s — all within the 2.5 deg/s continuous ceiling while preserving the original
  regression intent.
- **E514 (session preconditions):** the three idle-guide tests now establish a maintained
  TRACKING session (via `_start_tracking` / `host_mount_tracking`) before the guide, matching
  the D28/E501 PULSE_GUIDE TRACKING requirement.
- **E515 (oracle corrected):** `test_move_axis_from_rest_resets_lifecycle` now expects the
  originating authorization id (1) as the principal `operation_id` (D30/D33/E491), not 0.

**E513 refinements (this revision):** `test_unexpected_limit_invalidates_authorizations` now
asserts `termination_reason == LIMIT` (via `host_termination_reason`) and tightens the
proximity to (0.3, 0.5)° so lease expiry (~0.5°) cannot produce a false positive;
`test_power_loss_recovery_clears_admitted_components` uses B+M = 2.5 deg/s (1.25 + 1.25) so a
stale component still makes the post-recovery guide exceed the ceiling and fail — the
discrimination is preserved.

### K.3.33 E516/E517 Monturita host regressions [corrected; validation pending]

**Owner execution (verbatim):** `make -C test/host test-all` — NRM-HA 287/287 (163.900 s),
BFT 287/287 (159.487 s), Monturita 287 executed / 276 passed / 5 failed / 6 skipped
(153.649 s); total 861 / 850 passed / 5 failed / 6 skipped. E513–E515 now pass on all three
profiles; E503/E505/E506 host validation succeeded.

**E516/E517 root cause (confirmed):** Monturita (4:1) has `steps_per_dps = 4/1.8 = 2.222`, so
at the finest MRES the pulse-budget capacity is `20000 / (2.222 × 128) ≈ 70.3 deg/s`, far above
the 2.5 deg/s continuous ceiling. The D22 selective-rejection and velocity-above-dimensioning
fixtures scaled their coefficients by the pulse-budget `_capacity()`, producing |velocities|
(e.g. `0.4 × 70.3 ≈ 28 deg/s`) that the 2.5 deg/s ceiling rejects — the setup guide itself was
inadmissible. On NRM-HA/BFT the pulse budget is below 2.5, so the ceiling is not reached.

**Correction (test-only):** added `_effective_capacity()` = `min(_capacity(),
max_continuous_dps)` and used it in `_assert_d22_rejection` and
`test_velocity_above_dimensioning_accepted`. On Monturita this scales by the binding 2.5 deg/s
ceiling; on NRM-HA/BFT the pulse budget remains the binding constraint (unchanged). No
production, profile, ceiling or MRES change.

### K.3.34 Owner host validation — E503/E505, E506, E513–E517 host-validated

**Owner confirms:** all host regression tests pass across NRM-HA, BFT and Monturita. The
E516/E517 effective-capacity fixture correction is accepted. No exact final test count or
execution duration beyond the owner-supplied figures in K.3.33 is claimed here.

**Host-validated (owner-confirmed):** E503/E505 (SET_HOME REST admission + host tests),
E506 (host build/link), E513–E515 (continuous-ceiling / PULSE_GUIDE-TRACKING / MoveAxis
operation-id fixtures), E516/E517 (Monturita effective-capacity fixtures).

**Remaining (not owner-confirmed):** E507 (PROTO01 unit `test_dispatch.c` + `stubs.c`
18-command migration), E493 (the 7 mechanical CDC modules: `test_session`,
`test_move_axis_continuous`, `test_gui`, `test_guide_effect`, `test_phd_calibration`,
`test_position_diagnostic`, `test_nvs_write`), and the 13 astronomical dispositions. The
lifecycle/atomic-admission/coherent-snapshot/replay/logical-session findings (E478/E479,
E482/E483, E486/E487, E492) remain open pending evidence. ASTRO01.7.5.2 stays open.

### K.3.35 E507 dispatch suite migrated [in progress; validation pending]

- `test/proto_unit/stubs.c` now stubs the MOUNT v3 motors entry points (with `g_slew_to_calls`,
  `g_slew_and_track_calls`, `g_tracking_start/stop_calls`, `g_move_axis_calls`,
  `g_set_home_calls`), adds a controllable per-axis renewal result (`stub_set_renew_results`)
  for E492, and completes the canned profile with `max_continuous_dps = 2.5` and an `at_home`
  snapshot.
- `test/proto_unit/test_dispatch.c` is migrated to the 18-command v3 wire contract: handshake
  proto 3, `MotorResultCode → wire` result mapping, the five-argument SLEW_AND_TRACK replay +
  fifth-argument collision (E490), and the 18-command literal wire cases (CAPS/STATE/CONFIG_GET/
  CONFIG_LIMITS/SLEW_TO/TRACKING_*/SLEW_AND_TRACK/MOVE_AXIS/RENEW/PULSE_GUIDE/STOP/SET_HOME/
  PARK/UNPARK/RESET).

**Note:** the exact CAPS/STATE literal wire cases are computed from the canned profile/stubs and
require owner compilation to confirm the serialization matches the production handlers.

**Remaining (not owner-confirmed):** the 7 mechanical CDC modules (`test_session`,
`test_move_axis_continuous`, `test_gui`, `test_guide_effect`, `test_phd_calibration`,
`test_position_diagnostic`, `test_nvs_write`) and the 13 astronomical dispositions. The
lifecycle/atomic-admission/coherent-snapshot/replay/logical-session findings (E478/E479,
E482/E483, E486/E487, E492) remain open. ASTRO01.7.5.2 stays open.

### K.3.36 E492 correction + E507 renewal coverage [in progress; validation pending]

- **E492 (production, owner-authorized, implemented):** `proto_handle_move_axis_renew` no
  longer maps every non-OK result to per-axis `13`. An internal failure
  (`MOTOR_ERR_HARDWARE_ERROR` on either axis) now returns the command-level `INTERNAL` (4)
  response; only `MOTOR_ERR_INVALID_AUTHORIZATION` produces per-axis `13`. A partial renewal
  (one axis renewed, the other failed internally) is reported as INTERNAL — the successful
  axis's deadline is already extended and is not rolled back.
- **E507 renewal coverage (added):** `test_dispatch.c` now exercises combined renewal outcomes
  (both OK, RA/DEC independently rejected, both rejected), zero-id forwarding, command-level
  internal failure, identical replay without re-execution, and renewal collision — using the
  controllable `stub_set_renew_results`/`g_renew_calls` (no duplicated authorization logic).
  `test_rejection_side_effects` now uses a controlled `motors_slew_to` result to verify the
  OUT_OF_RANGE mapping, and `test_malformed_not_executed` verifies a malformed request never
  invokes the motor operation.

### K.3.37 E518 + E492/E507 final verification [in progress; validation pending]

- **E518 (fixed):** `test_payload_field_errors` now uses a genuinely malformed
  TRACKING_UPDATE request (`7,3,1,0,99` — extra field) instead of the structurally valid
  `7,3,1,99`.
- **E492 (hardened):** `proto_handle_move_axis_renew` treats any non-`MOTOR_OK`, non-
  `MOTOR_ERR_INVALID_AUTHORIZATION` per-axis result (including `MOTOR_ERR_HARDWARE_ERROR`) as
  the command-level `INTERNAL` response — no unexpected non-OK result is reported as a
  successful renewal.
- **E507 id forwarding:** `stubs.c` now captures the forwarded per-axis authorization ids
  (`stub_last_ra/dec_renew_id`), and `test_dispatch.c` asserts original-id forwarding
  (including zero ids) via `test_renewal_id_forwarding`.

### K.3.38 E519 + E492/E507 completion [in progress; validation pending]

**Owner execution (verbatim):** `make -C test test-proto` — C parser/framing 124 checks 0
failures; C dispatch 101 checks 0 failures; Python client 11 tests, 5 errors (all MOUNT v2
handshake fixtures). The C validation is recorded; the complete `test-proto` target is **not**
marked passed (the Python errors remain to be re-validated).

- **E519 (fixed):** `test/proto/client_checks.py` migrated to MOUNT v3 (proto 3 handshake
  fixtures) and adds an explicit MOUNT v2 incompatible-version rejection test (the normative
  four-field `0,1,3,2` response).
- **E492/E507 (completed):** `test_dispatch.c` now covers RA and DEC internal failure →
  INTERNAL, and identical INTERNAL-response replay without additional motor calls.

### K.3.39 Owner validation — host + PROTO01 accepted

**Owner confirms:** the complete `make -C test test-proto` target now passes (E507, E518, E519
validated), and all host regression tests pass across NRM-HA, BFT and Monturita (previously
recorded). No final execution counts or durations beyond the owner-supplied figures are claimed
here. The favorable E490/E492 protocol regression evidence is recorded without claiming
complete integrated or physical validation.

**Owner-validated:** E507 (PROTO01 dispatch suite), E518 (malformed-request fixture),
E519 (Python client handshake migration); plus the earlier host-validated E503/E505, E506,
E513–E517.

### K.3.40 E493 completion — the seven mechanical CDC modules + astronomical disposition

**E493 (completed):** the seven remaining mechanical CDC modules are migrated to MOUNT v3 and
the astronomical CDC tests are given an individual disposition.  No firmware or mount_panel
change; this is test-migration only.

- `test_session.py` — a long mixed *mechanical* session (TRACKING_START → signed PULSE_GUIDE →
  TRACKING_STOP → SLEW_TO → STOP → PARK/UNPARK → SLEW_TO(0,0)); site/time, celestial guide
  directions and tracking modes dropped (Go).
- `test_move_axis_continuous.py` — degrees-based quantitative MoveAxis executor: constant-speed
  proportionality, 10/20 Hz re-authorization (no rejection), variable-speed sequences, extremely
  low speed + prompt STOP, axis independence, maximum-speed (one/both axes) and lifecycle
  (STOP-keeps-position-exact, SLEW_TO-rejected-INVALID_STATE, PARK-preempts).  Positions are
  asserted in executed degrees (D32); the sub-step fractional-accumulation property is
  host-covered (`test_step_generator.py`).  Renewable authorization is exercised via
  MOVE_AXIS_RENEW with the originating id.
- `test_gui.py` — signed PULSE_GUIDE on both axes, signed velocity, duration-controlled
  completion, rejection while parked / without tracking, ceiling rejection; guide-rate config
  and celestial directions dropped (D34).
- `test_guide_effect.py` — PULSE_GUIDE displacement ≈ velocity × duration, slow-velocity
  "never accepts without moving", signed direction, position-exactness; pier-side/flip/limit
  geometry dropped (Go/host).
- `test_phd_calibration.py` — a mechanical calibration-like signed-correction sequence (West/
  East on RA, North/South on DEC) over one session, asserting baseline drift, per-pulse degree
  displacement and net-zero symmetric return; the precise step/quantum counts and the
  direction-selection/backlash ordering are host/Go-covered.
- `test_position_diagnostic.py` — degrees-based diagnostic (round-trip net-zero, continuous
  MoveAxis, simultaneous MoveAxis, HOME-returns-to-origin); step/microstep observations dropped
  (host-covered).
- `test_nvs_write.py` — repeated CONFIG_LIMITS NVS writes (the only remaining wire-reachable
  NVS write, C.6-rest) then tracking-advance validation; the v2 "site write during active
  tracking" path is removed (D08/D34), so the FLASH-write-concurrent-with-step-stream property
  is now hardware/bench only.

**Individual astronomical disposition (12 files, deferred to Go — D06/D07/D08/D34):** the v2
astronomical CDC tests are preserved on disk but excluded from collection by a documented
`collect_ignore` in `test/proto/conftest.py`.  This is an explicit deferral, not a
capability-driven skip: those assertions can never run against a v3 mount and are covered by the
Go ASTRO01.6 geometry/tracking-rate/guide-direction tests plus 7.6/1.8 integration
(`test_cfg`→site/time D08; `test_got*`/`test_mer`→GOTO/flip/pier-side/meridian/sites/speed/time
→ geometry + DestinationSideOfPier; `test_got_tracking`→SLEW_AND_TRACK already in
`test_actions.py`; `test_got_guide`→removed, v3 PULSE_GUIDE requires TRACKING; `test_got_limits`
→ mechanical limits already in `test_limits.py`).  The standalone `smoke.py` tool was migrated
to the v3 client.  No historical assertion was silently deleted.

**E508/E509/E511/E512 (already complete in the migrated files):** `test_trk.py`
(`test_tracking_terminates_at_limit`), `test_stp.py` (`test_stop_preserves_position` with the
actual-displacement precondition), `test_limits.py` (`test_dec_move_axis_stops_at_limit`),
`test_trk_preserve.py` (parameterized per-axis manual corrections).

### K.3.41 Production findings review — E478/E479, E482, E483, E486, E487 (source evidence)

Reviewed separately against production code; none is closed merely because host or protocol unit
tests pass.  The earlier "E478/E479 closed / E483/E487 fully implemented" wording was premature
and is corrected here.

- **E478/E479 (admission + fault-publication ordering) — OPEN, safety-proven not atomic.** The
  ERROR guard is necessary but **not sufficient** evidence of atomic admission.  Proven pieces:
  `motors_enter_hardware_fault` (`motors_enter_error_state.c:43`) latches the fault flag and
  publishes ERROR + generator inhibit under `motors_state_lock`, then calls
  `motors_mark_termination_reason(MOTORS_TERM_FAULT)` (first-wins, `motors_motion_task.c:1338`);
  `lifecycle_set_operation` (`motors_motion_task.c:263`) is a complete no-op while ERROR, so it
  cannot reset a latched FAULT to NONE.  **Residual (not proven atomic):** the fault re-check at
  `motors_motion_task.c:1090`/`:1147` is not atomic with `lifecycle_set_operation` at
  `:1104`/`:1152` — an asynchronous fault can land between the successful generator publication,
  the pending-intent publication and the operation-identity publication, so an operation can
  `return OK` while the mount latches ERROR + FAULT concurrently.  This is safe (the fault
  inhibits the generator; the coordinator consumes pending intent only under `active && pending`;
  `termination_reason` stays FAULT first-wins), but it is a residual theoretical
  fault-ordering race, not a proven-atomic admission.  Recorded, non-blocking (the analysis §18.9
  race), not closed.

- **E482 (REST-only TRACKING_START + pre-validation) — IMPLEMENTED, one residual.** 
  `motors_tracking_start` (`motors_motion_task.c:1161`) runs `tracking_params_valid` (dimensioning
  + D22 base velocities via `continuous_combinations_fit`, `:1020`) before any side effect and
  requires REST (refuses TRACKING, `:1178`).  `tracking_establish` (`:766`) = `motors_continuous_start`
  (session) + `motors_continuous_set_base` (publish).  **Residual:** a publication failure in the
  second call (e.g. a concurrent fault) leaves `s_continuous_active` set with base 0, but the fault
  latches ERROR so the partial session is inert; not a safety defect, but the partial-session
  cleanup on fault is not explicit.  No change proposed (production frozen).

- **E483 (coherent snapshot) — IMPLEMENTED, one ordering gap.** `motors_state_snapshot`
  (`motors_motion_task.c:1244`) captures generator snapshots, continuous components and published
  state + lifecycle under `motors_control_lock` (then `motors_state_lock` nested).  **Gap:** `out->power`
  is `motors_has_power()` read **after** `motors_control_unlock()` (`:1288` vs `:1276`), so power
  (a cached value updated by the asynchronous runtime probe) is sampled outside the mutex
  boundary.  It is not a continuous/generator component, so this is a staleness gap, not a
  coherence-of-motion defect; recorded, not corrected (production frozen).

- **E486 (replay) — unit-tested; integrated replay pending.** `proto_seen_slot_t.response`
  (`proto_session.c:38`) stores the complete recorded response and `proto_action_lookup` (`:114`)
  replays it for a matching (id, cmd, args) without re-execution — validated by the E507 dispatch
  tests.  **Distinction:** the unit tests prove duplicate-response behavior; the integrated replay
  (gateway retry → ring) and the session-clear-on-replacement lifecycle remain pending 7.5.4/7.5.5.

- **E487 (session replacement) — IMPLEMENTED for DTR-deassert; scope recorded.** `proto_on_conn(false)`
  (`proto_init.c`) co-locates `proto_session_reset()` with
  `motors_invalidate_move_axis_authorizations()`.  `motors_invalidate_move_axis_authorizations`
  clears unconditionally and latches a fault on publication failure (no silent path).  **Scope:**
  DTR-deassert is the sole USB-CDC logical-session boundary — reboot clears all RAM state, a
  repeated handshake on the same session is not a replacement (analysis §18.7), and ordinary
  communication loss does not invalidate (authorizations expire by deadline, D24).  The "every
  logical session replacement invalidates" claim therefore holds only because DTR-deassert is the
  single replacement signal for this transport; no global watchdog or redundant session machinery
  is introduced (and none is proposed).

**Conclusion:** no confirmed production **defect** requires a code correction or owner
authorization; the residuals above are documented theoretical/ordering gaps, not safety defects.
E478/E479 are **reopened** (safety-proven, atomicity not proven); E482/E483/E486/E487 remain
implemented-but-open pending integrated gateway validation (7.5.4/7.5.5) and physical/bench
validation.  ASTRO01.7.5.2 stays open.

### K.3.42 Modified-file inventory (ASTRO01.7.5.2 test migration)

Test-only and documentation changes (no firmware or mount_panel change):

- `test/proto/test_session.py`, `test/proto/test_move_axis_continuous.py`,
  `test/proto/test_gui.py`, `test/proto/test_guide_effect.py`,
  `test/proto/test_phd_calibration.py`, `test/proto/test_position_diagnostic.py`,
  `test/proto/test_nvs_write.py` — migrated to MOUNT v3 (mechanical, degrees-based).
- `test/proto/conftest.py` — `collect_ignore` for the 12 deferred astronomical CDC tests.
- `test/proto/smoke.py` — migrated to the v3 client.
- `test/README.md` — structure updated (migrated mechanical modules; deferred astronomical files).
- `docs/audit/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md` §18.12–18.13 — completion + validation
  milestones + individual astronomical disposition.
- `docs/audit/ASTRO01_AUDIT.md` — K.3.40–K.3.42.

**Owner-side validation commands (CDC, real hardware — HOME-preservation rules apply):**

```sh
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
make -C test test-cdc NRM_TEST_PROFILE=bft
make -C test test-cdc NRM_TEST_PROFILE=monturita
# optional: the deferred astronomical files must not be collected (collect_ignore):
cd test/proto && python3 -m pytest --collect-only -q
# the migrated continuous-MoveAxis group alone:
make -C test test-cdc-move-axis NRM_TEST_PROFILE=nrm_ha
```

No test was executed, built, flashed or run against hardware by this audit; the owner performs
all execution manually.

### K.3.43 E520/E521 CDC fixture corrections + E512 sub-coverage

**E520 (MoveAxis maximum, corrected — test-only).** `test_move_axis_continuous.py` derived its
maximum manual velocity from CAPS `max_continuous_dps` (2.5 deg/s), conflating three independent
approved parameters: the MoveAxis functional ceiling (2.0, `MOTORS_MOVE_AXIS_MAX_DPS`), the
mechanical continuous ceiling (2.5, `max_continuous_dps`, the D22 B+M+P bound) and the
experimental MRES dimensioning speed (3.0, `MOTORS_MOVE_AXIS_MRES_DPS`).  The 0.85 fraction of
2.5 (2.125 deg/s) and the maximum-speed 2.5 deg/s were inadmissible MoveAxis requests.  Corrected
to `_max_dps(caps) = min(2.0, max_continuous_dps)` with a module constant
`_MOVE_AXIS_MAX_DPS = 2.0`; `test_position_diagnostic.py` now uses the same ceiling for its
conservative manual rates.  Maximum-speed and signed-displacement coverage preserved.  No
production, profile or ceiling change.

**Flagged production discrepancy (source evidence, owner authorization required for any fix):**
the v3 MoveAxis admission path (`motors_move_axis_authorize` → `motors_continuous_start`/
`motors_continuous_set_manual` → `continuous_combinations_fit`, `motors_motion_task.c:297`/`:483`)
enforces only `max_continuous_dps` (2.5) on the B+M combination; it does **not** separately
enforce `MOTORS_MOVE_AXIS_MAX_DPS` (2.0).  `MOTORS_MOVE_AXIS_MAX_DPS` is checked only in the
obsolete v2 entry points (`motors_move_axis_speed.c:36`/`:89`).  A MoveAxis setpoint of e.g.
2.4 deg/s (base 0) is therefore admitted over the wire, contradicting the normative MoveAxis
ceiling (2.0, PROTO01 `MoveAxis ±2 deg/s`).  This was flagged as unresolved in §16.3 and is now
confirmed.  **Minimal proposed correction (not applied):** reject `|velocity_dps| >
MOTORS_MOVE_AXIS_MAX_DPS` at the top of `motors_move_axis_authorize` with `MOTOR_ERR_OUT_OF_RANGE`,
before the continuous admission.  No change is made (production frozen); this requires an
explicit owner decision on whether the v3 MoveAxis path must enforce the 2.0 functional limit
separately from the 2.5 continuous ceiling.

**E521 (renewable measurement fixtures, corrected — test-only).** `_measure_axes()` and
`_run_sequence()` started renewal only after the first-displacement observation, so a slow first
step could let the 250 ms authorization expire before measurement.  Corrected: renewal now runs
from the instant the authorization is granted (covering the initial displacement detection), each
per-axis renewal outcome is verified (`_renew` asserts `ra_outcome`/`dec_outcome == 0` for active
axes), and an expired authorization is asserted, never silently re-authorized.  The tolerance
model no longer cites the obsolete double-buffered ~40 ms batch debt: it is grounded in the REF02
GPTimer executor (Q28.36, one emission opportunity ~50 µs) plus the CDC cancel/STATE round-trip
(`_COMMIT_S = 0.02`) and a fixed degree quantization floor (`_QUANT_DEG = 0.01`).  The single
outstanding-request contract is preserved (one combined MOVE_AXIS_RENEW per call).

**E512 sub-coverage (added).** `test_trk_preserve.py` now also asserts (a) natural PULSE_GUIDE
expiry leaves the maintained session intact (`test_pulse_guide_expiry_preserves_tracking`,
parameterized per axis), and (b) cancelling a manual correction does not cancel an unrelated
timed correction (`test_manual_cancellation_preserves_timed_correction`).

**E508/E509/E511/E512 verified against actual test bodies:** E508
(`test_trk.py::test_tracking_terminates_at_limit` — narrowed limit, `termination_reason == "limit"`,
`finally` restore + STOP), E509 (`test_stp.py::test_stop_preserves_position` — actual-displacement
precondition before STOP), E511 (`test_limits.py::test_dec_move_axis_stops_at_limit` — renewal-until-
limit, `termination_reason == "limit"`, `finally` restore + STOP), E512 (`test_trk_preserve.py`
per-axis manual/timed composition + the two additions above).  The twelve deferred astronomical
files remain preserved under `collect_ignore`; their validated Go ASTRO01.6 math is distinguished
from the pending integrated 7.6/1.8 regression coverage.

### K.3.44 CDC collection accepted + E522 MoveAxis ceiling enforced + E521 timing

**Owner confirms:** `python3 -m pytest --collect-only -q` succeeds — recorded as successful CDC
*collection* (the migrated modules import and collect cleanly), **not** functional CDC validation
(no hardware execution is claimed).

**E522 (owner-authorized, production + tests).** The confirmed MoveAxis functional-ceiling defect
(K.3.43) is corrected in `motors_move_axis_authorize` (`main/motors/motors_motion_task.c`): a
non-finite or `|velocity_dps| > MOTORS_MOVE_AXIS_MAX_DPS` (2.0) request now returns
`MOTOR_ERR_OUT_OF_RANGE` **before** any admission or publication side effect, never replacing an
already-admitted correction or authorization.  The boundary is inclusive (±2.0 admitted).
Preserved unchanged: finite-value validation, signed velocities, the D22 composition checks, the
selected-MRES pulse budget and fixed StealthChop.  The three independent parameters remain
distinct (MoveAxis 2.0 / continuous 2.5 / MRES dimensioning 3.0).  The wire result is
`MOTOR_ERR_OUT_OF_RANGE` → `PROTO_RESULT_OUT_OF_RANGE` (10) via `proto_motor_result_code`
(`main/proto/proto_internal.h`).

**E522 host regression tests (added, `test/host/test_move_axis_authorization.py`):**
`test_ceiling_admits_signed_within_range`, `test_ceiling_inclusive_boundary` (±2.0),
`test_ceiling_rejects_immediately_above` (±2.01 → OUT_OF_RANGE, no session/auth/motion),
`test_ceiling_rejected_replacement_preserves_authorization` (auth id + deadline + renewability
preserved), `test_ceiling_rejects_nonfinite` (NaN/Inf → OUT_OF_RANGE).  No broader production
change.

**E521 (timing documentation corrected — test-only).** The fixture no longer claims renewal
starts immediately upon admission: the first renewal follows two MOVE_AXIS requests plus the
`wait_slewing`/`axis_position` reads (a bounded interval of four sequential CDC round-trips, far
below the 250 ms lifetime).  The REF02 timing distinction is corrected: the emission-opportunity
tick is **25 µs** (`gen_hw_tick_period()` = `GEN_EMIT_US`), and the normal per-axis pulse budget
is **20 000 pulses/s** (`GEN_NORMAL_PULSE_HZ = 1e6/(2×25)`, i.e. one pulse every two 25 µs
ticks).  Individual per-axis renewal-outcome assertions are preserved; an expired authorization
is never silently resurrected.

**Remaining findings preserved open:** E478/E479, E482/E483 and E486/E487 remain open per K.3.41;
no concurrent-safety guarantee is described as proven beyond the documented source evidence.

### K.3.45 E522 owner-validated (host + PROTO01)

**Owner confirms** both regression targets pass after the E522 production correction:
`make -C test/host test-all` and `make -C test test-proto`.  Recorded as owner-validated; no exact
execution count or duration is invented.  E522 (MoveAxis functional-ceiling enforcement in
`motors_move_axis_authorize` + its host regression tests) is thereby owner-validated at the host
and PROTO01 level; the CDC (hardware) level remains pending.

### K.3.46 Final production audit — outstanding findings

A complete source-level review of the outstanding findings.  Each is classified as **verified
correction** (source evidence confirms the fix), **unresolved hypothesis** (documented residual,
safe but not proven atomic), or **deferred integration** (implemented, awaiting gateway/hardware
validation) — never "closed" merely because host or protocol unit tests pass.

**E478 — Lifecycle synchronization — verified correction.**
- *Evidence:* `s_operation_id`/`s_positioning_completed`/`s_termination_reason` are guarded by
  `motors_state_lock` (`lifecycle_set_operation` `motors_motion_task.c:263`, `motors_mark_termination_reason`
  `:1338`, accessors `:1313-1332`); `motors_mark_termination_reason` is first-wins (only sets when
  NONE); `lifecycle_set_operation` is a no-op while ERROR.
- *Contract:* D33/E375 (principal-operation lifecycle projected in STATE).
- *Ordering:* lifecycle writes and the fault path (`motors_enter_hardware_fault`, `motors_enter_error_state.c:43`)
  both serialize on `motors_state_lock`, so a latched FAULT is never reset to NONE by a later admission.
- *Status:* the original E478 concern (a lifecycle reset overwriting a latched FAULT) is fixed at source.
- *Correction:* none.
- *Coverage:* host `test_move_axis_authorization.py::test_unexpected_limit_invalidates_authorizations`
  (termination_reason == LIMIT) and the fault-invalidation cases.

**E479 — Atomic operation admission — unresolved hypothesis (safe, non-atomic).**
- *Evidence:* `motors_slew_and_track` (`:1039-1108`) and `motors_tracking_start` (`:1161-1195`)
  re-check `motors_has_hardware_fault()`/`motors_status_is_error` after generator publication, but
  that check is **not** atomic with `lifecycle_set_operation`; the coordinator checks `gen_hw_fault()`
  first each loop (`:1903`) and consumes pending intent only under `active && pending` (`:1861`).
- *Contract:* D28/D33; the §18.9 residual race.
- *Ordering:* admission → generator publication → fault re-check → `lifecycle_set_operation`.  An
  asynchronous fault may land between the re-check and the identity publication, so an operation can
  `return OK` while the mount concurrently latches ERROR + FAULT.
- *Status:* safe but not proven atomic (fault inhibits the generator; `termination_reason` is
  first-wins FAULT; pending intent is not consumed under fault).  **Not closed.**
- *Correction:* none required (the residual is theoretical; tightening it would add lock nesting
  that KISS/YAGNI rejects).
- *Coverage:* host `test_slew_and_track.py` fault-ordering cases; a fault-during-composite case
  documents the residual (no code change).

**E482 — Initial tracking establishment — verified correction (one residual).**
- *Evidence:* `motors_tracking_start` validates `tracking_params_valid` (dimensioning + D22 base
  velocities, `:1020-1033`) before any side effect and requires REST (`:1178`); `tracking_establish`
  (`:766-782`) = `motors_continuous_start` + `motors_continuous_set_base` + the `ra_speed`/`dec_speed`
  publish; `motors_tracking_update` refuses unless TRACKING (`:1199`).
- *Contract:* D29 (atomic TRACKING_START), D22 (base velocities), D28 (REST-only).
- *Ordering:* pure pre-validation → control mutex → state-dependent checks → establish → lifecycle.
- *Status:* the atomic pre-validation is in place.  Residual: a publication failure in the second
  `tracking_establish` call leaves `s_continuous_active` set with base 0, but the fault latches ERROR
  so the partial session is inert.
- *Correction:* none (fault-path cleanup; production frozen).
- *Coverage:* host `test_unified_tracking.py` / `test_slew_and_track.py` TRACKING_START admission and
  rejected-candidate-preserves-state cases.

**E483 — Coherent STATE snapshot — verified correction (one ordering gap).**
- *Evidence:* `motors_state_snapshot` (`:1244-1306`) captures generator snapshots + continuous
  components under `motors_control_lock`, then published state + lifecycle under `motors_state_lock`
  (nested); `proto_handle_state` serializes after release and returns INTERNAL when the control mutex
  is unavailable.  `out->power` (`:1288`) is `motors_has_power()` read **after** `motors_control_unlock()`
  (`:1276`), and `motors_has_power()` (`motors_power.c:30`) returns a cached non-atomic `static bool`
  written by the async probe.
- *Contract:* D32/E483 (one coherent 18-field pass under the existing locks).
- *Ordering:* control mutex → generator + continuous → state lock → published state/lifecycle → unlock
  → power (outside; cached async liveness value).
- *Status:* coherence-of-motion is verified; power is a liveness indicator, not a motion component, so
  the outside-mutex read is a benign staleness gap, not a coherence defect.
- *Correction:* none required (production frozen; moving the read inside the mutex would not change the
  cached value's staleness).
- *Coverage:* PROTO01 dispatch snapshot cases (18-field layout, no zero-fill → INTERNAL on mutex failure).

**E486 — Integrated replay semantics — deferred integration (unit-verified).**
- *Evidence:* `proto_seen_slot_t.response` (`proto_session.c:38`) stores the complete recorded
  response; `proto_action_lookup` (`:114`) returns REPLAY for a matching (id, cmd, args) without
  re-execution; `proto_action_record` (`:156`) stores it; `proto_session_reset` (`:94`) clears the ring.
- *Contract:* PROTO01_COMMON §4 (complete-response replay for the write set), D24/D30 (no double-renew).
- *Ordering:* dispatch → lookup (REPLAY/COLLISION/MISS) → execute+record on MISS only.
- *Status:* duplicate-response behavior is unit-verified (E507); the integrated gateway-retry → ring and
  session-clear-on-replacement are **deferred** to 7.5.4/7.5.5.
- *Correction:* none (the ring is complete).
- *Coverage:* E507 `test_dispatch.c` replay + collision cases (present); integrated gateway replay
  deferred.

**E487 — Logical session replacement and authorization invalidation — verified for the boundary.**
- *Evidence:* `proto_on_conn(false)` (`proto_init.c:12-23`) co-locates `proto_session_reset()` with
  `motors_invalidate_move_axis_authorizations()`; that function (`motors_motion_task.c:602`) removes only
  the renewable manual components + authorizations, latches a fault on publication failure, and no-ops
  without authorizations; base tracking and unrelated timed corrections are preserved.
- *Contract:* PROTO01_COMMON §8, E467 (selective invalidation), D24/D30.
- *Ordering:* DTR-deassert → ring+handshake reset + selective invalidation.  Reboot clears RAM; a
  repeated handshake is not a replacement; ordinary comm-loss expires by deadline (no invalidation).
- *Status:* verified for DTR-deassert as the sole USB-CDC logical-session boundary; the gateway-side
  reconciliation is deferred to 7.5.4.
- *Correction:* none (no redundant watchdog/session machinery).
- *Coverage:* host `test_session_replacement_selective_invalidation` and
  `test_session_replacement_noop_without_auth` (present); CDC session-replacement deferred.

**E521 — CDC renewal timing — verified correction.**
- *Evidence:* the fixture renews from the first poll; the first renewal follows two MOVE_AXIS requests
  plus the `wait_slewing`/`axis_position` reads (a bounded interval of ~4 sequential round-trips, far
  below the 250 ms lifetime); `_renew` verifies each per-axis outcome and never resurrects an expired
  authorization; the tolerance model is grounded in REF02 (25 µs tick, 20 000 pulses/s budget) + the CDC
  round-trip.
- *Contract:* D24/D30 (250 ms renewable authorization), the single outstanding-request contract.
- *Ordering:* authorize → bounded initial interval → first renew → subsequent renews → cancel.
- *Status:* verified (renewal covers the observation window; outcomes verified; no silent resurrection).
- *Correction:* none.
- *Coverage:* `test_move_axis_continuous.py` quantitative cases + `test_man.py` renewal cases.

### K.3.47 CDC readiness review + owner-side validation commands

**Safe execution.** The migrated suite preserves the HOME safety invariants: `home_to_origin`
returns to the *existing* origin via SLEW_TO(0,0) and never redefines HOME; `_ensure_safe`/
`_abort_on_unsafe_state` abort (non-zero exit) on ERROR or `position_uncertain`; `_settle` stops
before/after each test; `modify_limits` and `nvs_write` opt-ins gate persistent-limit and FLASH-write
tests.  The twelve deferred astronomical files remain under `collect_ignore` (never collected against
a v3 mount).

**Valid mechanical inputs.** MoveAxis manual velocities are bounded by the 2.0 deg/s functional
ceiling (E520/E522); tracking base and PULSE_GUIDE velocities stay within the 2.5 deg/s continuous
ceiling (D22); the diagnostics use conservative fractions.  No inadmissible velocity is requested.

**Authorization renewal.** `_renew` verifies each per-axis outcome; `_measure_axes`/`_run_sequence`
renew across the whole observation window; an expired authorization is asserted, never re-authorized.

**Reliable STOP cleanup.** `_settle` and `_abort_on_unsafe_state` teardown stop and confirm rest;
limit-mutating tests restore limits in `finally` with a trailing STOP.

**Owner-side validation commands (exact):**

```sh
# Collection (import/collect only — NOT functional validation):
cd test/proto && python3 -m pytest --collect-only -q

# Host (production C, no hardware):
make -C test/host test-all

# PROTO01 unit (no hardware):
make -C test test-proto

# CDC functional (real hardware, one profile at a time; HOME-preservation rules apply):
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
make -C test test-cdc NRM_TEST_PROFILE=bft
make -C test test-cdc NRM_TEST_PROFILE=monturita
# or all three in sequence (distinct ports):
make -C test test-cdc-all SERIAL_NRM_HA=/dev/cu.usbmodemXXXX SERIAL_BFT=/dev/cu.usbmodemYYYY \
    SERIAL_MONTURITA=/dev/cu.usbmodemZZZZ
```

**Required hardware preconditions:** the target mount flashed with the firmware (one ESP32 connected
for flashing), the 12 V motor rail on (VM feeds the TMC2209s), and a valid mechanical HOME reference
(`position_uncertain == false`) established with SET_HOME before running; the CDC suite auto-detects the
port by USB VID/PID and never redefines HOME.  Collection success, host/PROTO01 validation and CDC
functional/physical validation are distinct and reported separately.

### K.3.48 Final audit residuals — refined conclusions (supersedes K.3.46 classifications)

A deeper source-level review yields concrete answers per residual: the admission commitment point is
identified; two residuals are **verified-not-a-defect**; one residual is a **confirmed coherence gap**
with a smallest correction; one residual is **preserved/deferred**.  No conclusion is repeated merely
for form — each resolves or narrows the prior wording.

**E478/E479 — admission commitment point (verified: no confirmed defect).**
- *Commitment point:* for SLEW_TO / SLEW_AND_TRACK it is `slew_body` (where `motors_motion_admit(true,true)`
  sets `motors_active_op`, the trajectory is loaded, and `status → SLEWING`); for TRACKING_START and
  principal MoveAxis it is `motors_continuous_start` (session established, `status → TRACKING`).  The
  identity publication `lifecycle_set_operation` is a **separate, subsequent** step in all four.
- *Distinction:* admitted-then-faulted → STATE reports `status=ERROR`, `termination_reason=FAULT`
  (first-wins), `operation_id` at the previous value (identity never published); never-admitted →
  STATE reports the prior status, `termination_reason` unchanged, no motion.  These are unambiguously
  distinguishable, so no client can confuse a faulted admission with an unadmitted one.
- *Contract:* D28/D33.  `operation_id` is the identity of the last **cleanly** admitted movement; a
  faulted admission correctly leaves it stale, while the safety authority (`status=ERROR` +
  `termination_reason=FAULT`) is always correct.
- *Conclusion:* no confirmed defect.  Generator fault inhibition is **not** the proof of atomicity; the
  proof is that `lifecycle_set_operation` and `motors_enter_hardware_fault` serialize on `motors_state_lock`,
  so `termination_reason` is never reset to NONE and `status=ERROR` is authoritative.
- *Smallest correction:* none (a move of `lifecycle_set_operation` into `slew_body` would add lock
  nesting with no evidenced normative violation).

**E482 — initial tracking publication (verified: atomic, no confirmed defect).**
- *Evidence:* `tracking_establish` = `motors_continuous_start(max_expected, true, 0, 0)` (session,
  base 0, `status → TRACKING`) then `motors_continuous_set_base(ra, dec)` (base publish), both under the
  caller's `motors_control_lock`.  `motors_state_snapshot` blocks on `motors_control_lock`, so the
  intermediate base-0 state is **not externally observable** — the existing single control-mutex already
  satisfies atomic initial admission; no additional state machine is required.
- *Fault cleanup:* a second-stage publication failure (`gen_hw_load_velocity` fails) latches a hardware
  fault and returns HARDWARE_ERROR; the partial session (`s_continuous_active`, base 0) is inert under
  ERROR and cleared on reboot (hardware fault) or `motors_continuous_reset` on power recovery
  (`motors_recover_to_ready`).
- *Conclusion:* no confirmed defect; the existing continuous-establishment mechanism is sufficient.

**E483 — snapshot coherence (confirmed coherence gap; smallest correction proposed).**
- *Evidence:* in `motors_state_snapshot`, the generator snapshot (`gen_hw_axis_snapshots`, `s_lock`) is
  taken **before** the published status/lifecycle (under `motors_state_lock`), and both the fault path
  (`motors_enter_hardware_fault`: `motors_state_lock` + `gen_hw_enter_error`) and the generator ISR
  (`s_lock`) run **without** `motors_control_lock`.  A fault or generator transition can therefore
  interleave between the two captures.
- *Consequence:* the snapshot is not strictly atomic.  Because a fault does **not** reset the continuous
  components, `tracking_maintained` / `move_axis_*_active` can be reported `true` while `status == ERROR`;
  `ra_steps` can reflect a pre-fault position (off by ≤ one emission opportunity).  The primary authority
  (`status`) is correct.
- *Power:* `motors_has_power()` returns a cached non-atomic `static bool s_power_ok` written by the async
  probe task, read outside the control mutex — a benign liveness staleness, not a motion-component
  coherence defect.
- *Conclusion:* a confirmed (benign) coherence gap, not a safety defect.
- *Smallest correction (production, requires owner authorization):* in `motors_state_snapshot`, after
  `status` is read, force `tracking_maintained`, `move_axis_ra_active`, `move_axis_dec_active`,
  `pulse_guide_ra_active`, `pulse_guide_dec_active` to `false` when `status == MOTORS_STATUS_ERROR`.  This
  is ~5 localized lines, adds no cache/history/flag/polling, and makes the component flags agree with the
  authoritative status.  The generator-position staleness (≤ one tick) is inherent to any snapshot and
  needs no correction.
- *Regression coverage:* a host test that latches a fault during an active maintained session and asserts
  STATE reports `status=ERROR` with all component flags false.

**E486 — integrated replay (preserved).** Unit-verified duplicate-response replay stands; the remaining
gateway integration validation is preserved in ASTRO01.7.5.4 / 7.5.5 (no change).

**E487 — session invalidation (verified: no confirmed defect).**
- *Control-mutex acquisition:* `motors_control_lock()` is a blocking `xSemaphoreTake(portMAX_DELAY)`
  (`motors_stop.c:31`); it returns false only when the mutex is NULL (pre-init) or from an ISR.  The
  `proto_on_conn(false)` callback runs in a task context post-init, so the `if (!motors_control_lock())
  return;` path in `motors_invalidate_move_axis_authorizations` is a defensive no-op that does not trigger
  in production — **not** a silent-invalidation defect.
- *Publication failure:* `motors_continuous_set_manual` failure latches a hardware fault (if not already
  latched) and preserves the authorization records (E469 safe ordering) — correct.
- *Boundary:* DTR-deassert is the normative USB-CDC logical-session-replacement signal (PROTO01_COMMON
  §8); reboot clears RAM, a repeated handshake is not a replacement (§18.7), and ordinary comm-loss expires
  by deadline (D24).  Base tracking, unrelated timed corrections and unrelated manual components are
  preserved.  No global watchdog or redundant session machinery.
- *Conclusion:* no confirmed defect.

**E521 — CDC renewal timing (correction).** Per-axis renewal-outcome checks and no-resurrection behavior
are preserved.  The "four CDC round-trips necessarily complete within 250 ms" statement is removed (an
empirical assumption, not a guarantee); actual temporal validation is pending CDC execution.  Timing
distinction corrected: the GPTimer ISR tick is **12.5 µs** (`GEN_TIMER_HZ = 80000`), the emission
opportunity is **25 µs** (`GEN_EMIT_US`, one emission every two 12.5 µs ticks), and the normal pulse
budget is **20 000 pulses/s** (`GEN_NORMAL_PULSE_HZ`).

### K.3.49 Concrete correction proposals — E478/E479, E482, E483 (pending owner authorization)

Production remains frozen; these are concrete minimal-correction proposals with source evidence, lock
ordering and focused regression tests.  They are not implemented.

**E478/E479 — D33 identity at the commitment point (not "cleanly admitted").**

- *Root cause:* `lifecycle_set_operation` (`motors_motion_task.c:263`) no-ops entirely on ERROR, and the
  callers invoke it after a fault re-check that early-returns, so a fault between the admission commitment
  (`slew_body` / `motors_continuous_start`) and the identity publication leaves `s_operation_id` stale.
- *Diff (three parts):*
  1. `lifecycle_set_operation` always writes `s_operation_id`; reset the outcome only when not ERROR:
     ```c
     static void lifecycle_set_operation(uint32_t operation_id) {
         portENTER_CRITICAL(&motors_state_lock);
         s_operation_id = operation_id;                       /* D33: always identify the admitted op */
         if (!motors_status_is_error(motors_state.status)) {
             s_positioning_completed = false;
             s_termination_reason = MOTORS_TERM_NONE;
         }
         portEXIT_CRITICAL(&motors_state_lock);
     }
     ```
  2. Finite (`motors_slew_to`, `motors_slew_and_track`): move `lifecycle_set_operation(operation_id)` to
     immediately after `slew_body` returns OK, *before* the `motors_has_hardware_fault()`/`motors_status_is_error`
     re-check — the identity is committed at the same instant the finite motion is confirmed published.
  3. Continuous (`motors_tracking_start`, `motors_move_axis_authorize`): thread `operation_id` through
     `motors_continuous_start(..., operation_id)` (and `tracking_establish`), calling
     `lifecycle_set_operation(operation_id)` immediately after `motors_continuous_begin` succeeds (the
     session-establishment commitment).  The slew_and_track coordinator passes `operation_id = 0` so it does
     not re-commit the composite identity.  (A smaller alternative — no signature change — is for the caller
     to check `s_continuous_active` under the already-held control mutex and commit the identity when it is
     set, regardless of the returned code.)
- *Lock ordering:* `lifecycle_set_operation` and `motors_enter_hardware_fault` serialize on
  `motors_state_lock`; with part 1, the identity write always lands even when the fault latched first, while
  `termination_reason` stays FAULT (first-wins).  No new lock.
- *Regression:* host — admit a slew with op id X, inject a fault after publication, assert
  `motors_operation_id() == X` and `termination_reason == FAULT`; a rejected admission (OUT_OF_RANGE) leaves
  `operation_id` unchanged and returns error (never-admitted).

**E482 — partial-session cleanup on failed initial tracking establishment.**

- *Root cause:* `tracking_establish` (`:766`) = `motors_continuous_start` (session established) +
  `motors_continuous_set_base` (base publish).  A second-stage publication failure returns HARDWARE_ERROR but
  leaves `s_continuous_active` set (base 0) until reboot/power-recovery.
- *Diff:* on the post-establishment failure paths, call the existing `motors_continuous_reset()` (the single
  existing cleanup, no new state machine): in `motors_continuous_start`, after `motors_continuous_begin`
  succeeds, if the manual publish (`:728`) or the trailing ERROR check (`:736`) fails, reset before returning;
  in `tracking_establish`, if `motors_continuous_set_base` fails, reset before returning false.
- *Lock ordering:* all three sites already hold `motors_control_lock`, and `motors_continuous_reset()` is
  documented to require it — no new lock, no ordering change.
- *Regression:* host — start tracking with a candidate valid at pre-validation but whose base publish is
  faulted (injected generator load failure); assert the continuous state is cleared (`tracking_maintained`
  false, no `s_continuous_active` leak) and `status == ERROR`.

**E483 — coherent snapshot by making the source consistent (not output normalization).**

- *Root cause:* `motors_state_snapshot` (`:1244`) captures the generator (`s_lock`), the continuous
  components (`motors_control_lock`) and the published status/lifecycle (`motors_state_lock`) in sequence; the
  fault path updates `status` under `motors_state_lock` without resetting the continuous components
  (`motors_control_lock`), so a fault interleaved between the captures leaves them stale
  (`tracking_maintained == true` while `status == ERROR`).  Normalizing the output would conceal, not fix.
- *Mechanism (smallest source-consistent):* have `motors_enter_hardware_fault` clear the continuous session in
  the same `motors_state_lock` critical section that publishes `status = ERROR`.  This requires the
  continuous-component scalars to be guarded by `motors_state_lock` instead of `motors_control_lock`: move
  `s_continuous_active`, `s_continuous_maintained`, `s_base_ra_dps`, `s_base_dec_dps`, `s_manual_ra_dps`,
  `s_manual_dec_dps` and `s_auth[2]` to `motors_state_lock`; the blocking work (generator load, rest waits)
  remains under `motors_control_lock`, and the normal path keeps the existing `motors_control_lock →
  motors_state_lock` order (matching the snapshot's nesting).  (A smaller alternative — reset the session at
  each control-lock-holding fault site plus the coordinator after it re-acquires control_lock — is rejected as
  duplicate cleanup logic.)
- *Power:* `s_power_ok` is written only by the runtime probe task and read by `motors_has_power()`; make it
  `_Atomic bool` (or read it under `motors_state_lock`) for a defined memory order.  It remains a liveness
  indicator, not a motion component; no snapshot-level position staleness bound is claimed without a
  demonstrated timing bound.
- *Regression:* host — start a maintained tracking session, inject a fault, read `motors_state_snapshot`,
  assert `status == ERROR` **and** `tracking_maintained == false` and every component flag false (source
  consistent, not masked).

### K.3.50 E482 + s_power_ok implemented; E478/E479 and E483 refined (this increment)

**Implemented (authorized):**

- **E482 — partial-session cleanup.** `motors_continuous_start` now calls `motors_continuous_reset()`
  when the initial manual publication fails or the trailing ERROR check fires (session already
  established); `tracking_establish` calls it when `motors_continuous_set_base` fails or the ERROR check
  fires.  All four sites already hold `motors_control_lock`, which `motors_continuous_reset()` requires.
  ERROR/FAULT and `position_uncertain` are preserved (reset does not touch them); no motion is restored,
  no fault is cleared, no reference is re-established.
- **Host regression** `test/host/test_unified_tracking.py::test_failed_initial_tracking_publication_resets_session`
  uses two new test-only hooks — `host_gen_enter_error()` (latch only the generator `s_error`, so a
  velocity load is rejected without putting the motors into ERROR) and `host_tracking_maintained()` (the
  v3 snapshot's flag) — to drive a failed base publication and assert `status == ERROR` **and**
  `tracking_maintained == 0`.
- **s_power_ok synchronization.** `motors_power.c` now guards `s_power_ok` with `atomic_bool`
  (`atomic_load_explicit`/`atomic_store_explicit`, `memory_order_relaxed`), matching the existing
  `s_hardware_fault` idiom; it remains a cached liveness indicator.

**E478/E479 — refined proposal (not implemented).**  The prior `lifecycle_set_operation` always writing
`operation_id` but preserving `positioning_completed` was flawed: it could pair a previous operation's
completed outcome with a new identity.  Corrected commitment semantics:

1. `lifecycle_set_operation` writes **both** `s_operation_id` and `s_positioning_completed = false` under
   `motors_state_lock`, and resets `s_termination_reason` only when not ERROR — so all three fields always
   describe the same (newly admitted) operation, while a latched FAULT is preserved (first-wins):
   ```c
   static void lifecycle_set_operation(uint32_t operation_id) {
       portENTER_CRITICAL(&motors_state_lock);
       s_operation_id = operation_id;                 /* always: the admitted op */
       s_positioning_completed = false;               /* always: it has not completed */
       if (!motors_status_is_error(motors_state.status)) {
           s_termination_reason = MOTORS_TERM_NONE;
       }
       portEXIT_CRITICAL(&motors_state_lock);
   }
   ```
2. Finite admission publishes the identity immediately after `slew_body` returns OK, before the fault
   re-check; continuous admission commits it at the session-establishment point.
3. **No `operation_id = 0` convention.**  The slew_and_track coordinator's `tracking_establish` must not
   touch the lifecycle.  The smallest DRY restructure is to split `tracking_establish` into
   `tracking_commit` (`motors_continuous_start`) and `tracking_publish` (`motors_continuous_set_base` +
   `ra_speed`/`dec_speed`), so `motors_tracking_start` commits the identity between them, while the
   coordinator calls commit+publish without any lifecycle write.  (Verified call paths: `motors_tracking_start`
   at `motors_motion_task.c:1187`, the coordinator at `:1866`, `motors_move_axis_authorize` at `:483` —
   none can legitimately pass a sentinel id.)

- *Regression (interleaving, not implemented):* admit a slew with op id X, fault after publication,
  assert `operation_id == X` AND `positioning_completed == false` AND `termination_reason == FAULT`;
  a rejected admission leaves all three unchanged and returns error; a SlewAndTrack whose tracking half
  faults keeps the composite id (no overwrite).

**E483 — refined analysis (not implemented; lock migration not authorized).**  The generator snapshot is
still independently captured: `motors_state_snapshot` takes `s_lock` (generator) and later `motors_state_lock`
(status/lifecycle) as **separate** acquisitions, while `motors_enter_hardware_fault` holds `motors_state_lock`
then `s_lock` (via `gen_hw_enter_error`) as a nested pair.  A fault can therefore interleave between the two
captures, leaving stale generator-derived `pulse_guide_*_active` and `ra_steps`/`dec_steps` beside
`status == ERROR`.

- *Coherent-capture mechanism (smallest, deferred):* reorder the snapshot to take `motors_state_lock`
  **before** `gen_hw_axis_snapshots`, holding it across both the generator capture and the status/lifecycle
  capture — matching the fault's `state → s_lock` order (control → state → s_lock; no inversion).  This
  makes the generator-derived fields atomic with respect to the fault.  The generator ISR still advances the
  position within the state-lock window; that is a point-in-time staleness, **not** claimed bounded by one
  emission opportunity without a demonstrated timing bound.
- *Continuous components:* resetting `tracking_maintained`/`move_axis_*_active` on a fault still requires
  moving `s_continuous_active`/`s_continuous_maintained`/`s_base_*_dps`/`s_manual_*_dps`/`s_auth[2]` from
  `motors_control_lock` to `motors_state_lock` — a broad lock-ownership migration affecting every reader and
  writer (`motors_continuous_begin`/`apply`/`reset`, `motors_move_axis_authorize`/`renew`/`expire_check`,
  `motors_invalidate_move_axis_authorizations`, `motors_state_snapshot`).  **Not authorized yet.**
- *No stale-component restoration:* under ERROR every admission path rejects (`motors_continuous_start`/
  `motors_move_axis_authorize` check `motors_status_is_error` first), so after a fault clears the components
  no normal publication can re-establish them until recovery.
- Only the `s_power_ok` atomic synchronization was authorized and implemented; the generator/status capture
  reorder and any lock-ownership migration remain pending owner authorization.

### K.3.51 E478/E479 commitment semantics + E483 interleaving (refinement; not implemented)

**E478/E479 — exact admission commitment point and lifecycle semantics.**

- *Commitment point:* SLEW_TO / SLEW_AND_TRACK commit when `slew_body` returns OK (trajectory loaded,
  motion running); TRACKING_START and principal MoveAxis commit when `motors_continuous_start` returns OK
  (session established, `status → TRACKING`).  The identity is committed there via the corrected
  `lifecycle_set_operation` (writes `s_operation_id` and `s_positioning_completed = false`; resets
  `s_termination_reason` only when not ERROR).
- *Initial base publication fails after commitment:* command result `HARDWARE_ERROR`; lifecycle
  `{operation_id = the admitted op, positioning_completed = false, termination_reason = FAULT}`.  This is an
  admitted operation followed by a fault, distinct from a rejected admission.
- *Rejected admission (never committed):* command result `OUT_OF_RANGE`/`BUSY`/etc.; lifecycle unchanged; no
  motion.  The two are unambiguously distinguishable in STATE (ERROR + FAULT vs unchanged).
- *`tracking_commit`/`tracking_publish` split (no sentinel, no state machine):* `tracking_commit` =
  `motors_continuous_start` (session establishment, no identity); `tracking_publish` = `motors_continuous_set_base`
  + `ra_speed`/`dec_speed` (no identity).  `motors_tracking_start` publishes the identity between them; the
  slew_and_track coordinator calls commit+publish and never touches the lifecycle.  DRY (shared by both paths),
  no `operation_id = 0` convention, no redundant publication mechanism.

**E483 — normal publication vs asynchronous fault interleaving (refined).**

- The initial `motors_status_is_error` check is a check-then-act, not atomic with the fault.  Interleaving:
  (1) `motors_continuous_apply` holds `motors_control_lock` and passes the `!s_continuous_active` check;
  (2) the asynchronous fault (holding `motors_state_lock`, no control lock) clears the continuous components;
  (3) the in-flight `motors_continuous_apply` commits `s_base_*_dps`/`s_manual_*_dps`.  Result:
  `s_continuous_active == false` but stale base/manual — the normal publication restored the stale components.
- *Correct synchronization:* the component check and the commit must be atomic with the fault's clear.  This
  requires moving `s_continuous_active`/`s_continuous_maintained`/`s_base_*_dps`/`s_manual_*_dps`/`s_auth[2]`
  to `motors_state_lock`, with the normal publication holding `motors_state_lock` across the check and the
  commit (order `control → state → s_lock`, matching the fault's `state → s_lock`).  Blocking work (generator
  load, rest waits) stays outside the state-lock section.
- *Affected readers/writers (full inventory):* writers — `motors_continuous_begin`/`apply`/`reset`,
  `motors_move_axis_authorize`/`renew`/`expire_check`, `motors_invalidate_move_axis_authorizations`; readers —
  `motors_state_snapshot`, `motors_continuous_apply`, `motors_continuous_set_base`/`set_manual`,
  `motors_move_axis_authorize`/`renew`.
- *Conclusion:* the initial ERROR check does not guard the in-flight publication; the state-lock-atomic commit
  is the required fix.  **Not authorized** — the broader lock-ownership migration remains pending owner
  approval.  Only `s_power_ok` (atomic) was authorized and implemented.

### K.3.52 E478/E479 + E483 concurrency correction implemented (authorized)

**Implemented (production).**

- **Continuous components + authorization under `motors_state_lock`.**  `s_base_*_dps`, `s_manual_*_dps`,
  `s_continuous_active`, `s_continuous_maintained` and `s_auth[2]` moved from `motors_control_lock` to
  `motors_state_lock`.  Every reader/writer updated: `motors_continuous_begin`/`apply`/`set_base`/`set_manual`,
  `motors_continuous_reset` (split into `motors_continuous_reset_locked()` + a state-lock-taking wrapper),
  `motors_move_axis_authorize`/`renew`/`expire_check`/`invalidate`, `motors_move_axis_auth_id`/`deadline`,
  `motors_continuous_start` and `motors_state_snapshot`.
- **Atomic final publication (E483).**  `motors_continuous_apply` re-checks `motors_status_is_error` and
  `s_continuous_active` under `motors_state_lock` immediately before committing, so an in-flight publication
  cannot restore stale components after an asynchronous fault cleared them.
- **Fault clears components.**  `motors_enter_hardware_fault` calls `motors_continuous_reset_locked()` in the
  same `motors_state_lock` section that publishes ERROR + generator inhibit.
- **Coherent snapshot.**  `motors_state_snapshot` holds `motors_state_lock` across the generator capture
  (`gen_hw_axis_snapshots`), the continuous components and the published state + lifecycle; `power` is the
  atomic `s_power_ok`.
- **Corrected lifecycle (E478/E479).**  `lifecycle_set_operation` writes `s_operation_id` and
  `s_positioning_completed = false` always, and `s_termination_reason = FAULT` when ERROR else `NONE` — all
  three fields describe the same operation.  Finite admission (`motors_slew_to`/`motors_slew_and_track`)
  publishes the identity before the fault re-check; TRACKING_START/MoveAxis publish after the admission.
- **Single complete initial admission.**  `motors_continuous_start` now takes `base_ra, base_dec, manual_ra,
  manual_dec` and publishes the complete candidate in one `motors_continuous_apply` — no intermediate zero-base
  session; `tracking_establish` is a single call.  The SlewAndTrack composite identity is committed at the
  finite admission and never re-committed by the coordinator's tracking establishment.

**Lock order (verified):** `control` (mutex) → `state` (spinlock) → generator `s_lock` (spinlock).  The fault
path takes `state → s_lock`; the continuous path takes `control → state`; the snapshot takes
`control → state → s_lock`.  No inversion; no blocking, persistence, logging or serialization inside any
spinlock section (the blocking generator/rest work stays on the control mutex).

**Modified files (this increment):** `main/motors/motors_motion_task.c`, `main/motors/motors_enter_error_state.c`,
`main/motors/motors_internal.h`, `test/host/host_main.c`, `test/host/test_unified_tracking.py` (plus the
previously implemented `main/motors/motors_power.c` and `test/host/harness.py`).

**Regression coverage:** existing host MoveAxis/tracking/fault tests (unchanged) +
`test_failed_initial_tracking_publication_resets_session` (E482, strengthened) +
`test_fault_clears_continuous_session` (E483).  These exercise fault-during-establishment and
fault-after-session-establishment through the existing `host_enter_hardware_fault` /
`host_gen_enter_error` instrumentation; the sub-microsecond fault-between-publication-stages
interleavings are not deterministically exercised (no new simulation framework) — see K.3.53.

**Owner-side validation commands:** `make -C test/host test-all` and `make -C test test-proto` (no hardware);
the CDC functional suite (`make -C test test-cdc NRM_TEST_PROFILE=…`) remains pending hardware validation.

### K.3.53 E483 residual publication races + E478/E479 identity consistency completed

Completes the authorized E478/E479/E483 correction (K.3.52) by closing the residual check-then-act
publication races and committing the principal identity atomically with the admission.

**E483 residual publication races (fixed).**

- *MoveAxis authorization:* `motors_move_axis_authorize` now re-checks `motors_status_is_error` and
  `s_continuous_active` under `motors_state_lock` immediately before writing `s_auth[axis].id`/`deadline`,
  so a fault that cleared the session after the manual-component publication cannot be followed by a stale
  authorization and an `MOTOR_OK` return.
- *Continuous-session initialization:* `motors_continuous_begin` now re-checks `motors_status_is_error`
  inside its `motors_state_lock` section, so a session is never marked active under a latched ERROR.
- *Legacy reference velocity:* `tracking_establish` re-checks ERROR before publishing `ra_speed`/`dec_speed`
  (the check removed in K.3.52 is restored), so a fault after the admission cannot leave them stale beside
  ERROR.

**E478/E479 identity consistency (fixed).**

- `lifecycle_set_operation` is split into a `_locked` variant (assumes `motors_state_lock`) and the
  state-lock-taking wrapper; the tuple writes `operation_id`, `positioning_completed = false` and
  `termination_reason = FAULT`/`NONE` in one critical section.
- `motors_continuous_start` takes `operation_id` and commits the identity **inside** its final
  `motors_state_lock` section (after `status = TRACKING`), atomically with the admission.  `tracking_establish`
  threads it through; `motors_tracking_start` and `motors_move_axis_authorize` no longer publish the identity
  separately (the skip-able step is gone).  The slew_and_track coordinator passes `operation_id = 0` so it
  never re-commits the composite identity (verified call paths: `motors_tracking_start:1310`,
  `motors_move_axis_authorize:543`, coordinator `:1984`).
- *FAULT termination outside the ERROR critical section (analyzed, benign):* the FAULT mark is first-wins and
  runs after the state-lock section, but the corrected `lifecycle_set_operation` derives `termination_reason =
  FAULT` from `status == ERROR`, so either ordering yields a coherent `{operation_id, false, FAULT}` tuple.
- *SlewAndTrack pending-intent after a separate fault check (analyzed, benign):* a fault after the re-check can
  still set the pending intent, but the coordinator consumes it only under `active && pending` and its
  `tracking_establish` fails on ERROR, so no stale tracking is established.

**Regression (corrected coverage claims):** added `test_fault_clears_admitted_authorization_record`
(asserts the fault clears the admitted `s_auth` record directly, discriminating the reset path from a
renewal rejected only by the ERROR check).  `test_fault_clears_continuous_session` no longer claims renewable-
authorization cleanup.  The sub-microsecond fault-between-publication-stages interleavings are **not**
deterministically exercised (no simulation framework); only the fault-during-establishment and
fault-after-establishment boundaries are tested.

**Modified files (this increment):** `main/motors/motors_motion_task.c`, `main/motors/motors_internal.h`,
`test/host/host_main.c`, `test/host/test_move_axis_authorization.py`, `test/host/test_unified_tracking.py`.

### K.3.54 Coherent fault termination publication (E478) + pending-intent verification

- **Fault termination coherent with ERROR.**  `motors_mark_termination_reason` is split into a
  `motors_mark_termination_reason_locked` helper (assumes `motors_state_lock`, first-wins) and the
  state-lock-taking wrapper.  `motors_enter_hardware_fault` now calls the `_locked` helper **inside** the
  `motors_state_lock` section that publishes `status = ERROR` and clears the continuous session, so a
  concurrent STATE snapshot can never observe `status == ERROR` with `termination_reason == NONE` (or a
  stale previous outcome).  Preserves the first-wins normative termination semantics (an ordinary
  STOPPED/LIMIT/COMPLETED never overwrites a latched FAULT).
- **SlewAndTrack pending-intent invalidation (verified, no change).**  `motors_slew_and_track` publishes the
  pending intent under `motors_admission_lock` only after its fault re-check; a fault that lands after the
  re-check can still set the pending intent, but the coordinator's completion path clears the pending-intent
  globals under `motors_admission_lock` unconditionally and consumes them under `active && pending`, where its
  `tracking_establish` is refused by `motors_status_is_error` (ERROR).  The generator is stopped by the fault
  (`gen_hw_enter_error`), so both axes reach rest and the completion path always runs — the pending intent is
  therefore definitively invalidated and no stale tracking is established.  No additional synchronization
  mechanism is required.

**Modified files (this increment):** `main/motors/motors_motion_task.c`, `main/motors/motors_enter_error_state.c`,
`main/motors/motors_internal.h`.

### K.3.55 Owner validation — host + PROTO01 accepted (ASTRO01.7.5.2)

**Owner confirms:** all host and PROTO01 regression tests pass after the final concurrency corrections
(patch 223354).  No exact test count or execution duration is invented.

**Validated baseline (preserved, not reopened):** E478/E479 (lifecycle + admission synchronization),
E482 (complete initial continuous-session establishment), E483 (coherent STATE capture, fault publication,
continuous-component + authorization synchronization), E522 (MoveAxis functional velocity ceiling), plus all
previously validated host and PROTO01 corrections.

**Regression vs. deterministic interleaving (distinguished).**  The passing host/PROTO01 suites exercise the
production entry points and the fault-during-establishment and fault-after-establishment boundaries, but do
**not** exhaustively exercise the sub-microsecond fault-between-publication-stages interleavings — those remain
validated by source-level lock-order reasoning (control → state → generator; fault under state → generator),
not by a deterministic interleaving simulator (none exists, and none was introduced).  This is recorded so the
passing regression is not mistaken for exhaustive concurrent-interleaving coverage.

**CDC readiness prerequisites (for the pending owner CDC validation):** a mount flashed with the correct MOUNT
v3 firmware and mechanical profile (one ESP32 connected for flashing), the 12 V motor rail on, a valid
mechanical reference (`position_uncertain == false`, established with SET_HOME before running), safe default
operational limits, reliable STOP cleanup and suite-abort behavior (the `_settle`/`_abort_on_unsafe_state`
fixtures), original MoveAxis authorization identifiers with combined renewal, per-axis renewal-outcome
verification, and the existing hardware safety opt-ins.  E521 empirical renewal-timing validation is preserved;
E486 integrated replay validation is preserved for ASTRO01.7.5.4/7.5.5.

**Owner-side validation commands (exact):**

```sh
# Standard CDC suite (one profile; HOME-preservation rules apply; auto-detects the port):
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
make -C test test-cdc NRM_TEST_PROFILE=bft
make -C test test-cdc NRM_TEST_PROFILE=monturita
# or all three in sequence (distinct ports):
make -C test test-cdc-all SERIAL_NRM_HA=/dev/cu.usbmodemXXXX SERIAL_BFT=/dev/cu.usbmodemYYYY \
    SERIAL_MONTURITA=/dev/cu.usbmodemZZZZ

# Optional / potentially disruptive (kept separate, run only on a prepared dev mount):
cd test/proto && python3 -m pytest -q --allow-limit-modification          # limit-mutating tests
cd test/proto && python3 -m pytest -q --nvs-write -m nvs_write           # repeated FLASH writes
```

No test was executed, built, flashed or run against hardware by this audit; the owner performs all execution
manually.  ASTRO01.7.5.2 stays open pending owner **CDC** validation; the approved sequence
(ASTRO01 → AST01 → AST02 → AST04 → AST05) is preserved.

### K.3.56 First complete CDC execution — failure analysis + test migration corrections

**Owner execution (verbatim):** standard CDC suite on all three profiles — 106 passed / 23 failed / 7 skipped
each (408 collected, 318 passed, 69 failed, 21 skipped); all 23 failures identical across profiles
(test_csv.py 1, test_man.py 4, test_move_axis_continuous.py 18).

**E521 — MoveAxis state semantics (22 failures, test-only).** The migrated MoveAxis fixtures called
`wait_slewing()` (waits for `state == "slewing"`) after a successful MOVE_AXIS admission.  MOUNT v3 does not
report the high-level state as SLEWING for a MoveAxis-initiated continuous session: the session is TRACKING and
the manual correction is indicated by the per-axis `move_axis_ra_active` / `move_axis_dec_active` component
flags.  `wait_slewing` therefore timed out (10 s) while the 250 ms authorization expired — an obsolete v2
finite-slew assumption, **not** unmeasured transport timing.

**E521 correction (test-only):** added `wait_manual_active(proto, axis)` (waits for the per-axis
manual-component flag); replaced `wait_slewing` with it in test_man.py and the single-axis fixtures of
test_move_axis_continuous.py; removed the redundant `wait_slewing` from `_measure_axes`/`_run_sequence` so the
`_renew` loop begins immediately after admission (preserving the 250 ms lifetime / 100 ms interval, per-axis
outcome checks, and never resurrecting an expired authorization).  The rejected-SLEW_TO fixture now asserts
`move_axis_ra_active is True` instead of `state == "slewing"`.  No production change.

**E523 — CSV overflow test case (1 failure, test-only).** `test_overflow_field_rejected` sent
`7,99,999999999999999999999,0.0`.  The 21-digit value is finite and within the parser's `PROTO_CSV_MAX_NUM`
(24) and float range, so it is **not** an overflow: the grammar accepts it and the command's state admission
rejects it as INVALID_STATE (11) because TRACKING_UPDATE requires an active session.  The expected
INVALID_REQUEST (1) was therefore wrong.

**E523 correction (test-only):** the test now sends a 25-digit value (`1234567890123456789012345`), the actual
length overflow rejected by the parser as INVALID_REQUEST before conversion.  No production defect: the
precedence (length overflow → INVALID_REQUEST; finite out-of-domain value → state admission) is normative, and
`test_val.py` already covers the finite out-of-domain OUT_OF_RANGE case.

**Modified files:** `test/proto/conftest.py`, `test/proto/test_man.py`, `test/proto/test_move_axis_continuous.py`,
`test/proto/test_csv.py`.

**Owner-side validation (exact):**

```sh
# Focused CDC validation of the corrected modules:
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
# then the complete three-profile CDC regression:
make -C test test-cdc-all SERIAL_NRM_HA=/dev/cu.usbmodemXXXX SERIAL_BFT=/dev/cu.usbmodemYYYY \
    SERIAL_MONTURITA=/dev/cu.usbmodemZZZZ
```

### K.3.57 E521 — MoveAxis measurement timing correction

**Owner execution (Monturita focused CDC):** 24 passed / 9 failed (106.17 s) — test_csv.py 11/11,
test_man.py 4/4, test_move_axis_continuous.py 9/18.  The SLEWING-state failures are resolved (E521 state
correction validated).  The remaining failures are the displacement-measurement tests.

**Root cause (measurement timing, test-only).**  The constant-speed and maximum-speed failures show a
systematic positive displacement error (~84–109 ms of additional motion, both axes, all velocities).
`_measure_axes()`/`_run_sequence()` captured `end` **after** the `move_axis(0)` cancellation and
`wait_not_moving`, so `end - start` included the motion during the cancellation round-trip and the rest drain;
the renewal loop also overshot the deadline by up to ~100 ms (its trailing `time.sleep(0.1)`).  The reported
`duration` (≈2.34 s) measured the whole helper execution, not the position-measurement interval.  This is a
fixture boundary defect, **not** a production velocity defect.

**Correction (test-only):** `_measure_axes()` and `_run_sequence()` now capture `end = axis_position()` at the
deadline — immediately after the renewal loop and **before** cancellation — and the renewal loop sleeps
`min(0.1, remaining)` so it never overshoots the deadline; the cancellation + `wait_not_moving` follow the
measurement (the drain is excluded).  `duration` now reflects the measurement interval.  No fixed empirical
correction and no tolerance weakening: the 250 ms authorization lifetime, 100 ms renewal interval, original
per-axis authorization ids and per-axis outcome checks are preserved.  The frequent-update equivalence
continuous-reference measurement is corrected by the same fix, and both paths now share the deadline boundary
(equivalence tolerance unchanged).

**Modified files:** `test/proto/test_move_axis_continuous.py`.

**Owner-side validation (focused then complete):**

```sh
make -C test test-cdc NRM_TEST_PROFILE=monturita   # the reported profile
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
make -C test test-cdc NRM_TEST_PROFILE=bft
```

### K.3.58 Final validation accepted + consolidation (ASTRO01.7.5.2 completed)

**Owner confirms:** all standard CDC regression suites pass on NRM-HA, BFT and Monturita; all previously
reported host and PROTO01 regressions also pass.  ASTRO01.7.5.2 implementation and planned regression
validation are accepted by the owner.  No final test count or execution duration is invented.

**Finding dispositions (ASTRO01.7.5.2):**

| Finding | Disposition |
|---|---|
| E478/E479 | Closed — lifecycle tuple published atomically with admission; fault publishes ERROR + FAULT + session reset in one `motors_state_lock` section; finite identity before the fault re-check. |
| E482 | Closed — single complete initial base+manual admission (no zero-base session); partial-session reset on failure. |
| E483 | Closed — continuous components + `s_auth` on `motors_state_lock`; atomic validity-check-and-publication; coherent STATE snapshot; `s_power_ok` atomic. |
| E486 | Deferred — unit-verified duplicate-response replay; integrated replay/session validation preserved for 7.5.4/7.5.5. |
| E487 | Closed — DTR-deassert is the sole USB-CDC session-replacement boundary (verified, no defect). |
| E490/E492 | Owner-validated — protocol regression evidence (PROTO01). |
| E493 | Completed — 19 mechanical CDC modules migrated; 12 astronomical modules deferred under `collect_ignore`. |
| E507/E518/E519 | Owner-validated (PROTO01). |
| E520/E522 | Owner-validated — MoveAxis functional ceiling (2.0 deg/s) enforced + tested. |
| E521 | Closed — MoveAxis state (manual-component flags), renewal timing and measurement boundaries corrected (test-only). |
| E523 | Closed — CSV overflow test case corrected (test-only; the parser precedence is normative). |

**Outstanding (preserved, not closed):** the deterministic sub-microsecond fault-between-publication-stages
concurrency interleavings are validated by source-level lock-order reasoning, not by an exhaustive simulator
(none exists, none introduced); E486 integrated replay and all deferred gateway integration (7.5.3/7.5.4/7.5.5);
Go astronomical activation (7.6) and C-astronomy removal (7.7); physical/mechanical bench validation; and the
integrated astronomical regression (ASTRO01.7.6/1.8).  Skipped opt-in tests (`--allow-limit-modification`,
`--nvs-write`) and physical mechanical validation are distinguished from the standard CDC regression.

**Consolidation.**  The temporary `docs/audit/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md` is superseded by this
audit (its K.3.20–K.3.58 trace) and may be removed; no relevant decision, finding, correction or validation
evidence is lost — the approved D01–D37 contract, the v3 command/result/STATE/CAPS layouts, the §18
E-refinements and the owner validation milestones are all recorded here.

**Modified-file inventory (ASTRO01.7.5.2):**

- Firmware: `main/motors/motors_motion_task.c`, `main/motors/motors_enter_error_state.c`,
  `main/motors/motors_internal.h`, `main/motors/motors_power.c`.
- Host tests/harness: `test/host/host_main.c`, `test/host/harness.py`,
  `test/host/test_move_axis_authorization.py`, `test/host/test_unified_tracking.py`.
- CDC suite: `test/proto/client.py`, `test/proto/client_checks.py`, `test/proto/conftest.py`,
  `test/proto/profiles.py`, `test/proto/smoke.py`, and the migrated/corrected `test/proto/test_*.py`
  (mechanical modules; the 12 astronomical modules are deferred, not deleted).
- Docs: `docs/audit/ASTRO01_AUDIT.md`, `docs/audit/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md`, `test/README.md`.

**Commit message (English, for owner execution):**

```
ASTRO01.7.5.2 — MOUNT v3 firmware protocol + concurrency corrections

Ship the MOUNT v3 wire protocol (PROTO_VERSION 3, 18 commands), the MoveAxis
functional velocity ceiling (2.0 deg/s), and the E478/E479/E482/E483 concurrency
corrections: continuous-session components and renewable authorization under
motors_state_lock with atomic validity-check-and-publication against asynchronous
fault cleanup; a coherent STATE snapshot and atomic power access; the principal
lifecycle tuple published atomically with admission; single complete initial
base+manual admission; and fault publication (ERROR + FAULT + session reset) in one
critical section.

Migrate the CDC regression suite to MOUNT v3 (mechanical, degrees-based), defer the
astronomical tests to the gateway, and correct the MoveAxis state/measurement and
CSV overflow fixtures.

Co-Authored-By: Claude Code <noreply@anthropic.com>
```

**ASTRO01.7.5.2 is complete and owner-validated.**  The next increment is ASTRO01.7.5.3 (Go MOUNT v3 client
implementation); it is not started here.  The approved roadmap (ASTRO01 → AST01 → AST02 → AST04 → AST05) is
preserved.

### K.3.59 ASTRO01.7.5.3 — Go MOUNT v3 protocol client analysis [analysis complete; no implementation]

**Status:** analysis and implementation-planning only. No production code, test, build, script, Git,
flash or hardware operation has been performed. Owner approval of the proposed scope is required
before implementation.

**Scope.** Migrate the mount_panel protocol client from MOUNT v2 (`PROTO_VERSION = 2`, ids 0–20) to
the approved MOUNT v3 contract (`PROTO_VERSION = 3`, ids 0–17) recorded in Part I (§I.2–§I.13). The
reusable `internal/proto` transport (framing, `(cmd,id)` correlation, one outstanding request, strict
grammar, detection) and the `statecache`/`events`/accessory packages are unchanged.

**Source inventory (verified).** The v2 client is `internal/mountproto` (`cmd.go` 21 ids / 24 result
codes; `client.go` handshake; `messages.go`; `parse.go`; `capabilities.go` 27 fields; `state.go` 27
fields; `config.go` site/guide/UTC; `control.go` TRACKING/MOVE_AXIS(_BOTH); `action.go`
stop/goto/guide/home/park/unpark/sync/reset/move/limits; `query.go` QUERY_SIDE; `audit.go`;
`detect.go`). Consumers: `internal/mount/*` and `internal/mountaplaca/errors.go`; the audit schema in
`internal/events/details.go`. Test fakes: `scriptedPort` and `requestPort` (literal-line
`go.bug.st/serial.Port`).

**Contract mapping.** v3 = 18 commands with the audit Part I arities/field orders/precision
(position/limits 6 dec, velocity 9 dec, accel 6 dec, duration ms). CAPS 15 fields (§I.6); STATE 18
fields (§I.7); CONFIG_GET 5 fields (limits + rev); CONFIG_LIMITS/SET_HOME split (D27); GOTO/HOME/
QUERY_SIDE → gateway (D06/D07/J.5); SYNC/MOVE removed; result codes 0/1/2/3/4/10/11/12/13 (D36/F10);
all 14 non-read commands cacheable (E486). MOVE_AXIS exposes the originating authorization id (D30);
MOVE_AXIS_RENEW is one combined request decoding both independent per-axis outcomes, distinct from a
command-level INTERNAL (E492).

**Proposed scope (owner to approve).** `internal/mountproto` re-layout plus literal-wire unit tests
(the 7.5.3 deliverable), with the `internal/mount`/`internal/mountaplaca`/`events` consumer
adaptation enumerated as the 7.6 bridge. Two decisions to confirm: (a) whether the 7.5.3 review
surface is the client-only or client-plus-compiling-consumers (§4.3); (b) the Alpaca mapping for
`POSITION_UNCERTAIN` (12) and `INVALID_AUTHORIZATION` (13), both proposed `ErrInvalidOperation` (§4.6).

**Confirmed vs deferred.** E159/E160/E161/E163 are already fixed in the transport and preserved.
E484/E486/E487 (renewal scheduling, integrated replay, session replacement) remain deferred to
7.5.4/7.5.5; §18.9 (firmware sub-microsecond fault race) is non-blocking. Documentation lag: the
firmware `PROTO01_SPECIFICATION.md` and the `mount_panel` `docs/reference/proto01/mount` snapshot
still document v2 — the v3 source of truth is the audit Part I + the firmware proto source.

**Reference.** Full analysis in `docs/audit/ASTRO01_7_5_3_GO_MOUNT_V3_CLIENT_ANALYSIS.md` (single temporary
document; ten required sections including file-by-file plan, regression plan and owner-side
validation commands). D01–D37 and all prior owner-approved refinements are preserved.

**ASTRO01.7.5.3 remains open pending owner approval of the proposed scope and subsequent validation.**

### K.3.60 ASTRO01.7.5.3 — scope refinement + normative documentation synchronization

**Status:** analysis refinement and authorized documentation synchronization only. No production
code, test, build, script, flash or hardware operation has been performed. Production Go
implementation remains pending owner approval of the refined scope.

**Owner review.** The 7.5.3 analysis (K.3.59) is accepted in principle; five issues are resolved as
follows (recorded in `docs/audit/ASTRO01_7_5_3_GO_MOUNT_V3_CLIENT_ANALYSIS.md`, revised):

1. **Compilable checkpoints.** The A/B contradiction is resolved to alternative **B refined**: the
   `internal/mountproto` re-layout is the deliverable, but a broken gateway is not an acceptable
   checkpoint, so the smallest compilable increment also adapts, in lockstep, (a) the mount audit
   payload (`internal/events/details.go` + the mount tables in `schema.go` + the mount `childInsert`
   cases in `writer.go`, `schemaVersion` 2→3) and (b) the `internal/mount` / `internal/mountaplaca`
   consumers. Mechanical operations re-map directly; the astronomical methods (`SlewTo`/`FindHome`/
   `DestinationSideOfPier`/`PulseGuide` direction→velocity and the RA/DEC/LST/SideOfPier
   reconstruction) are re-implemented over the already-validated ASTRO01.6 Go geometry — an
   **explicit 7.6 implementation dependency** pulled into the compiling checkpoint because the v3
   wire removed the commands those methods depended on and no non-fabricating, non-`NotImplemented`
   alternative exists. No parallel client, no compatibility wrapper, no dummy result, no disposable
   state machine. Implementation is distinct from activation: nothing is operationally deployed until
   7.6.
2. **Normative PROTO01 documentation.** `mount_firmware/docs/specifications/PROTO01_SPECIFICATION.md` is rewritten
   to MOUNT v3 (proto `3`, 18 commands, 15-field CAPS, 18-field STATE, 5-field CONFIG_GET, result
   codes 0/1/2/3/4/10/11/12/13), transcribed from the audit Part I and the committed firmware
   `main/proto/*`, and byte-for-byte mirrored at
   `mount_panel/docs/reference/proto01/mount/PROTO01_SPECIFICATION.md` (SHA-256 verified identical).
   The reference manifest (`mount_panel/docs/reference/proto01/README.md`) is updated (proto `3`,
   SHA-256, re-sync note). `PROTO01_COMMON.md` and the accessory contracts are unchanged.
3. **Error semantics.** `POSITION_UNCERTAIN` (12) and `INVALID_AUTHORIZATION` (13) map to
   `ErrInvalidOperation` (1035). The ambiguous "caller re-establishes" wording is removed: an expired
   authorization is never recreated by a failed renewal — only a new explicit `MOVE_AXIS` establishes
   one. Local validation preserves the distinction between malformed/non-finite (`INVALID_REQUEST`,
   1) and finite-out-of-domain (`OUT_OF_RANGE`, 10); the client does not duplicate firmware dynamic
   admission (state gating, `position_uncertain`, MRES/chopper admissibility).
4. **Activation boundary.** Corrected: 7.5.5 is **integrated validation only** (build + unit test +
   CDC), not operational deployment; 7.6 is astronomical activation **and** the single coordinated
   operational deployment. No intermediate deployment removes GOTO/HOME/tracking/
   DestinationSideOfPier; AST-000 is preserved until its validated Go replacement is operational.
5. **Event/audit consistency.** `internal/events` writer infrastructure (`events.go`, `writer.go`
   plumbing, `dbpath.go`, `schema.go` `Open`/`applySchema`, accessory tables) is unchanged; the
   mount-specific payload (details.go structs + mount tables + mount `childInsert` cases) changes in
   lockstep. The SQLite log is dropped-and-rebuilt on `schemaVersion` bump (audit trail, not durable
   state). Removed v2 fields (steps, microsteps, uptime, LST, pier side, astronomical RA/DEC, caps
   booleans) are removed or replaced by genuinely computed values — never fabricated.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, and the E484/E486/E487 deferrals
(7.5.4/7.5.5). The approved roadmap (ASTRO01 → AST01 → AST02 → AST04 → AST05) is unchanged.

**ASTRO01.7.5.3 remains open pending owner approval of the refined scope and subsequent validation.**

### K.3.61 ASTRO01.7.5.3 — Go MOUNT v3 client implementation [implemented; validation pending]

**Status:** production Go implementation complete; **not** compiled, tested, built, flashed or
deployed by this record (the owner performs all execution). The firmware is untouched.

**Implemented (mount_panel only).**

- `internal/mountproto` — rewritten to MOUNT v3: 18 command ids, `ProtoVersion = 3`, 9 result
  codes, 15-field CAPS, 18-field STATE, 5-field CONFIG_GET, `ConfigLimits`, `SlewTo`,
  `SlewAndTrack`, `TrackingStart/Update/Stop`, `MoveAxis` (returns the originating transaction id
  = authorization id, D30), `MoveAxisRenew` (combined per-axis outcomes, command-level INTERNAL
  distinct from per-axis 13), `PulseGuide`, `Stop`, `SetHome`, `Park`, `Unpark`, `Reset`. QUERY_SIDE
  removed. Local validation: non-finite → INVALID_REQUEST, axis enum → INVALID_REQUEST; domain
  ranges forwarded to the firmware. Handshake `proto=3`, incompatible path decoded independently.
- `internal/events` — mount detail payloads (`MountCommand`/`MountResponse`/`SensorMount`) and the
  three mount tables reshaped to v3; `schemaVersion` 2→3 (an existing v2 log is dropped and
  rebuilt — audit trail, not durable state; see K.3.60). Writer infrastructure and accessory
  payloads unchanged.
- `internal/mount` — mechanical operations re-mapped to v3; astronomical reconstruction (RA/DEC/
  LST/SideOfPier, SlewTo planning, DestinationSideOfPier, PulseGuide direction→velocity) reimplemented
  over the existing ASTRO01.6 Go geometry (`germanPlanGoto`/`forkPlanGoto`/`germanAxisToEquatorial`/
  `forkAxisToEquatorial`/`guideDirectionCorrection`); site/time/guide rates gateway-owned (D08/D34);
  the MoveAxis ceiling advertised as `min(2.0, max_continuous_dps)`; the manual-speed ladder
  synthesized from the sidereal rate (2x/8x/32x/128x/256x).
- `internal/mountaplaca` — v3 result-code re-map (INVALID_REQUEST/OUT_OF_RANGE → ErrInvalidValue;
  INTERNAL/INVALID_STATE/POSITION_UNCERTAIN/INVALID_AUTHORIZATION → ErrInvalidOperation;
  HANDSHAKE_REQUIRED → ErrNotConnected); site/guide/UTC getters now error-free.
- `frontend/src/index.html` — removed the two obsolete "Steps" debug rows (canonical steps are no
  longer on the wire). `frontend/dist` must be rebuilt (`node frontend/build.js`) by the owner.

**Specification refinements (§1).** MOVE_AXIS distinguishes the originating authorization id from
the principal operation_id (a manual correction within an active session does not replace it); the
OUT_OF_RANGE description no longer mentions non-finite admission (non-finite is INVALID_REQUEST);
the incompatible-HANDSHAKE fixture uses genuinely different versions (firmware 2 vs gateway 3);
stale internal section references corrected; the firmware spec, Go mirror and reference manifest
are re-synchronized (SHA-256 `28fee289…`).

**Regression coverage.** `internal/mountproto/csv_test.go` rewritten with literal-wire tests for
all 18 commands, CAPS/STATE/CONFIG_GET decoding, handshake (identity + incompatible + malformed),
MoveAxis authorization id, combined renewal outcomes, command-level INTERNAL vs per-axis 13,
result-code mapping, non-finite and invalid-axis rejection. The geometry/tracking/guide/horizontal
pure-function tests are unchanged.

**Known remaining (documented, not done).** Seven v2 consumer test files still reference the
removed v2 wire and must be re-authored to v3 — `internal/mountproto/{parse_test,concurrent_test,
audit_test}.go`, `internal/mount/{cache_test,session_test,state_test}.go`,
`internal/mountaplaca/errors_test.go`. They are **not** deleted (no-eliminate-tests governance);
they will not compile against the new client until re-authored. `frontend/dist/index.html` is not
regenerated (build deferred to the owner). No new confirmed defect beyond the E484/E486/E487
deferrals and the §18.9 residual (firmware-side, non-blocking).

**Validation commands (owner, run from `~/Dev/mount_panel`; no firmware build/flash):**
`go test ./internal/mountproto/...`; `go test ./internal/...` (after re-authoring the seven
consumer tests); `go test -race ./internal/...`; `go build ./...`;
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487. No firmware,
accessory, transport, statecache or ui-binding change. ASTRO01.7.5.3 remains open pending owner
validation.

### K.3.62 ASTRO01.7.5.3 — first review corrections [implemented; validation pending]

**Status:** the nine review findings are corrected in the mount_panel source; no build, test, Git,
flash or hardware operation has been executed. The firmware is untouched.

1. **Tracking-state semantics (confirmed defect).** `mount/state.go` `trackingState()` now returns
   `s.State != "error" && s.TrackingMaintained` — maintained astronomical tracking from the
   normative field (D21–D23), never the continuous execution state. A manual-only MoveAxis session
   (`state == TRACKING`, `tracking_maintained == false`) is no longer reported as tracking. Applied
   consistently to Alpaca `Tracking`, `DeviceState.Tracking`, `SetTrackingRate`, `SlewTo`, `AbortSlew`
   and UI status. Regression: `state_test.go::TestTrackingStateManualOnlyNotTracking`.
2. **GOTO admission (confirmed defect).** `SlewTo` now closes an active continuous session
   (`TRACKING_STOP`) to reach REST before issuing `SLEW_AND_TRACK`/`SLEW_TO` (the firmware admits
   both from REST only, D28), then plans the destination against the post-transition position/time.
   No new planner or state machine; firmware admission unchanged.
3. **AbortSlew/STOP.** `AbortSlew` (explicit) restores maintained tracking only when the pre-abort
   snapshot shows `tracking_maintained` with no fault and no uncertain reference; it never
   auto-restores after a fault, limit or uncertain position. Global STOP never auto-restores.
4. **Dimensioning (confirmed defect).** `maxExpectedDps` (base-velocity dimensioning) is replaced by
   `continuousDimensioningDps()` = the MoveAxis functional ceiling (2.0, `moveAxisMaxDps`) capped by
   `max_continuous_dps` — reserving pulse capacity for later manual/timed corrections (D29), distinct
   from the 2.5 ceiling and the 3.0 REF02 sizing. No arbitrary margin.
5. **Gateway-owned site/guide/UTC.** Manual UTC is now an **advancing offset** (`manualUTCOffset`)
   from the host clock, not a frozen instant. An unconfigured site is tracked by `siteSet` and is
   refused by the equatorial reconstruction (`errSiteNotConfigured`) — never a fabricated zero-site
   reference. Guide rates default to 0.25 (matching the former firmware default). **Persistence
   proposal (owner decision required, not implemented):** site and guide rates are currently
   in-memory for the process lifetime; the gateway has no config persistence. The minimal proposal
   is a single JSON file (e.g. alongside the events DB) holding `{site, guide_rate_ra, guide_rate_dec}`
   read at startup and written on change. No config framework or clock service.
6. **PERF01 coherence (confirmed defect).** `sessionCapture` now also captures the session `caps`;
   `observe()` returns one coherent observation (STATE + caps + site/time + meridian flip) and
   `equatorial()` is a pure function over that context. `DeviceState`, `RightAscension`,
   `Declination`, `SiderealTime`, `Altitude`, `Azimuth` and `Status` all consume the same observation.
   E280/E285/E287/E288 preserved; no second snapshot cache.
7. **Partial command success (confirmed defect).** `MoveAxisSpeed` invalidates STATE after both
   per-axis `MOVE_AXIS` commands regardless of which failed (not atomic, D27), and returns the first
   error. Other multi-command operations were reviewed: `AbortSlew`, `SlewTo` and `SetLimits`
   invalidate on each committed step or are atomic.
8. **SQLite destructive scope (documented).** `schema.go` now states exactly: the `schemaVersion`
   2→3 bump drops **all** event tables (`eventTables` — mount, accessory `eaf/fan/amb`, alpaca and
   the shared `events` table), losing **all** history; the accessory *schema* is unchanged but its
   *history* is not preserved. No destructive operation is executed; the drop occurs only when the
   owner opens a v2 database with this binary.
9. **Test migration.** The seven incompatible consumer test files are re-authored to v3 —
   `mountproto/{parse_test,concurrent_test,audit_test}.go`, `mountaplaca/errors_test.go`,
   `mount/{state_test,cache_test,session_test}.go` — with focused tests for maintained-tracking
   semantics, coherent site/time observation, advancing UTC, concurrency/monotonic ids, audit
   payloads and the v3 result-code map. No assertion was weakened; no historical test was deleted.
   A full source-tree sweep confirms no removed MOUNT v2 symbol remains in the mount tree (the
   accessory packages retain their own independent result codes and command ids).

**Modified files (this review, mount_panel):** `internal/mount/{mount,state,slew,tracking,move_axis,
site,time,astronomy,device_state,status}.go`, `internal/events/schema.go`,
`internal/mountproto/{parse_test,concurrent_test,audit_test}.go`,
`internal/mountaplaca/errors_test.go`, `internal/mount/{state_test,cache_test,session_test}.go`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mountproto/...`;
`go test ./internal/...`; `go test -race ./internal/...`; `go build ./...`;
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487. ASTRO01.7.5.3
remains open pending owner validation.

### K.3.63 ASTRO01.7.5.3 — consumer correctness + approved persistence [implemented; validation pending]

**Status:** the corrections are implemented in the mount_panel source; no build, test, Git, flash,
database or hardware operation has been executed. The firmware is untouched.

**Owner decisions (explicit, applied).**

- **JSON configuration (approved).** A single JSON file `mount_panel/config.json` (in
  `os.UserConfigDir()/mount_panel/`, beside but independent of `events.db`) persists site
  latitude/longitude/elevation and RA/DEC guide rates. Nullable latitude/longitude distinguish a
  missing coordinate from a valid zero; `configured()` requires both coordinates (elevation alone or
  a single coordinate does not establish a site). Loaded at `Init` (malformed/out-of-range → logged
  error, established defaults, never a fabricated zero site); written atomically (temp + rename) on
  each successful `SetSite*`/`SetGuideRate*`, with the write error returned to the caller. Manual
  UTC remains a volatile advancing offset, never persisted.
- **SQLite disposable (approved).** No migration is implemented. The `schemaVersion` 2→3 bump drops
  **all** event tables (mount, accessory `eaf/fan/amb`, alpaca, and the shared `events` table) and
  rebuilds them empty — **all** audit history is lost (accessory schema unchanged, accessory history
  not preserved). The JSON configuration is unaffected. **Manual deployment procedure (owner):**
  before first start with this gateway, delete the obsolete database
  `$(os.UserConfigDir)/mount_panel/events.db` (the gateway will recreate it empty at version 3);
  no migration, conversion, export or backup is provided.

**Corrections.**

- **Session-bound command preparation (confirmed defect).** `planDestination` is now a pure
  function over one coherent observation (caps + position + limits + site + time); `SlewTo` and
  `DestinationSideOfPier` capture the session (`captureSession`) and read STATE/CONFIG_GET/site/time
  bound to that session, re-reading the post-transition position after `TRACKING_STOP`.
- **GOTO validation.** `SlewTo`/`DestinationSideOfPier` refuse when the site is unconfigured
  (`siteConfigured()` → `errSiteNotConfigured`) **before** interrupting maintained tracking; the
  post-transition position/time is used for final planning; `FindHome` remains `SLEW_TO(0,0)` (exact
  mechanical HOME); `MoveAxisBy` re-reads the current position before the absolute slew. One planner,
  no new state machine.
- **AbortSlew (minimal policy for owner approval).** `AbortSlew` restores tracking only when the
  pre-abort snapshot shows maintained tracking with no fault/uncertain reference **and** the
  post-STOP snapshot confirms REST with `termination_reason` neither `limit` nor `fault` and no
  uncertain reference — never resuming motion after a safety termination (D18). Global STOP never
  restores.
- **Dimensioning (corrected).** `continuousDimensioningDps()` now returns the profile
  `max_continuous_dps` (2.5), which bounds the complete admitted B+M+P combination (D29), distinct
  from the 2.0 MoveAxis functional ceiling (`MoveAxisMax`, the AxisRates bound) and the REF02 3.0
  internal sizing. It is not the base velocity and not the manual ceiling.
- **Partial command success.** `MoveAxisSpeed` invalidates STATE after both per-axis commands; it
  stops without issuing the second only on a terminal/ambiguous/protocol failure (not a domain
  rejection, which leaves the second axis independent). No rollback, no auto-recovery.
- **Astronomical validity.** An unconfigured site shows an LST placeholder (`--:--:--`), never a
  fabricated zero-longitude LST; valid zero coordinates are distinguished from missing; every
  reconstructed observation uses one coherent (site/time/geometry) context.

**Regression coverage (corrected claim).** The prior K.3.62 assertion "no historical test was
deleted; no assertion weakened" was **inaccurate**. The seven v2 consumer test files were re-authored
to v3, but the `internal/mount/{cache,session,state}_test.go` re-authoring replaced the 25
PERF01/session harness tests (shared STATE acquisition, mixed freshness, coalescing, selective
invalidation, obsolete-session isolation, terminal closure, etc.) with focused unit tests of the
pure helpers (tracking-maintained semantics, coherent site/time observation, advancing UTC,
`isHandshakeRequired`) plus a new `config_file_test.go`. The full session/cache harness restoration
is a **remaining task** (the original fixtures require the fake serial-port harness, which is not
reconstructed here); the added focused tests cover the corrected semantics (maintained-vs-manual
tracking, site coherence, advancing UTC) and the new JSON persistence, but do not yet restore the
full PERF01 cache/session coverage.

**Modified files (this review, mount_panel):** `internal/mount/{config_file,mount,site,config,
state,slew,tracking,move_axis,guide,status}.go` (+ `config_file_test.go`).

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mountproto/...`;
`go test ./internal/...`; `go test -race ./internal/...`; `go build ./...`;
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`.

**Remaining owner decisions:** none open beyond the approved JSON/schema decisions; the full
PERF01 session/cache harness restoration (item above) and the coordinated manual database reset
remain. **Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487.
ASTRO01.7.5.3 remains open pending owner validation.

### K.3.64 ASTRO01.7.5.3 — persistence correctness + mandatory regression [partial; validation pending]

**Status:** the persistence and session-bound corrections are implemented in the mount_panel
source; no build, test, Git, flash, database or hardware operation has been executed. The firmware
is untouched. The mandatory PERF01 session/cache harness restoration (item below) remains
incomplete and is recorded as such, not claimed done.

**Confirmed defects corrected (stable identifiers).**

- **E524 — JSON persistence race.** `persistConfig()` captured the configuration under
  `m.mu.RLock()`, released the lock, then wrote the file; concurrent setters could persist an older
  snapshot over a newer one. Fixed: a `configMu` serializes the read-modify-write-and-persist of the
  whole candidate as one logical operation (`currentConfig()` → `saveConfigTo` → publish), with the
  complete candidate validated and persisted **before** the in-memory publication, so a failed write
  leaves memory consistent with the last successful persist. Lock order `configMu → mu`; no config
  service, queue, writer or cache.
- **E525 — GOTO pre-validation after tracking interruption.** `SlewTo` acquired CONFIG_GET and
  planned reachability **after** `TRACKING_STOP`, so an unreachable target interrupted valid
  maintained tracking. Fixed: reachability is pre-planned against the pre-transition observation and
  only then is tracking interrupted; the final destination is recomputed against the post-transition
  position/time (pure `planDestination`, no second planner).
- **E526 — session-bound consumer acquisitions.** `PulseGuide`, `SetTracking`, `SetTrackingRate` and
  `MoveAxisBy` re-acquired the client/caps/state independently. Fixed: all four capture the session
  (`captureSession`) and use its `caps`/`c`/STATE; `PulseGuide` refuses an unconfigured site when the
  fork hemisphere is required; no second planner, cache or state machine.
- **AbortSlew (owner-approval policy, not resolved).** The post-STOP restore condition now
  explicitly requires `state == "ready"` (REST) with no fault, limit or uncertain reference — the
  prior comment claiming "confirms REST" was corrected and the condition now matches it. **This
  restoration policy remains subject to owner approval; it is not claimed resolved.**

**JSON regression coverage.** `config_file_test.go` now has ten tests: round-trip, missing-file
defaults, valid zero coordinates, incomplete site, invalid/malformed rejection, individual-update
preservation, validation-before-commit, partial-site reload, concurrent setters (no lost update) and
advancing UTC. They use temporary directories (`saveConfigTo`/`loadConfigFrom` + `Mount.configFile`);
no operational configuration or database is touched.

**Normative validation (§14).** `PROTO01_SPECIFICATION.md` §14 is restored to name the mandatory
common conformance cases (transport, correlation, duplicate response, framing, short write,
disconnect, timeout, session) via `PROTO01_COMMON.md` §12, plus the gateway wire/handshake/error/
consumer unit tests, and the unchanged accessory regression requirement. The Go mirror and manifest
SHA-256 are re-synchronized (`e502c066…`).

**PERF01 regression restoration — still incomplete.** The 25 historical `internal/mount`
cache/session harness tests (shared STATE acquisition, mixed freshness, coalescing, selective
invalidation, CAPS reuse, terminal closure, obsolete-session isolation, consumer-level geometry and
aggregate rejection) were **not** restored: their fixtures require the pre-migration fake serial-port
harness, which is not reconstructed here. The re-authored `cache_test.go`/`session_test.go`/
`state_test.go` remain focused helper tests, not the full consumer harness. This is recorded as
**outstanding**, not deferred to 7.5.4 and not claimed complete. (No historical test was deleted from
the repository; the working-tree files were re-authored to compile against MOUNT v3.)

**Modified files (this review, mount_panel):** `internal/mount/{mount,config_file,site,guide,slew,
tracking,move_relative}.go`, `internal/mount/config_file_test.go`; `mount_panel/docs/reference/proto01/
README.md`; `mount_firmware/docs/{PROTO01_SPECIFICATION,ASTRO01_AUDIT}.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mountproto/...`;
`go test ./internal/...`; `go test -race ./internal/...`; `go build ./...`;
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`. Manual database reset (owner): delete
`$(os.UserConfigDir)/mount_panel/events.db` before first start.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487. The AbortSlew
restoration policy and the full PERF01 harness restoration remain open. ASTRO01.7.5.3 remains open
pending owner validation.

### K.3.65 ASTRO01.7.5.3 — mandatory PERF01 regression restoration [implemented; validation pending]

**Status:** the PERF01/session regression harness was recovered from the pre-migration baseline
(`git show HEAD:internal/mount/{cache,session,state}_test.go`), its response fixtures and assertions
adapted to the MOUNT v3 contract, and the still-applicable tests restored as executable coverage.
No build, test, Git, flash or hardware operation was executed; the firmware is untouched.

**Harness recovered and adapted.** `scriptedPort`/`newScriptedPort`, `delayedPort`/`newDelayedPort`,
`csvPort`/`queuePort`/`newMountClient`/`newQueueMountClient`, `stateReads`/`configReads`, and the
`stateResp`/`configResp`/`newCacheMount` fixtures. The STATE fixture is re-laid out to the 18-field
v3 contract (mechanical `ra_deg`/`dec_deg`, `tracking_maintained`, component booleans,
`operation_id`/`positioning_completed`/`termination_reason`, `config_rev`/`boot_id`, signed
velocities); CONFIG_GET is 5-field (limits). Astronomical-reconstruction consumers (RightAscension/
Declination) are replaced, where the requirement is cache behaviour, by non-astronomical STATE
consumers (Slewing/Tracking/AtHome/AtPark/IsPulseGuiding) so the PERF01 acquisition counts,
freshness windows and coalescing are asserted without fabricating equatorial values.

**Historical coverage mapping (38 functions).**

- **Migrated (27)** — `TestStateSharedAcrossConsumers`, `TestMixedStateFreshness`,
  `TestIsPulseGuidingFreshness`, `TestConcurrentStateCoalescing`, `TestCapsSessionReuse`,
  `TestStopInvalidatesStateOnly`, `TestMutationInvalidationNotDisconnected`,
  `TestSessionLossInvalidatesBothCaches`, `TestObsoleteInvalidateStateSkipsReplacement`,
  `TestTerminalClosureNotOperational`, `TestResetInvalidatesSession`,
  `TestTerminalClosureDuringInvalidation`, `TestObsoleteAggregateRejected`,
  `TestMovementAppendIgnoresObsoleteSession`, `TestStatusTerminalClosureDuringConfig`,
  `TestIsHandshakeRequired`, `TestOnSessionErrorDisconnectsOnHandshakeRequired`,
  `TestOnSessionErrorIgnoresDomainError`, `TestFetchStateDetectsRestart`,
  `TestMoveAxisMaxUsesMoveMaxDps`→`TestMoveAxisMaxUsesContinuousCeiling`,
  `TestDisconnectClearsTransientState`, `TestObsoleteClientDoesNotModifySession`,
  `TestFetchStateIgnoresObsoleteClient`, `TestSideOfPierGatesOnPositionUncertain`,
  `TestDestinationSideOfPierForkDoesNotQuery`, `TestDeviceStateSideOfPierSafeguard`,
  `TestStatusPierSideSafeguard`.
- **Replaced by a v3 equivalent (2)** — `TestConfigSharedAcrossConsumers`→
  `TestLimitsSharedAcrossConsumers` (site left CONFIG_GET, D08); `TestSideOfPierUsesCapturedFlip`→
  the dec_deg-based `TestSideOfPierGatesOnPositionUncertain` + consumer safeguard tests.
- **Obsolete (9), with normative reason** — `TestUTCDateFresh` and `TestSetUTCDateInvalidatesBoth`
  and `TestSetUTCDateHandshakeRequiredInvalidates` and `TestSetUTCDateObsoleteDoesNotSetManualUTC`
  (CONFIG_UTC removed, D08); `TestSetSiteReadModifyWriteFresh` (CONFIG_SITE removed, D08);
  `TestQuerySideUncached` (QUERY_SIDE removed, D07/J.5); `TestPierSideStateTranslation`
  (`pierSideState` removed, pier side now from `dec_deg`); `TestDestinationSideFromResponseRejectsUnknown`
  (`destinationSideFromResponse` removed, `planDestination`); `TestDeviceStateSingleSnapshot`
  (DeviceState no longer reads CONFIG_GET for altitude/azimuth — the single-snapshot guarantee is
  asserted by `TestDeviceStateSideOfPierSafeguard`); `TestAbortSlewPrerequisiteFresh` (AbortSlew is
  now session-bound and subject to the unapproved restoration policy). No historical test was
  deleted from Git history; obsolete ones are removed from the executable suite with the reason
  above, not merely skipped.

**JSON regression completion.** `TestConcurrentSettersNoLostUpdate` now requires every setter to
succeed and verifies every affected persisted property against its in-memory value;
`TestPersistenceFailurePreservesState` proves a failed persist leaves the in-memory configuration
unchanged (temporary dirs only; no operational config/DB touched).

**Modified files (this review, mount_panel):** `internal/mount/{cache,session,state,config_file}
_test.go`; `mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mount/...` (the
restored consumer harness), `go test ./internal/...`, `go test -race ./internal/...`,
`go build ./...`, `CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o
mount_panel .`, `node frontend/build.js`.

**Remaining owner decision:** the AbortSlew restoration policy (K.3.64) remains subject to owner
approval. **Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487.
ASTRO01.7.5.3 remains open pending owner validation.

### K.3.66 ASTRO01.7.5.3 — final regression fixture corrections [implemented; validation pending]

**Status:** focused test-fixture and documentation corrections only; no production change, build,
test, Git, flash, database or hardware operation. The firmware is untouched.

1. **STATE fixture arity (confirmed defect).** `stateWithDec()` in `state_test.go` emitted 22 fields
   (one extra `0` before `position_uncertain`); corrected to the 21-field contract (3 header + 18
   STATE). `stateResp()` already had the correct arity. Production response-arity validation is
   unchanged.
2. **Logically consistent fixtures.** The migrated fixtures no longer use an impossible
   `state == REST` + `tracking_maintained == true` combination: the maintained-tracking assertion in
   `TestStateSharedAcrossConsumers` now uses `stateResp(1, 2, 1, 3)` (TRACKING + maintained), and
   every other REST fixture uses `stateResp(…, 0, 0, 3)` (REST + no maintained).
3. **DeviceState single-snapshot (restored, not obsolete).** `TestDeviceStateSingleSnapshot` is
   restored: it asserts exactly one STATE acquisition, no CONFIG_GET round trip, coherent mechanical
   flags, a `dec_deg`-derived pier side, and finite reconstructed RA/DEC — using the session-bound
   caps and a configured site.
4. **AbortSlew (reclassified).** `TestAbortSlewPrerequisiteFresh`'s freshness requirement is
   **preserved** for the final owner-approved restoration policy, not classified obsolete; no new
   restoration policy is introduced in this increment.
5. **JSON coverage described accurately.** `TestConcurrentSettersNoLostUpdate` requires every setter
   to succeed and verifies each affected persisted property against its in-memory value;
   `TestPersistenceFailurePreservesState` proves a failed write leaves the **in-memory** configuration
   unchanged — it does **not** assert preservation of a pre-existing on-disk JSON file (the atomic
   temp-and-rename write provides that, but it is not exercised by the fixture). No persistence
   architecture change.

**Corrected historical coverage mapping (K.3.65 superseded where it conflicts):**

- **Migrated (28)** — the 27 previously listed plus `TestDeviceStateSingleSnapshot`.
- **Replaced by a v3 equivalent (2)** — `TestConfigSharedAcrossConsumers` →
  `TestLimitsSharedAcrossConsumers`; `TestSideOfPierUsesCapturedFlip` → the `dec_deg`-based
  `TestSideOfPierGatesOnPositionUncertain` + the consumer safeguards.
- **Preserved pending owner policy (1)** — `TestAbortSlewPrerequisiteFresh`.
- **Obsolete (8), with normative reason** — `TestUTCDateFresh`, `TestSetUTCDateInvalidatesBoth`,
  `TestSetUTCDateHandshakeRequiredInvalidates`, `TestSetUTCDateObsoleteDoesNotSetManualUTC`
  (CONFIG_UTC removed, D08); `TestSetSiteReadModifyWriteFresh` (CONFIG_SITE removed, D08);
  `TestQuerySideUncached` (QUERY_SIDE removed, D07/J.5); `TestPierSideStateTranslation`
  (`pierSideState` removed); `TestDestinationSideFromResponseRejectsUnknown`
  (`destinationSideFromResponse` removed). The earlier K.3.65 obsolete count (9) was inaccurate:
  the two reclassified functions were not obsolete.

**Modified files (this review, mount_panel):** `internal/mount/{state,cache}_test.go`;
`mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mount/...`,
`go test ./internal/...`, `go test -race ./internal/...`, `go build ./...`,
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`,
`node frontend/build.js`.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487. The AbortSlew
restoration policy remains the single open owner decision. ASTRO01.7.5.3 remains open pending owner
validation.

### K.3.67 ASTRO01.7.5.3 — first Go regression: compilation corrections (E527) [implemented; validation pending]

**Status:** minimal compilation corrections only; no production-motion, astronomical, cache or
protocol change. The firmware is untouched. No build or test was executed by this record.

**Owner-provided compilation results (recorded verbatim, not validated here).** The owner ran
`go test ./internal/mountproto/...`, `go test ./internal/mount/...` and `go test ./internal/...`;
compilation failed before the mount tests executed. The accessory, shared-transport and statecache
packages compiled and passed independently. The mount/mountproto/mountaplaca/events packages failed
to compile. Functional validation is therefore **not** claimed for any package that failed to
compile.

**E527 — Go compilation defects (confirmed, corrected).**

1. `internal/mountproto/action.go` and `internal/mountproto/control.go` passed a `uint8` `axis` to
   `uint32Ptr(uint32)`. Corrected with an explicit `uint32(axis)` at the event-payload construction
   boundary. Public method signatures, axis validation and wire encoding are unchanged.
2. `internal/mountproto/parse_test.go` used `1.0 / 0.0` (invalid constant division). Corrected to
   `math.Inf(1)`. Nonfinite-input rejection coverage preserved; no numeric validation weakened.
3. `internal/events/events_test.go` `TestRecordMountResponseTyped` referenced the removed v2
   `Microsteps` and `GuideTruncated` columns. Adapted to the MOUNT v3 event schema
   (`position_uncertain`, `operation_id`, `termination_reason`) with matching persistence
   assertions. No SQLite migration; no obsolete production field restored.

A full sweep of the mount/mountproto/mountaplaca/events test tree found no other removed-v2 symbol
references (the remaining `m.Tracking()`/`m.AtPark()`/`ds.*`/`Status.PierSide`/`MountCaps` matches
are the surviving v3 model/struct members, not the removed wire fields).

**Modified files (this review, mount_panel):** `internal/mountproto/{action,control,parse_test}.go`,
`internal/events/events_test.go`; `mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/mountproto/...`,
`go test ./internal/mount/...`, `go test ./internal/events/...`, `go test ./internal/...`,
`go test -race ./internal/...`, `go build ./...`,
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`,
`node frontend/build.js`.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E524/E525/E526
and the K.3.65/K.3.66 fixture corrections. ASTRO01.7.5.3 remains open pending owner validation.

### K.3.68 ASTRO01.7.5.3 — functional regression corrections E528/E529 [implemented; validation pending]

**Status:** focused functional corrections only; no production-motion, astronomical, cache,
protocol or persistence change. The firmware is untouched. No build or test was executed by this
record.

**Owner-provided results (recorded verbatim, not validated here).** E527 is resolved: the
`mountproto` and `mount` packages pass both normal and race-enabled regressions; the shared
transport, statecache and accessory packages also pass; no race-detector warnings appear in the
supplied log. The remaining failures are concentrated in `internal/events` and
`internal/mountaplaca`. A completely passing gateway suite is therefore **not** claimed; integrated
hardware validation remains pending (7.5.5).

**E528 — SQL column/placeholder mismatch (confirmed, corrected).** Static review established
`insertMountResponseSQL` had 33 columns and 34 placeholders, and `insertSensorMountSQL` had 21
columns and 22 placeholders (`insertMountCommandSQL` was correct at 17/17). Both VALUES clauses are
corrected to match their column lists and the `childInsert` bound-argument order (including the
`event_id` binding): 33/33 and 21/21. A focused `TestRecordSensorMountTyped` now exercises the
`event_sensor_mount` INSERT and retrieval across its MOUNT v3 columns. No SQL generation framework,
no suppression of insertion errors, no migration.

**E529 — Alpaca disconnected property regression (confirmed, corrected).** The site/guide/UTC
property getters and setters returned gateway-owned values directly, so the previously validated
NotConnected contract (1027) was lost when the serial link was down. Corrected by adding a
`requireConnected` check at the mountaplaca API boundary (a new `connection.go`): the six getters
(`sitelatitude`, `sitelongitude`, `siteelevation`, `guideraterightascension`,
`guideratedeclination`, `utcdate`) and the six corresponding setters now report `ErrNotConnected`
(1027) when `mount.Get().IsConnected()` is false. The internal `mount` gateway-owned getters/setters
remain independent of firmware communication (JSON persistence, advancing UTC, nullable
coordinates, valid zero values, incomplete-site semantics all preserved). No dummy firmware
requests, no redundant state queries, no new connection dependency in the JSON layer.

**Modified files (this review, mount_panel):** `internal/events/schema.go`,
`internal/events/events_test.go`, `internal/mountaplaca/connection.go` (new),
`internal/mountaplaca/{properties,setters}.go`; `mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** `go test ./internal/events/...`,
`go test ./internal/mountaplaca/...`, `go test ./internal/...`, `go test -race ./internal/...`,
`go build ./...`, `CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o
mount_panel .`, `node frontend/build.js`.

**Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E524/E525/E526.
The AbortSlew restoration policy remains the single open owner decision. ASTRO01.7.5.3 remains open
pending owner validation.

### K.3.69 ASTRO01.7.5.3 — final AbortSlew policy implementation [implemented; validation pending]

**Status:** the owner-approved AbortSlew policy is implemented in the mount_panel source; no build,
test, Git, flash or hardware operation was executed by this record. The firmware is untouched.

**Owner-approved policy (recorded verbatim in intent).** AbortSlew is an application-level operation,
distinct from global STOP. It preserves maintained astronomical tracking when safe, cancels manual/
timed corrections while preserving tracking, stops manual-only MoveAxis motion and finite slews
completely, does not establish a pending SLEW_AND_TRACK tracking phase, and remains at REST/PARKED.
Restoration is permitted only under the full safety conditions (fresh STATE, actual maintained
state, unambiguous STOP, post-STOP REST, valid reference/power, no LIMIT/FAULT/uncertain/ERROR,
session not replaced, same-session caps/rate/dimensioning); it never restores after a safety
termination, and a failed restoration is surfaced, not silent.

**Implemented (`internal/mount/slew.go`).** `AbortSlew` now reads a **fresh** session-bound STATE
(`loadState(cap.c)`, not the cached snapshot), then dispatches on the execution state:
REST/PARKED/ERROR → no-op; SLEWING → `STOP` (no restore); TRACKING manual-only → `STOP`; TRACKING
maintained + timed correction → `abortPreservingTracking` (`STOP` → fresh post-STOP `loadState` →
confirm `ready`/reference/power/no-limit/no-fault → `TRACKING_START` with the selected rate and the
session's `max_continuous_dps`); TRACKING maintained + manual correction → per-axis `MOVE_AXIS(axis,0)`
cancelling the correction while preserving the session. No new firmware command, no second planner,
state machine, queue, cache or watchdog.

**Readability (E529 follow-up).** `requireConnected` is renamed `rejectIfDisconnected` (semantics
unchanged) across `connection.go` and its callers.

**AbortSlew regression coverage (`internal/mount/abort_slew_test.go`).** The recovered harness is
extended with `stateRespFlags` and `newAbortMount`; coverage of the 16 mandated cases: (1) maintained
no-corrections → no command; (2) maintained + manual → `MOVE_AXIS(0,0)`; (3) maintained + timed →
`STOP` + `TRACKING_START`; (4) manual-only → `STOP`; (5/6) finite slew / SLEW_AND_TRACK positioning →
`STOP`; (7) REST/PARKED → no command; (8) stale cached prerequisite → fresh read; (10/11) LIMIT/FAULT →
no `TRACKING_START`; (12) position uncertainty → no `TRACKING_START`; (15) failed `TRACKING_START` →
error surfaced; (13) ambiguous `STOP` → error, no `TRACKING_START`. Case (9) post-STOP REST
verification is asserted in (3)/(10)/(11)/(12); case (14) session replacement is enforced by
`loadState`'s `m.current(c)` check (also covered by `TestFetchStateIgnoresObsoleteClient`); case (16)
obsolete tracking intent is covered by the fresh-read case (8). Each case asserts the exact command
sequence and, for prohibited restoration, verifies no `TRACKING_START` is emitted.

**Modified files (this review, mount_panel):** `internal/mount/slew.go`,
`internal/mount/abort_slew_test.go` (new), `internal/mountaplaca/{connection,properties,setters}.go`;
`mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** focused —
`go test ./internal/mount/ -run TestAbortSlew`; full — `go test ./internal/...`;
race — `go test -race ./internal/...`; build —
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`.

**Checkpoint preparation.** ASTRO01.7.5.3 is prepared for closure **after** the owner confirms the
final regression results; it is **not** marked complete here. After validation, the temporary
`docs/audit/ASTRO01_7_5_3_GO_MOUNT_V3_CLIENT_ANALYSIS.md` must be consolidated into this audit before
removal. Outstanding integration/physical validation (7.5.5) and the next increment (7.5.4) are
preserved; 7.5.4 is **not** begun here. **Preserved:** D01–D37, REF02, AST-000, SAFE-002, PROTO01,
PERF01, E484/E486/E487, E524–E529. ASTRO01.7.5.3 remains open pending owner validation.

### K.3.70 ASTRO01.7.5.3 — final AbortSlew residual corrections [implemented; validation pending]

**Status:** focused residual corrections only; no build, test, Git, flash or hardware operation was
executed by this record. The firmware is untouched.

**Owner regression confirmation (recorded verbatim, no figures invented).** The owner confirms the
regression tests pass with the prior mount_panel patch. Exact test counts, durations and commit
hashes are not claimed.

1. **State-name consistency (confirmed).** `AbortSlew` switched on `"rest"` while the v3 decoder
   represents wire state 0 as `"ready"`. Corrected to `"ready"`; the public state representation and
   `stateNames` are unchanged.
2. **Principal lifecycle verification (confirmed).** `abortPreservingTracking` now captures the
   pre-abort `operation_id` and requires the post-STOP snapshot to have the **same** `operation_id`
   and `termination_reason == "stopped"` (D33) — binding restoration eligibility to the principal
   operation AbortSlew intended to interrupt, and rejecting an unrelated operation's termination as
   evidence of safe restoration. Test fixtures now use realistic `operation_id` (42) and
   `termination_reason` (NONE pre-STOP, STOPPED post-STOP).
3. **Partial manual cancellation (confirmed defect).** When both manual axes were active, a
   successful RA `MOVE_AXIS(0,0)` followed by a failed DEC `MOVE_AXIS(1,0)` returned before STATE
   invalidation. Corrected: STATE is invalidated unconditionally after the manual-cancellation
   attempt, and the DEC command is not retried (no rollback, no auto-retry).
4. **Concurrent restoration safety (documented residual).** The interval between the fresh
   post-STOP `loadState` and `TRACKING_START` is a single round-trip; the existing transport
   `reqMu` serializes each request but does **not** make the multi-command STOP → `loadState` →
   `TRACKING_START` sequence atomic. The `operation_id`/`termination_reason` check mitigates
   concurrent principal replacement, and the firmware's REST-only `TRACKING_START` admission rejects
   a changed state. A complete guarantee (atomic multi-command serialization against concurrent
   application operations) requires the session/operation serialization reserved for
   **ASTRO01.7.5.4**; no temporary state machine, queue, cache or redundant lock is introduced. No
   unsafe restoration behavior is enabled: restoration is either suppressed by the lifecycle check
   or rejected by the firmware admission. This residual is explicitly deferred to 7.5.4.
5. **Focused regression completion.** Added discriminating coverage: power loss before restoration
   (no `TRACKING_START`), principal-lifecycle mismatch (no `TRACKING_START`), and partial manual
   cancellation (both `MOVE_AXIS` issued, error surfaced, no retry); the session-replacement path is
   enforced by `loadState`'s `m.current(c)` check (also `TestFetchStateIgnoresObsoleteClient`), and
   concurrent intent invalidation is covered by the lifecycle-mismatch case. All previously passing
   AbortSlew and PERF01 tests are preserved.

**Modified files (this review, mount_panel):** `internal/mount/slew.go`,
`internal/mount/abort_slew_test.go`; `mount_firmware/docs/audit/ASTRO01_AUDIT.md`.

**Validation commands (owner, from `~/Dev/mount_panel`):** focused —
`go test ./internal/mount/ -run TestAbortSlew`; full — `go test ./internal/...`;
race — `go test -race ./internal/...`; build —
`CGO_LDFLAGS="-framework UniformTypeIdentifiers" go build -tags production -o mount_panel .`;
`node frontend/build.js`.

**Checkpoint.** ASTRO01.7.5.3 is not marked complete before the owner's final validation. The
deferred concurrent-restoration serialization dependency (7.5.4) is recorded above. **Preserved:**
D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E524–E529. Next increment
(ASTRO01.7.5.4) is not begun. ASTRO01.7.5.3 remains open pending owner validation.

### K.3.71 ASTRO01.7.5.3 — final consolidation and validated checkpoint closure

**Status:** **documentation-only consolidation and closure.** No production code, test, firmware,
Git, flash or hardware change was made in this round. The firmware is untouched.

**Owner validation (recorded verbatim, no figures invented).** The owner confirms the regression
tests pass with the final patches; the static review accepts REST state-name consistency, D33
principal-operation identity verification, explicit STOPPED termination verification, partial
manual-cancellation cache invalidation, the power-loss/lifecycle-mismatch regressions, and the
approved AbortSlew policy. ASTRO01.7.5.3 is accepted as a **validated Go development checkpoint** —
not integrated or physical validation — subject to the concurrency dependency below.

**Concurrency safety claim corrected.** K.3.70's statement that "no unsafe restoration behavior is
enabled" is **not established**. A concrete source-level interleaving remains: (1) AbortSlew issues
STOP; (2) it reads a valid post-STOP STATE (expected `operation_id`, STOPPED, REST); (3) a
concurrent global STOP completes; (4) AbortSlew issues `TRACKING_START` from its earlier
observation; (5) the firmware admits it because the mount is still REST. Neither REST-only
admission nor principal-operation identity verification prevents changes occurring **after** the
verification. This is recorded as an identified **source-level concurrency risk**, not an observed
hardware failure; the implementation does **not** completely guarantee concurrent restoration
safety.

**Mandatory ASTRO01.7.5.4 dependency (operational activation blocker).** The next increment must
prevent obsolete application intent from issuing new movement commands, addressing: multi-command
application-operation consistency; session replacement during composite operations; concurrent
invalidation of tracking-restoration intent; global STOP and safety-operation precedence;
authorization renewal coordination; and prevention of automatic expired-authorization
resurrection. The specific solution is analyzed within 7.5.4 before implementation; no temporary
synchronization architecture is introduced here. This dependency must be resolved and validated
before integrated acceptance (7.5.5) and coordinated deployment (7.6).

**Regression coverage accuracy.** `TestAbortSlewPartialManualCancellation` verifies both
cancellation commands, error propagation and absence of retry, but does **not** directly assert the
subsequent STATE-cache invalidation. The generic obsolete-client test is not an end-to-end
concurrent AbortSlew session-replacement regression; the lifecycle-mismatch test does not exercise
the post-verification concurrent intent-invalidation window. These focused concurrent regressions
are preserved as 7.5.4 requirements. The currently passing suite is unchanged this round.

**Consolidation.** The complete ASTRO01.7.5.3 analysis and implementation trace is consolidated
into this audit (Part I for the normative v3 contract; K.3.17–K.3.71 for the analysis, decisions,
corrections, coverage mapping and validation). The temporary
`docs/audit/ASTRO01_7_5_3_GO_MOUNT_V3_CLIENT_ANALYSIS.md` is superseded and may be removed; no decision,
finding, correction, coverage mapping or owner approval is lost. D01–D37, REF02, AST-000, SAFE-002,
PROTO01, PERF01, E484–E529 and all owner-approved refinements (JSON persistence, disposable SQLite
history, AbortSlew policy, D33 identity verification) are preserved.

**Closure.** ASTRO01.7.5.3 is **complete as an owner-validated Go development checkpoint**. It is
not integrated or physical validation; development completion is distinct from operational
readiness. The next increment is **ASTRO01.7.5.4 — Session lifecycle, authorization renewal and
reconciliation**; its analysis/implementation is **not** begun here. Roadmap preserved:
ASTRO01 → AST01 → AST02 → AST04 → AST05; ASTRO01.7.5.5 (integrated validation) and ASTRO01.7.6
(coordinated operational activation) remain.

### K.3.72 ASTRO01.7.5.4 — Session lifecycle, authorization renewal and reconciliation analysis [analysis complete; no implementation]

**Status:** analysis and documentation only. No production code, test, build, script, Git,
flash, database or hardware operation has been performed. The firmware is frozen.

**Deliverable.** `docs/analysis/ASTRO01_7_5_4_SESSION_RENEWAL_RECONCILIATION_ANALYSIS.md` (single
temporary analysis document; fourteen sections). It inventories the current source in both
repositories, analyses the complete MoveAxis authorization lifecycle, session lifecycle,
renewal scheduling and transport contention, composite-operation obsolete-intent windows, the
mandatory AbortSlew residual, cache/observation consistency, lock order and timing, and
recommends a minimal architecture.

**Confirmed gap (E484 concrete manifestation).** The gateway issues `MOVE_AXIS` but discards
the returned authorization id (`internal/mount/move_axis.go:13-58`) and never calls
`mountproto.Client.MoveAxisRenew`; a nonzero manual correction is therefore removed by the
firmware within ≈250–300 ms (`MOTORS_MOVE_AXIS_AUTH_MS` = 250 ms plus the 50 ms coordinator
expiry poll). The client already exposes `MoveAxisRenew` (`mountproto/control.go:76-108`); only
the model-level scheduling is absent.

**New findings.** E530 — composite application operations (`SlewTo`, `AbortSlew`,
`MoveAxisSpeed`, `SetLimits`-from-current) have an obsolete-intent execution window: `reqMu`
serialises individual requests, not composites, so a concurrent global STOP / tracking
disable/rate change / PARK / RESET / session replacement can interleave between a composite's
observation and its final motion command. E531 — `PROTO01_COMMON.md` §2/§11 still carry the
stale `proto=2` and the v2 command/result registry, contradicting MOUNT v3 (documentation only,
non-safety).

**Recommendation (not implemented).** (1) Store per-axis authorization ids under `m.mu` and run
a single 100 ms renewal loop issuing one combined `MOVE_AXIS_RENEW` (skip-if-pending; per-axis
`13` clears that axis; terminal/ambiguous failure stops and clears both; `m.current(c)`/
`sessionDead(c)` re-checked each tick). (2) A single application-level `motionMu` serialising
composite motion operations and terminating/safety operations (total order, lock order
`motionMu → (configMu) → mu → reqMu`); alternative A2 (intent epoch, non-blocking STOP) is
documented as the fallback. Renewal is not a movement admission and needs no STATE invalidation
(PERF01 preserved).

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487 and all prior
owner-approved refinements (JSON persistence, disposable SQLite history, AbortSlew policy, D33
identity verification). The owner decisions required before implementation and the owner-side
timing measurements are enumerated in the analysis document (§16–§17).

**ASTRO01.7.5.4 remains open pending owner review and explicit implementation authorization.**
Roadmap preserved: ASTRO01 → AST01 → AST02 → AST04 → AST05; ASTRO01.7.5.5 is not begun.

### K.3.73 Documentation architecture consolidation — ADR set and lossless migration [documentation-only; owner-authorized]

**Status:** documentation-only migration, performed per the owner's approved
consolidation policies. No production code, test, protocol behaviour, firmware
configuration or build configuration was modified. Functional development remains
frozen.

**Executed:**

1. **ADR set.** Created `docs/adr/` with 14 themed records (D01–D37, each identifier
   preserved and individually anchored) plus `docs/adr/README.md` (index mapping every
   D-id → record → decision/implementation/validation status). No parallel numbering;
   the D-series remains the identifier. `ASTRO01_AUDIT.md` remains the historical
   evidence; the ADR set is the current authoritative decision record.
2. **Analysis relocation (relocate-only).** Moved the eight `ASTRO01_*` analyses to
   `docs/analysis/` and updated every reference (audit, consolidation plan). The active
   7.5.4 investigation remains active; nothing was deleted.
3. **E531 correction.** `docs/specifications/PROTO01_COMMON.md` §2 (device-specific `proto`: mount
   `3`, accessories `2`) and §11 (per-device command-id/result-code scoping replacing
   the stale v2 "global allocation registry") were corrected. No wire behaviour,
   command id, result code or protocol semantics changed. The `mount_panel`
   `docs/reference/proto01/common` mirror was re-copied byte-for-byte (SHA-256
   `d2d0d5cd…`) and the manifest updated.
4. **PERF01 disposition.** The central PERF01 contract remains the roadmap §14; the
   canonical gateway design/implementation is `mount_panel/docs/audit/PERF01_DESIGN.md` +
   `internal/statecache`. A reciprocal pointer was added to both. No PERF01 semantics
   changed.
5. **`.history/` disposition.** `mount_panel/.history/` is editor-generated local
   file history (timestamped `CLAUDE_*`/`README_*`/`.gitignore_*`/`test/*` snapshots,
   git-ignored via `mount_panel/.gitignore`), not project documentation. Left
   completely untouched — not migrated, consolidated, deleted or incorporated.
6. **Entry-point references.** `CLAUDE.md`/`README.md` in both repositories updated to
   reference `docs/adr/`, `docs/analysis/`, and the central product documentation.

**Preserved:** D01–D37, all E-series findings (E341–E531), REF02, AST-000, SAFE-002,
PROTO01, PERF01, the owner-approved AbortSlew policy, and every unresolved/deferred
finding (E484/E486/E487, E530, E531 now corrected). The active 7.5.4 investigation and
its unapproved alternatives (A1/A2, STOP-latency, renewal timing) are unchanged.

**Remaining contradictions:** the accessory firmware specs still cross-reference the
former MOUNT §8 result-code table (e.g. FAN §9 "reused from MOUNT §8"); these live in
the accessory repos, outside this migration, and are noted for a later owner decision.

**Commit:** the owner performs the commit after review; no Git command was executed.

### K.3.74 Roadmap and satellite-tracking directory consolidation [documentation-only; owner-authorized]

**Status:** documentation-only consolidation. No production code, test, protocol
behaviour, firmware configuration or build configuration was modified.

**Executed:**

1. **Canonical roadmap.** `docs/ROADMAP.md` established as the canonical global
   development roadmap (initiative registry, dependencies, exit criteria, current
   implementation/validation status, the approved astronomical sequence
   ASTRO01 → AST01 → AST02 → AST04 → AST05 with no AST03, and the active
   ASTRO01.7.5.4 analysis checkpoint). The misleading `docs/satelital_tracking/`
   category was removed.
2. **Historical snapshot.** The complete original
   `Plan_Global_Mount_Firmware.md` (v1.2, 2026-11-29) was preserved verbatim at
   `docs/audit/Plan_Global_Mount_Firmware.md`, with a header identifying it as a
   historical roadmap snapshot (superseded by `docs/ROADMAP.md`), not a second
   authoritative roadmap. No historical milestone, alternative, experimental result
   or unresolved physical-validation requirement was deleted.
3. **PERF01 canonical contract.** `docs/specifications/PERF01.md` established as the central PERF01
   contract (per-device/per-session snapshots, 800 ms default freshness,
   consumer-specific freshness, explicit fresh acquisition, monotonic timestamp,
   coalescing, mutation/ambiguous/session/reboot invalidation, obsolete in-flight
   rejection, AMB `STATE_VIBRATION` read-and-reset, traffic/latency measurement,
   external Alpaca/Web contracts), distinguishing requirements vs implemented vs
   validation vs deferred. The gateway design remains
   `mount_panel/docs/audit/PERF01_DESIGN.md` + `internal/statecache`; its reference updated
   to `docs/specifications/PERF01.md`. PERF01 semantics unchanged.
4. **Reference updates.** `CLAUDE.md`/`README.md`/plan/audit/mirror and
   `mount_panel` references to the old path updated to `docs/ROADMAP.md` /
   `docs/specifications/PERF01.md` / `docs/audit/Plan_Global_Mount_Firmware.md`.

**Preserved:** REF01, REF02, BASE01, BASE02, MA04–MA08, PROTO01, PERF01, ASTRO01,
AST01, AST02, AST04, AST05, all D/E identifiers, and every historical milestone,
alternative, experimental result and validation limitation from the original roadmap.

**Commit:** the owner performs the commit after review; no Git command was executed.

### K.3.75 Final directory organization refinement [documentation-only; owner-authorized]

**Status:** documentation-only reorganization by permanent responsibility. No
production code, test, protocol behaviour, firmware configuration or build
configuration was modified.

**Canonical layout established:**

- `docs/` (root) — high-level product docs: `PRODUCT_AND_ARCHITECTURE.md`,
  `ROADMAP.md`, `README.md` (navigation), the consolidation plan.
- `docs/adr/` — approved architecture/engineering decisions (D01–D37).
- `docs/specifications/` — normative specs/contracts: `PROTO01_SPECIFICATION.md`,
  `PROTO01_COMMON.md`, `PERF01.md`.
- `docs/audit/` — historical findings/investigations/impl records/validation:
  `ASTRO01_AUDIT.md`, the seven consolidated `ASTRO01_*_ANALYSIS.md`, and the
  historical roadmap snapshot `Plan_Global_Mount_Firmware.md`.
- `docs/analysis/` — active, unresolved investigations: only
  `ASTRO01_7_5_4_SESSION_RENEWAL_RECONCILIATION_ANALYSIS.md`.
- `docs/reference/` — external/component reference: `TMC.md`,
  `MOTOR_17HM19-1684S.md`.

**Reference integrity.** All documentation references across both repositories
updated; the ADR source references re-pointed; the `mount_panel` protocol mirror
re-synced (mount spec SHA `cc3d9763…`) and its manifest updated. The accessory
firmware specs (`eaf/fan/amb`) are **not** migrated — their `docs/PROTO01_SPECIFICATION.md`
paths are unchanged.

**Non-documentation consumers reported (not modified):** `main/proto/proto.h:9`
(comment → `docs/PROTO01_SPECIFICATION.md`) and `test/proto/conftest.py:34`
(comment → `docs/ASTRO01_AUDIT.md`) reference the moved paths; updating them would
be a production/test file change and is left for the owner in a separate change.

**Preserved:** all D/E identifiers, all findings/decisions/contracts/validation
evidence, historical reports (not deleted), and normative specification ownership.

**Commit:** the owner performs the commit after review; no Git command was executed.

### K.3.76 Documentation migration closure [documentation-only; owner-accepted]

**Status:** the documentation migration is **accepted** and ready for
owner-controlled commits. No production or test behaviour, protocol behaviour,
build configuration or `.history/` content was changed.

**Approved allocation policy.** The owner approves **device-scoped command and
domain-result allocation** under PROTO01, preserving the shared command ids
(`0` HANDSHAKE, `1` CAPABILITIES reserved by AMB, `2` STATE/`STATE_DEVICE`), the
common result codes `0–4`, and every existing wire assignment (D27/D37 catalog,
accessory numbering). This supersedes the former PROTO01_COMMON §11 "global
allocation registry"; it resolves E531's policy component and is recorded in the
D27/D37 ADR (`docs/adr/command-catalog-and-version.md`).

**Consolidated.** The temporary `DOC_ARCHITECTURE_CONSOLIDATION_PLAN.md` has been
removed after its durable content was preserved in the permanent documentation: the
directory responsibilities in `docs/README.md` and `docs/WORKFLOW.md` §17; the
canonical ownership in `docs/WORKFLOW.md` §16; the decision-to-ADR mapping in
`docs/adr/README.md`; the E531 correction and allocation policy above; and the
remaining limitations below.

**Remaining open items (preserved):**

- The **required gateway behaviour** (authorization renewal, request sequencing,
  session management, reconciliation) is specified in the active 7.5.4 analysis and
  the audit (E484/E486/E487) but not yet in the normative protocol documentation;
  its canonical home remains an owner decision.
- Whether a central "astronomical contract" document is required beyond audit
  Part J + the ADRs remains an owner decision.
- A1/A2 synchronization alternatives and STOP-latency acceptability remain
  **unapproved**; renewal timing under contention remains **unvalidated**; E530 and
  E484/E486/E487 remain open.
- Outstanding physical validation: REF02 integral (3 mounts), MA04 drift, MA05
  mechanical-under-load, the experimental `max_continuous_dps` ceiling and the
  250 ms/100 ms authorization timing.

**Next action.** Resume the ASTRO01.7.5.4 **analysis** (not implementation); the
functional implementation is not authorized.

**Commit:** the owner performs the documentation commits; no Git command was
executed.

### K.3.77 ASTRO01.7.5.4 — analysis revision: alternatives re-evaluated, A3 recommended [analysis only; no implementation]

**Status:** analysis and documentation only. No production code, test, build, script,
Git, flash, database or hardware operation has been performed. The firmware is frozen.

**Scope.** Re-evaluates the two previously presented synchronization alternatives (A1
global `motionMu`, A2 intent epoch) against the current source and adds a third (A3
intent validation at transport admission). The deliverable
`docs/analysis/ASTRO01_7_5_4_SESSION_RENEWAL_RECONCILIATION_ANALYSIS.md` is revised in
place; no second analysis document was created.

**Conclusions (source-verified):**

- **A1 withdrawn as the default.** A global `motionMu` held across a composite's multiple
  round-trips delays a concurrent STOP by up to the whole composite (N round-trips, each
  bounded only by the 5 s transport timeout); `reqMu` alone gives STOP no priority over
  the composite. This added safety-operation latency is not justified when A3 achieves
  the same guarantee without it.
- **A2 rejected as insufficient.** Checking the intent epoch *before* acquiring `reqMu`
  leaves a check-to-send race: AbortSlew verifies the epoch → a concurrent STOP bumps it
  and completes → AbortSlew acquires `reqMu` and sends `TRACKING_START` from its obsolete
  intent. The firmware's REST-only `TRACKING_START` admission accepts it.
- **A3 recommended.** Validate the intent epoch and session identity **inside** the
  `reqMu` critical section (at the existing `beforeWrite` position,
  `internal/proto/csv.go:223-225`), with a veto-capable admission hook, and order the
  epoch bump **before** the invalidator's own admission. This closes the A2 race, adds
  **no** STOP latency (STOP still waits for at most one in-flight request, as today), and
  introduces one atomic counter plus an internal transport hook — no mutex, no goroutine,
  no queue, no parallel state machine. Lock order `reqMu → m.mu` (in the predicate) is
  acyclic (no path holds `m.mu` then acquires `reqMu`; `disconnect` calls `c.Close()`,
  which does not take `reqMu`). The ordering guarantee (invalidation dominates in every
  interleaving) is demonstrated in the analysis §11.
- **Renewal refinement.** Per-axis authorization ids and renewal outcomes are bound to
  the originating session, axis and MOVE_AXIS transaction id; a delayed renewal outcome is
  applied by compare-and-apply, so it can neither clobber a newer authorization nor be
  mistaken for the newer id's liveness.

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487,
E530, E531, and the owner-approved AbortSlew tracking-preservation policy. No finding
identifier was added or removed; E530's remedy is now specified as A3.

**ASTRO01.7.5.4 remains open pending owner review and explicit implementation
authorization.** A1/A2/A3 and the invalidating-operation set are unapproved; renewal
timing under contention remains unvalidated. Roadmap preserved; ASTRO01.7.5.5 is not
begun.

### K.3.78 ASTRO01.7.5.4 — analysis refinement (owner review of A3) [analysis only; no implementation]

**Status:** analysis and documentation only. No production code, test, build, script,
Git, flash, database or hardware operation has been performed. The firmware is frozen.
This checkpoint records the refinement of the A3 recommendation in response to the
owner's design review; K.3.77 remains the historical record of the first A3 revision.

**Corrected / completed in the analysis (not implemented):**

- **Ordering proof extended.** The proof now covers an operation that captures the epoch
  *after* an invalidator's increment. Application-intent semantics are defined: an
  operation is obsolete iff an invalidator incremented the epoch after its intent capture
  (veto); an operation capturing the post-increment epoch is a genuinely newer
  owner-requested intent (allowed). Capture-at-entry is what distinguishes "concurrent
  with a pending STOP" from "new after STOP". `PulseGuide`/`MoveAxis` do **not** increment
  the epoch, preserving compatible base/manual/pulse composition.
- **Authorization lifecycle completed.** The compare-and-apply rule is extended from
  renewal outcomes to **MOVE_AXIS** outcomes: a per-axis `{authID, authWire}` store under
  `m.mu` applies a MOVE_AXIS outcome only if its monotonic wire id is newer than the last
  applied for that axis, so a delayed outcome cannot overwrite a newer authorization or
  resurrect a cancelled one. The renewal session-only predicate is re-evaluated and
  retained: a stale axis returns `13` without blocking the other axis, and the
  compare-and-apply discards the stale outcome.
- **Renewal scheduling precision.** Session-bound single worker with explicit
  start/stop/restart and no overlap; `time.Ticker` coalesces missed ticks so no catch-up
  burst; the worker is kicked on the first authorization to minimise first-renewal
  latency (including the two-axis `MoveAxisSpeed` case). No deterministic-timing claim.
- **STOP latency claim corrected.** The prior "STOP waits for at most one in-flight
  request" statement is withdrawn: `reqMu` provides mutual exclusion, not priority,
  fairness or a wait bound. A3 adds no composite-wide lock (unlike A1), so it does not
  add composite-wide STOP blocking beyond the status quo, but establishes no strict
  latency bound. Successful termination, explicit rejection and ambiguous completion of
  an invalidator are distinguished.
- **Command/intent classification corrected.** `CONFIG_LIMITS` is a configuration
  mutation (not a read); `SET_HOME`/`UNPARK`/`PARK`/`RESET` are distinct (only `PARK`/
  `RESET` are invalidators); internal prerequisites/cancellations (`AbortSlew`'s STOP,
  `SlewTo`'s `TRACKING_STOP`, `MOVE_AXIS(axis,0)`) carry the predicate but do **not**
  increment the epoch, so an obsolete composite cannot self-invalidate nor interfere with
  a newer operation.
- **Lock order and session coherence justified.** `reqMu → m.mu` is source-justified (no
  path holds `m.mu` then `reqMu`; `disconnect` calls `c.Close()` which does not take
  `reqMu`); the pre-existing `reqMu → events.mu` audit-hook edge (blocking bounded-channel
  send under `reqMu`) is documented. `{c, epoch}` are captured together under `m.mu.RLock`
  with `disconnect` bumping inside its `m.mu.Lock`, so the intent context is coherent.
- **Regression plan corrected and extended.** The delayed-renewal test now exercises the
  stale outcome **after** transport completion and before application (the prior version
  was impossible: `reqMu` prevents a second MOVE_AXIS from completing while a renewal is
  in flight). Added: new operation while STOP is pending, stale MOVE_AXIS publication,
  renewal waiting for admission with one axis replaced, unaffected-axis preservation,
  worker restart, accumulated ticks, obsolete prerequisites/cancellations, invalidator
  rejection/ambiguity, session replacement at the admission/write boundary; firmware
  restart detection and no-automatic-resurrection are restored explicitly.

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, and the owner-approved AbortSlew tracking-preservation policy. No finding identifier
was added or removed.

**ASTRO01.7.5.4 remains open pending owner review and explicit implementation
authorization.** A1/A2/A3 and the invalidating-operation set are unapproved; renewal
timing under contention remains unvalidated. Roadmap preserved; ASTRO01.7.5.5 is not
begun.

### K.3.79 ASTRO01.7.5.4 — final A3 design (owner final refinement) [analysis only; no implementation]

**Status:** analysis and documentation only. No production code, test, build, script,
Git, flash, database or hardware operation has been performed. The firmware is frozen.
This checkpoint records the final A3 design; K.3.77 and K.3.78 remain the historical
records of the earlier revisions. A1 and A2 are not reopened.

**Final design (not implemented):**

- **Pending-STOP admission policy.** `intentEpoch` (atomic) plus `stopPendingCount int`
  under `m.mu`. `Stop` increments both; only a **successful** STOP (`ok`, 0) decrements the
  counter; explicit rejection (`internal`) leaves it set (the firmware is in ERROR /
  admission-closed and refuses motion independently); ambiguous completion or
  `handshake_required` tears the session down (`disconnect` resets the counter). The
  motion-admission predicate checks `stopPendingCount == 0`, so a new movement initiated
  while STOP is pending is rejected (not deferred), and only a genuinely new movement after
  successful STOP is admitted. A counter (not a boolean) handles overlapping STOPs. PARK /
  RESET / tracking-disable remain epoch-only invalidators (distinct semantics, no pending
  gate).
- **Authorization publication inside the transport boundary.** A post-response hook in
  `roundTrip` (under `reqMu`, after `ok`, before release) applies authorization outcomes
  under `m.mu`, so store order equals admission order and the earlier `authWire` guard is
  removed. `NextID` allocation order equals wire admission order (allocated inside `reqMu`,
  `csv.go:195-202`); id rollover fails the session (`csv.go:94-100`). The renewal
  compare-and-apply is retained as the per-axis guard against stale *capture* (distinct
  from delayed *store*). Lock order `reqMu → m.mu` is acyclic (no `m.mu → reqMu` path;
  `disconnect`'s `c.Close()` does not take `reqMu`).
- **Renewal.** Single session-bound synchronous worker; no redundant `inFlight` flag; a
  relative-reschedule rule (`next = now + cadence` after each completion) with no catch-up
  burst (a `time.Ticker` is not used); kick-on-first-authorization for prompt initial
  renewal; session-only + `stopPendingCount == 0` predicate; per-axis compare-and-apply.
  Goroutine termination is distinguished from session isolation; an obsolete worker may
  finish asynchronously only because it cannot write to the wire or modify the new
  session's state; reconnection is not blocked on it.
- **Incompatible composites.** Concurrent GOTO / AbortSlew-vs-GOTO / delayed internal
  prerequisites / `SetTrackingRate` / `SetLimits` from-current are governed by the
  firmware's D28 explicit-transition admission (`invalid_state`), not by a new gateway
  lock; the epoch addresses only the global-invalidator obsolete-intent window (E530).
  Compatible B+M+P operations are preserved (no indiscriminate epoch increment).
- **Failure accuracy.** `onSessionError` disconnects **only** on `handshake_required`;
  other non-`ok` results are surfaced with the session intact; terminal transport failure
  is a separate `c.fail()` → `watch` → `disconnect` path (ambiguous completion). Real
  MOUNT v3 result names are used (`ok`, `invalid_request`, `handshake_required`, `internal`,
  `out_of_range`, `invalid_state`, `position_uncertain`, `invalid_authorization`).
- **Regression plan completed** (pending-STOP, delayed authorization publication, renewal
  cancel/interaction, no-catch-up, worker restart, session replacement with an obsolete
  worker, incompatible-composite interleavings, explicit-rejection vs ambiguous completion,
  firmware restart detection, no-automatic-resurrection, and the existing E530/PERF01
  requirements).

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, and the owner-approved AbortSlew tracking-preservation policy. No finding identifier
was added or removed.

**ASTRO01.7.5.4 remains open pending owner review and explicit implementation
authorization.** The genuinely unresolved owner decisions are enumerated in the analysis
§17 (transport hook shape, authorization-store location, `stopPendingCount` recovery
semantics, invalidating-set/classification, measurement scope). Renewal timing under
contention remains unvalidated. Roadmap preserved; ASTRO01.7.5.5 is not begun.

### K.3.80 ASTRO01.7.5.4 — A3 gateway implementation (written, not executed) [implementation; validation pending]

**Status:** gateway implementation and deterministic regressions written; **not executed,
built or validated**. No test, build, script, Git, SQL, flash, database or hardware
operation was performed. The firmware is frozen and unchanged. K.3.77–K.3.79 remain the
historical design records; this checkpoint records the implementation.

**Modified-file inventory (Go gateway, `~/Dev/mount_panel`):**

- `internal/proto/csv.go` — `roundTrip` gains a veto-capable admission predicate (before
  the write, before the audit hook and pending registration, and without failing the
  connection) and a post-response outcome hook (after the response, before `reqMu`
  release); new `RoundTripRequest`; existing `RoundTrip`/`RoundTripAudited` preserved.
- `internal/mountproto/client.go` — `RequestHooks{Admit, OnResponse}`; `request` accepts
  the hooks (variadic) and routes through `RoundTripRequest`.
- `internal/mountproto/control.go` — `TrackingStart`/`TrackingUpdate`/`TrackingStop`/
  `MoveAxis`/`MoveAxisRenew` accept `hooks ...RequestHooks`.
- `internal/mountproto/action.go` — `SlewTo`/`SlewAndTrack`/`PulseGuide`/`Stop`/`Park`
  accept `hooks ...RequestHooks`.
- `internal/mount/mount.go` — `intentEpoch`, `stopPendingCount`, `authID[2]`, `renewal`,
  `limitsMu` fields; `sessionCapture` carries `epoch`; `disconnect` advances the epoch,
  resets the pending gate and authorization store and stops the renewal worker.
- `internal/mount/motion_intent.go` (new) — intent capture with pending-STOP rejection,
  admission predicate, store/clear/compare-and-apply helpers, invalidator entry.
- `internal/mount/renewal.go` (new) — single session-bound renewal worker (relative-to-
  completion schedule, drained timer, no `inFlight`/`doneCh`/per-axis workers).
- `internal/mount/{move_axis,slew,tracking,stop,guide,park,reset,move_relative,limits}.go`
  — motion operations capture intent and pass predicates; internal prerequisites carry
  the predicate without bumping; `SetLimits`-from-current serialized by `limitsMu`.
- `internal/mount/motion_intent_test.go` (new) — deterministic regressions for the new
  mechanisms (pending-STOP capture rejection, store/clear/compare-and-apply, combined
  renewal, stop clears auth + gate, movement rejected while STOP pending, obsolete
  internal STOP vetoed).

**Design corrections made during implementation (vs K.3.79):**

1. `stopPendingCount` decrements on **completion** (success or explicit rejection), not
   only on success — so a failed STOP never leaves a cumulative residue and a subsequent
   successful STOP leaves no residual; the firmware's ERROR/admission-closed state
   refuses new motion after a rejection, and the error is surfaced. `beginStop` is
   session-identity-checked so a STOP racing a replacement cannot leak an increment.
2. Authorization outcomes are applied inside `reqMu` (post-response hook); `authWire` is
   absent. The renewal compare-and-apply is applied by the worker with the sent ids.
3. The renewal worker has no `inFlight`/`doneCh` and no per-axis workers.

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, and the owner-approved AbortSlew tracking-preservation policy. No finding identifier
was added or removed; no new confirmed defect was recorded.

**Owner-side execution commands** (not executed here; from `~/Dev/mount_panel`):

```sh
# build / vet
go build ./...
go vet ./...

# focused regression (new deterministic tests, race-enabled)
go test -race ./internal/mount/ -run 'CaptureMotionIntent|StoreAuth|ClearAuth|ApplyRenewal|RenewWorker|MoveAxis|StopClears|AbortSlewInternal'

# full gateway regression (race-enabled)
go test -race ./internal/...

# full gateway regression (no race)
go test ./internal/...
```

**ASTRO01.7.5.4 remains open pending independent review and owner validation.** Renewal
timing under contention remains unvalidated (the §18 owner-side measurement plan is the
gate); no timing guarantee is claimed before integrated measurements. Roadmap preserved;
ASTRO01.7.5.5 is not begun.

### K.3.81 ASTRO01.7.5.4 — independent implementation review and corrections [written; validation pending]

**Status:** independent review of the K.3.80 implementation found confirmed defects in the
written (unvalidated) A3 code; they are corrected here. No test, build, script, Git, SQL,
flash, database or hardware operation was performed. The firmware is frozen. K.3.77–K.3.80
remain the historical records.

**Confirmed defects → root causes → corrections (no new finding identifier — these are
corrections to the unvalidated A3 implementation, not new product findings):**

1. **Missing session isolation.** `storeAuth`/`clearAuth`/`applyRenewalOutcome`/
   `finishStop`/`ensureRenewal`/`kickRenewal`/`beginInvalidation` mutated mount state
   without verifying `m.conn == c` under `m.mu`; an obsolete session (whose `reqMu` does
   not serialize across sessions) could publish/clear/apply into a replacement session.
   → All such mutations now take the originating client and check identity inside the same
   `m.mu` boundary; `beginInvalidation` and `beginStop` return whether they acted.
2. **Partial `MoveAxisSpeed` success.** Renewal started only after both axes succeeded, so
   a rejected second axis stranded a successful first axis's authorization. → Each accepted
   nonzero axis now calls `ensureRenewal` + `kickRenewal` independently.
3. **Publication before validation.** The post-response hook published on any correlated OK
   response, before `mountproto.request` validated arity/typed fields. → `storeAuth`/
   `clearAuth` require `result ok, !Malformed, len(fields)==0`; `applyRenewalOutcome`
   requires `len(fields)==2` and valid outcome fields (0/13) before applying.
4. **Renewal outcome applied outside `reqMu`.** `applyRenewalOutcome` ran after
   `MoveAxisRenew` returned. → It now runs in the `OnResponse` hook (inside `reqMu`), with
   per-axis compare-and-apply bound to the sent ids and the originating session.
5. **Renewal error classification.** The worker returned on every error, never invoking
   `handshake_required` session invalidation. → `onSessionError` is now invoked: a local
   veto is ignored, `handshake_required` disconnects, other failures follow the existing
   session lifecycle.
6. **CONFIG_LIMITS.** `limitsMu` did not cover the reset-to-default path, and the from-current
   reads used the *current* session while writing to the *captured* client. → `clearLimitsToDefault`
   is under `limitsMu`; `setLimitFromCurrent` reads `loadState(c)`/`loadConfig(c)` bound to `c`.
7. **STOP-rejection claim.** The docs implied ERROR after every STOP rejection. →
   Corrected: `internal` = latched ERROR (HARDWARE_ERROR); `invalid_state` = closed
   admission without ERROR (NOT_READY). The decrement-on-completion semantics are unaffected
   (both states refuse new motion).

**Files corrected:** `internal/mount/{motion_intent,renewal,move_axis,stop,tracking,park,
reset,slew,limits}.go` and `internal/mount/motion_intent_test.go` (updated signatures plus
added regressions for session isolation, partial-success both axes, malformed/invalid
publication, and `handshake_required` renewal handling).

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, and the owner-approved AbortSlew policy. No finding identifier was added or removed.

**ASTRO01.7.5.4 remains open pending independent review and owner validation.** Renewal
timing remains unvalidated. Roadmap preserved; ASTRO01.7.5.5 is not begun.

### K.3.82 ASTRO01.7.5.4 — focused follow-up review and regression stabilization [written; validation pending]

**Status:** a focused static review accepted the session-identity checks, independent
renewal startup, serialized renewal publication and renewal `handshake_required` handling,
and identified the following further corrections (applied here). No test, build, script,
Git, SQL, flash, database or hardware operation was performed. Firmware frozen.
K.3.77–K.3.81 remain the historical records.

**Corrections (no new finding identifier — corrections to the unvalidated A3 implementation):**

1. **`MoveAxisSpeed` error handling.** Both executed requests' session-relevant outcomes
   are now processed (`onSessionError`) before returning, so a second-axis
   `handshake_required` is not masked by a first-axis ordinary domain rejection;
   `isDomainRejection` now excludes `handshake_required` (session-invalidating, stops the
   composite). Public error-reporting priority (first-axis error first) is preserved.
2. **Async renewal test stabilization.** A command-aware transport seam (`commandPort`)
   generates per-command responses with the request id, so the prompt renewal worker can
   interleave with sequential MOVE_AXIS commands without misaligning a fixed response
   sequence. The renewal behaviour is verified through the synchronous `renew` test; the
   store is verified through the public operations.
3. **Response-validation ownership.** `mountproto.RenewOutcomes` is now the single
   authoritative renewal-outcome validator, used by both `MoveAxisRenew` (typed
   interpretation) and the mount's `applyRenewalOutcome` (publication); the mount's
   parallel parser was removed. Reported trade-off: the mount's publication hooks retain a
   one-line structural guard (result ok, not malformed, arity) because a fully single-path
   would require moving `mountproto` result classification into the transport's `reqMu`
   section — disproportionate for a bounded guard.
4. **`CONFIG_LIMITS` session consistency.** `clearLimitsToDefault` binds its capability
   defaults to the same captured session (`captureSession`) as the write.
5. **Session-isolation regressions.** A genuine replacement session (with active
   authorization identities, a pending STOP count and a fixed intent epoch) is established,
   and the obsolete session's `storeAuth`/`clearAuth`/`applyRenewalOutcome` (including a
   reused transaction id)/`finishStop`/`beginInvalidation`/`ensureRenewal`/`kickRenewal`
   are asserted to be no-ops.
6. **`stop.go` comment** synchronized with the firmware result-code contract (`internal` =
   latched ERROR, `invalid_state` = closed admission without ERROR).

**Files corrected:** `internal/mount/move_axis.go`, `internal/mount/stop.go`,
`internal/mount/limits.go`, `internal/mount/motion_intent.go`,
`internal/mountproto/control.go`, `internal/mount/motion_intent_test.go`.

**Remaining limitations (reported):** the mount's one-line structural publication guard
(§point 3 trade-off); no timing guarantee before integrated measurements; no exhaustive
concurrency-correctness claim; the review's broader interleaving requirements (actual
AbortSlew vs a global invalidator, timer no-catch-up, overlapping STOP, delayed STOP from
an obsolete session) remain specified but not fully exercised at the operation level.

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, and the owner-approved AbortSlew policy. No finding identifier was added or removed.

**ASTRO01.7.5.4 remains open pending independent review and owner validation.** Renewal
timing remains unvalidated. Roadmap preserved; ASTRO01.7.5.5 is not begun.

### K.3.83 ASTRO01.7.5.4 — final focused test corrections [test-only; validation pending]

**Status:** focused test-only correction iteration. **No production code changed** (the
K.3.82 production corrections were accepted at static review). No test, build, script,
Git, SQL, flash, database or hardware operation was performed. Firmware frozen.
K.3.77–K.3.82 remain the historical records.

**Test corrections (deterministic regressions):**

1. **Removed transaction-order assumptions.** The public-operation tests no longer
   hardcode RA id = 1 / DEC id = 2; they derive each stored authorization's identity from
   the actual MOVE_AXIS transaction id recorded for that axis in the command-aware
   transport's wire traffic, so a prompt renewal that consumes an intermediate id cannot
   falsify the assertion.
2. **Synchronized shared-state observations.** Public-operation tests read authorization
   identities through `currentAuthIDs(c)` and other session-owned fields (`conn`,
   `stopPendingCount`, `renewal`, `intentEpoch`) under `m.mu`, so observations are
   consistent while the renewal worker is active.
3. **Strengthened replacement-session worker regression.** The test establishes a
   controlled replacement-session `renewalWorker` (no background goroutine) and verifies
   that obsolete `ensureRenewal`/`kickRenewal` preserve the worker's identity and do not
   signal its stop or kick channel, in addition to the existing store/clear/apply/
   decrement/epoch no-op assertions.
4. **Verified actual renewal after partial success.** The partial-success tests now block
   deterministically on the command-aware seam's renewal signal and assert the emitted
   MOVE_AXIS_RENEW carries the accepted axis's real transaction id (and 0 for the rejected
   axis).

**Remaining coverage limitations (unchanged, explicit):** operation-level interleavings
(actual AbortSlew vs a global invalidator, timer no-catch-up burst, overlapping STOP,
delayed STOP from an obsolete session) and renewal-timing validation remain deferred to
owner execution. No exhaustive concurrency-correctness claim is made; no test is reported
as executed or passed.

**Files corrected (tests only):** `internal/mount/motion_intent_test.go`. Analysis
(Revision 7) updated.

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, E484/E486/E487, E530,
E531, the A3 architecture and the owner-approved AbortSlew policy. No finding identifier
was added or removed.

**ASTRO01.7.5.4 remains open pending owner validation.** Roadmap preserved;
ASTRO01.7.5.5 is not begun.

### K.3.84 ASTRO01.7.5.4 — closure: owner-confirmed Go validation [closed; integrated validation deferred]

**Status:** ASTRO01.7.5.4 is **closed** as an owner-validated Go development checkpoint.
The owner confirms the following commands completed successfully (reported as
owner-confirmed execution, not independently inspected logs; exact counts, durations,
coverage and commit identifiers are not restated):

```sh
go build ./...
go vet ./...
go test -race ./internal/mount/ -run 'CaptureMotionIntent|StoreAuth|ClearAuth|ApplyRenewal|RenewWorker|MoveAxis|StopClears|AbortSlewInternal|ObsoleteSession'
go test -race ./internal/...
go test ./internal/...
```

**Consolidated.** The A3 architecture is implemented and Go-validated: session-bound
motion-intent admission (`intentEpoch` + `stopPendingCount`), transport serialization
boundaries (veto-capable admission predicate + post-response authorization publication
inside `reqMu`), independent per-axis authorization ownership (`authID[2]`, compare-and-
apply), shared `mountproto.RenewOutcomes` validation, partial `MoveAxisSpeed` success,
obsolete-session isolation, the single session-bound renewal worker (relative-to-completion
schedule, no catch-up), STOP admission/invalidation (decrement-on-completion), and
`CONFIG_LIMITS` session consistency.

**Preserved limitations (not closed by this checkpoint):**

- A successful race-enabled run does **not** establish exhaustive concurrency correctness.
- A successful Go run does **not** establish physical CDC timing or real-device behaviour.
- Integrated replay, real-device renewal timing (250 ms/100 ms), and physical motion
  behaviour are **not** validated — deferred to ASTRO01.7.5.5 and physical validation.

**Deferred findings preserved:** E484 (renewal scheduling — integrated timing unvalidated),
E486 (integrated replay), E487 (session replacement — integrated), E530 (obsolete-intent
window — Go-validated at the unit level, not integrated), E531 (corrected documentation).
None is closed merely because the Go regression suite passes.

**Next increment:** ASTRO01.7.5.5 — integrated validation (analysis begun;
`docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md`). ASTRO01.7.6 is not begun.

### K.3.85 ASTRO01.7.5.5 — integrated validation analysis [analysis only; execution not authorized]

**Status:** investigation and validation planning only. No production or test source was
modified, and no test, build, script, Git, SQL, flash, database or hardware operation was
performed. Firmware frozen; gateway at the ASTRO01.7.5.4 validated Go checkpoint (K.3.84).

**Deliverable.** `docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md` — a
validation plan covering: a reusable-infrastructure inventory (firmware `test/host` +
`test/proto` CDC suite; gateway `internal/*` unit tests + `test/alpaca` integration suite +
the `events` SQLite log); a 17-command protocol validation matrix; session/reconnection
scenarios; real-device authorization/renewal validation (E484) distinguishing nominal
100 ms scheduling from measured wire timing and the firmware 250 ms lifetime with its 50 ms
coordinator poll; replay validation (E486); motion/safety validation; profile/physical
validation; a single proposed test addition (a gateway CDC integration test under the
`integration` build tag); timing-measurement methodology (events log + STATE flags); physical
prerequisites; owner-side commands; acceptance criteria; and deferred findings.

**Proposed deferred-finding disposition after 7.5.5:** E484 (functional renewal closable;
timing margin deferred to bench), E486/E487/E530 (closable on integrated evidence), E531
(already corrected). No finding is closed merely because the Go regression suite passes.

**Unresolved owner decisions (from the analysis §15):** (1) authorise the single gateway
CDC integration test addition, or accept validation solely through the existing firmware CDC
+ gateway Alpaca suites; (2) confirm the timing-measurement methodology as E484's functional
gate with the timing margin deferred to bench; (3) confirm the profile reduction
(communication/session/renewal/replay scenarios profile-independent and validated once;
mechanical scenarios per profile).

**Preserved.** D01–D37, REF02, AST-000, SAFE-002, PROTO01, PERF01, the A3 architecture, and
E484/E486/E487/E530/E531. No finding identifier was added or removed. Roadmap preserved;
ASTRO01.7.5.5 remains **open** pending independent review and explicit execution or
implementation authorization; ASTRO01.7.6 is not begun.

### K.4 Test impact and additions [Pending owner validation]

- **Adapted (host):** `test_slew_completion.py` computes the expected destination on the
  finest grid anchored at the start (single rounding) via a non-mutating `_canonical`,
  and adds the double-rounding regression case. `test_fine_positioning.py` was rewritten
  with profile-derived fixtures (no fixed 20°/12° destinations) and non-mutating
  expected-destination helpers.
- **HOME exactness (host):** `test_home_exact.py` asserts HOME reaches the exact
  canonical origin `(0,0)` from any even position and rejects an odd origin — never a
  closest-even approximation; `test_fine_positioning.py` repeats the exact-origin and
  odd-rejection cases.
- **Unchanged (should still pass):** the REF02 curve/step-generator tests,
  `test_microsteps_select.py`, `test_peak_selection.py`, `test_slew_duration.py` (the
  `slew_ramp_duration` function is unchanged), and the CDC/Alpaca suites (the external
  GOTO/HOME behaviour is preserved).
- **New coverage added (host, production path):** fine correction required (coarser
  primary MRES + nonzero residual + MRES 128 after), no correction when the primary is
  already exact, independent per-axis destinations, failed fine correction (fault),
  STOP before the fine correction (no fault, reference preserved), no stale correction
  after cancellation, start-anchored limit representability (even and odd starts),
  single-vs-double rounding at a quantization tie, and global stop on an unexpected limit
  (both axes stopped, tracking not restored, via the test-only `host_gen_set_ra_max_limit`
  hook).
- **Profile-skipped with an explicit reason:** fine-correction and double-rounding
  scenarios are skipped on a profile whose primary grid is already the finest
  (`primary_q == 2`, Monturita) because the scenario is physically impossible there, not
  because of an NRM-HA-specific fixture.
- **Not covered in host (hardware / further harness support):** STOP *during* the fine
  correction (a single short triangular move, not deterministically interruptible in the
  host harness) and an injected final-position-verification mismatch (requires corrupting
  the generator's executed counter mid-operation). These remain explicitly pending and
  are identified as physical/bench validation, not substituted with model-only tests.

**No tests were executed, built, or claimed to pass by this audit.** The owner performs
all execution manually.

### K.5 Owner-side validation commands

Exact commands (run from the repository root unless noted):

- **Firmware builds — all three profiles:**
  ```sh
  source ~/.espressif/v6.0.1/esp-idf/export.sh
  idf.py -B build/nrm_ha    -D MOUNT_PROFILE=nrm_ha    build
  idf.py -B build/bft       -D MOUNT_PROFILE=bft       build
  idf.py -B build/monturita -D MOUNT_PROFILE=monturita build
  ```
- **Host tests (no hardware; compiles the production C, RTOS/RMT mocked):**
  ```sh
  make -C test test-host
  ```
  scoped to the changed suites (NRM-HA profile):
  ```sh
  cd test/host && make build
  NRM_TEST_PROFILE=nrm_ha python3 -m unittest test_fine_positioning \
      test_home_exact test_slew_completion -v
  ```
  and the full host suite across every profile:
  ```sh
  make -C test/host test-all
  ```
- **Isolated execution of the three E443.1 failures** (after `make -C test/host build`;
  the timeout diagnostic now prints `status`, `mres`, `fault` and `fault_reason`):
  ```sh
  cd test/host
  NRM_TEST_PROFILE=nrm_ha python3 -m unittest -v \
    test_fine_positioning.FinePositioningTests.test_negative_slew_lands_exact_direction_and_magnitude \
    test_slew_completion.SlewCompletionTests.test_slew_to_limit_from_odd_start_lands_on_odd_grid \
    test_tracking_resolution.TrackingResolutionTests.test_config_during_slew_then_tracking_restore
  ```
- **Cross-test contamination investigation** (the injected-failure test immediately
  before the first failing fine-correction test):
  ```sh
  cd test/host
  NRM_TEST_PROFILE=nrm_ha python3 -m unittest -v \
    test_fine_positioning.FinePositioningTests.test_failed_fine_correction_latches_fault \
    test_fine_positioning.FinePositioningTests.test_fine_correction_when_target_off_primary_grid
  ```
- **CDC protocol suite (real hardware; HOME-preservation rules apply):**
  ```sh
  make -C test test-cdc NRM_TEST_PROFILE=nrm_ha
  make -C test test-cdc NRM_TEST_PROFILE=bft
  make -C test test-cdc NRM_TEST_PROFILE=monturita
  ```
  (each against the corresponding connected mount; the suite auto-detects the serial
  port by USB VID/PID).
- **PROTO01 unit tests (pure CSV, no hardware):**
  ```sh
  make -C test test-proto
  ```
- **Flash (one connected ESP32; auto-detects the flash port):**
  ```sh
  make -C test flash
  ```
- **Gateway (unchanged):** `go test ./internal/...` in `~/Dev/mount_panel`.
- **Physical/bench validation (owner, safe conditions):** confirm the fine correction
  does not degrade slew smoothness, that HOME returns exactly to the mechanical origin,
  that STOP during the fine correction never reports success, and that no positional
  drift is introduced across MRES transitions.

None of the above has been executed by this audit.

### K.6 Scope boundaries [Preserved]

Not implemented in this increment: unified continuous tracking, additive MoveAxis,
renewable MoveAxis authorization, PulseGuide redesign, SlewAndTrack, execution-state
redesign, MOUNT v3 wire protocol, live gateway astronomy activation, firmware astronomy
removal, Sync, or MA08. No speculative abstractions were introduced.

## Verification statement

- `[Impl]` verified against firmware C and gateway Go on disk and the normative docs;
  `[Owner-approved]`/`[Contract]` quoted from `PRODUCT_AND_ARCHITECTURE.md`,
  `PROTO01_*`, `CLAUDE.md`, the roadmap and D01–D37 + owner refinements.
- Superseded/revised proposals removed and listed only as such; `DEF-*`/`F*` are not
  resolved (contract-defined at most, implementation + validation pending).
- **mount_panel files touched (ASTRO01.6 increments 1–3):**
  `internal/mount/astronomy.go` (modified — consolidated time helpers),
  `internal/mount/status.go` (modified — fractional LST callers),
  `internal/mount/geometry.go` (created, then extended),
  `internal/mount/tracking_rates.go` (created), `internal/mount/guide_direction.go`
  (created),
  `internal/mount/geometry_test.go`, `internal/mount/geometry_plan_test.go`,
  `internal/mount/horizontal_test.go`, `internal/mount/tracking_guide_test.go` (created).
  No firmware change, no protocol change, no live-operation change.
- No test was run, no build, no flash, no hardware, no script, no SQL, no Git operation.
  Numerical equivalence is **not** claimed until the owner runs the test suite.
