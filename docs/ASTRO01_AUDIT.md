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
Wire spec: `docs/PROTO01_SPECIFICATION.md` + `docs/PROTO01_COMMON.md`.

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

Full details in `docs/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`. E443 and ASTRO01.7.1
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
`docs/ASTRO01_E449_MONTURITA_DIR_POLARITY_ANALYSIS.md`.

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

Details in `docs/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`. E443, E449 and ASTRO01.7.1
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
`test/host/test_profile_contract.py`, `test/README.md`; `docs/ASTRO01_AUDIT.md`,
`docs/ASTRO01_E444_E445_EMISSION_DELAY_ANALYSIS.md`,
`docs/ASTRO01_E449_MONTURITA_DIR_POLARITY_ANALYSIS.md`.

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
(new). Docs: this file and `docs/ASTRO01_7_2_UNIFIED_TRACKING_ANALYSIS.md`.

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
`test/host/test_move_axis_authorization.py` (new); `docs/ASTRO01_7_3_MOVE_AXIS_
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
`test/host/test_slew_and_track.py` (new); `docs/ASTRO01_7_4_SLEW_AND_TRACK_ANALYSIS.md` and this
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
`docs/ASTRO01_7_5_MOUNT_V3_MIGRATION_ANALYSIS.md`. Key findings:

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
`PRODUCT_AND_ARCHITECTURE.md`, `Plan_Global_Mount_Firmware.md`, the migration analysis).

**Deferred physical bench validation (pending):** StealthChop resonance bands, direct-start
velocity limits, progressive velocity changes, direction reversals, loss of synchronism,
stalls and vibration (notably motors vibrating without rotating while STEP pulses continue),
position repeatability, and operation under representative load — both axes, all three
profiles. Successful pulse generation is **not** evidence of physical movement. No
StallGuard, automatic chopper switching, new acceleration mechanisms or other speculative
safety features are introduced here; the final per-profile continuous limits come from bench
evidence.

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
