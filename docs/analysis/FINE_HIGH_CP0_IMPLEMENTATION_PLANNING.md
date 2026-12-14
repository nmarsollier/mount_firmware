# Fine/High Motion Architecture (MA10) — CP0 Implementation Planning

**Status:** **MA10 closed.** CP0–CP7 implemented, focused-validated and owner-accepted (final
regression and integration testing completed by the owner). This document is retained as the
implementation-planning record; the authoritative implementation is the current working tree, and the
normative documentation is `FINE_HIGH_DESIGN_SPECIFICATION.md`, `PROTO01_SPECIFICATION.md` and
`PROFILE_DIMENSIONING.md`.
**Reference date:** 2026-12-14.
**Scope:** `mount_firmware` (firmware C + tests + protocol) and `mount_panel` (Go gateway + Alpaca
adapter). `mount_panel` is documentation-only during CP1 (roadmap + ADR registration).
**Target file:** this document (`mount_firmware/docs/analysis/FINE_HIGH_CP0_IMPLEMENTATION_PLANNING.md`).
**Antecedent:** `MA09_SPECIFICATION.md` is deprecated by owner decision and retained as a historical
record; its CP0 record (`MA09_CP0_IMPLEMENTATION_PLANNING.md`) remains the historical implementation
trail and is not a normative source for the replacement. Roadmap initiative **MA10**; ADR **D38**.

> **MA10 validation policy (mandatory, owner instruction).** During intermediate MA10 checkpoints
> (CP1–CP6) the agent must **not** run the full host suite, unrestricted test discovery, or default
> targets that imply the full suite — on H300 or any profile. Only compile affected code and run
> individual tests/modules directly affected by the change, plus specific regressions reproducing a
> demonstrated defect. Validate additional profiles only when the change is profile-dependent; do not
> repeat profile-independent tests across profiles nor re-run already-successful tests after unrelated
> changes. The **complete regression is deferred to CP7** and requires owner authorization. This
> restriction supersedes any earlier instruction that would trigger a full regression during
> intermediate MA10 checkpoints.

This report records: the post-ASTRO01/MA09 source inventory, the owner-approved Fine/High direction,
the superseded MA09 contracts, the contracts that must survive unchanged, the unresolved
architectural/functional questions (including the REF02 representability conflict), proposed
resolutions and consequences, the affected files in both repositories, the proposed protocol and
documentation changes, the incremental implementation checkpoints, validation criteria, and the
current authorization status with the next actionable step.

Authoritative inputs read: `mount_firmware/CLAUDE.md`, `mount_panel/CLAUDE.md`,
`mount_panel/docs/WORKFLOW.md`, `mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md`,
`mount_panel/docs/ROADMAP.md`, `mount_panel/docs/adr/README.md` and the
`continuous-velocity-mechanism`, `renewable-moveaxis-authorization`,
`angular-interface-and-positioning`, `home-and-mechanical-reference` ADRs,
`mount_firmware/docs/specifications/PROTO01_SPECIFICATION.md`,
`mount_firmware/docs/specifications/PROTO01_COMMON.md`,
`mount_firmware/docs/specifications/MA09_SPECIFICATION.md`,
`mount_firmware/docs/specifications/FINE_HIGH_DESIGN_SPECIFICATION.md`,
`mount_firmware/docs/analysis/MA09_CP0_IMPLEMENTATION_PLANNING.md`,
`mount_firmware/docs/VALIDATION.md`, `mount_panel/docs/VALIDATION.md`,
`mount_firmware/docs/reference/PROFILE_DIMENSIONING.md`, `mount_firmware/docs/reference/TMC.md` (§7),
and the production source of both repositories (see §2, §8).

---

## 1. Objective and scope

Replace the MA09 **Fine/Dynamic/Slew** fixed-configuration architecture with a **Fine/High**
architecture that has exactly two mechanical configurations and two motion types, removes runtime
MRES selection and automatic promotion during active movement, derives effective capabilities from a
minimal set of physical profile parameters, and adds a minimal continuous acceleration limiter —
without converting continuous motion into planned positioning.

The two mechanical configurations are:

| Configuration | MRES | Chopper |
|---|---|---|
| **Fine** | fixed per profile | StealthChop |
| **High** | fixed per profile | hardware-controlled hybrid StealthChop/SpreadCycle (TPWMTHRS) |

The two motion types are:

| Motion type | Target | Configuration |
|---|---|---|
| Continuous (`TRACKING`, `MOVE_AXIS`, `PULSE_GUIDE`) | signed velocity per axis | Fine or High |
| Finite (`SLEW_TO`, `SLEW_AND_TRACK`, `HOME`) | absolute position | **High** for the main trajectory |

**High and the main finite slew trajectory share the same mechanical configuration** (owner
decision). Dynamic disappears as a configuration, internal state and promotion mechanism. Automatic
microstepping promotion during active movement is removed.

This document is a **planning deliverable only**. It does not authorize implementation (§12).

---

## 2. Current implementation findings (with source references)

The MA09 architecture is implemented and owner-confirmed in `mount_firmware`. The actual behavior is
the single source of truth; the following is the verified post-ASTRO01 state.

### 2.1 Profile surface (`main/profiles/`)

`MountProfile` (`main/profiles/profiles.h:63-105`) currently carries the MA09 fixed-configuration
fields: `fine_mres`, `fine_max_dps`, `dynamic_mres`, `slew_mres`, plus `full_step_deg`, `gear_ratio`,
`max_slew_dps`, `max_continuous_dps`, `max_manual_dps`, `axes[]`, `slew{accel_dps2,decel_dps2}`,
`hardware`.

Committed values (current working tree):

| Parameter | H300 | BFT | Monturita |
|---|---:|---:|---:|
| `full_step_deg` | 0.9 | 0.9 | 1.8 |
| `gear_ratio` | 300 | 500 | 4 |
| `max_slew_dps` | 6.0 | 4.0 | 20.0 |
| `max_continuous_dps` | 2.5 | 2.5 | 2.5 |
| `max_manual_dps` | 2.0 | 2.0 | 2.0 |
| `fine_mres` | 128 | 128 | 128 |
| `fine_max_dps` | 0.26 | 0.26 | 0.26 |
| `dynamic_mres` | 16 | 8 | 128 |
| `slew_mres` | 8 | 8 | 16 (→ 128 uncommitted) |
| `slew.accel_dps2` / `decel_dps2` | 2.0 / 2.0 | 2.0 / 2.0 | 2.0 / 2.0 |

References: `main/profiles/profile_H300.c:14-23`, `profile_bft.c:21-23`, `profile_monturita.c:20-23`.

**Uncommitted change.** The working tree has `profile_monturita.c` `slew_mres` changed **16 → 128**
(`git diff`). It is not committed and is not part of an approved MA09 or Fine/High checkpoint; it is
flagged for owner confirmation during the next implementation checkpoint.

### 2.2 Continuous session (Fine/Dynamic selection + composition + saturation + promotion)

All in `main/motors/motors_motion_task.c`:

- **State** `s_base_*_dps`, `s_manual_*_dps`, `s_continuous_active`, `s_continuous_maintained`,
  `s_continuous_config`, `s_auth[2]` (`:268-276`).
- **Config mapping** `continuous_config_mres` (`:325-328`), `continuous_config_ceiling` (`:329-332`):
  Fine → `fine_mres` / `fine_max_dps`; Dynamic → `dynamic_mres` / `max_continuous_dps`.
- **Begin** `motors_continuous_begin` (`:410-435`): applies MRES + StealthChop, reloads limits,
  zeroes components, marks active/maintained/config.
- **Apply** `motors_continuous_apply` (`:437-500`): validates the four reachable combinations
  `B`, `B+M`, `B+P`, `B+M+P` via `continuous_combinations_fit` (`:374-399`, ceiling +
  `motors_microsteps_fits`), computes `eff = base + manual` and publishes via
  `gen_hw_load_velocity`; the timed `P` component is generator-owned separately.
- **Initial selection** `motors_continuous_start` (`:972-1056`): maintained (TRACKING) session picks
  Fine if the base fits Fine else Dynamic if it fits Dynamic else `OUT_OF_RANGE`; a MoveAxis-initiated
  (non-maintained) session **always** picks Dynamic (`:998-1001`).
- **Manual saturation** `manual_saturate` (`:343-362`): `M_applied = clamp(M_requested, -L - B, L - B)`
  with conservative float rounding; saturation-to-zero cancels + invalidates the axis authorization
  (D-MA09-02). Call sites `:520-525` (base update), `:703-704` (MoveAxis in-session), `:1413-1414`
  (promotion).
- **Promotion** `motors_continuous_promote` (`:1395-1480`): rejects while a timed guide is active
  (D-MA09-03), re-saturates manual against Dynamic, quiesces only if `dynamic_mres` actually changes,
  applies MRES, sets `s_continuous_config = DYNAMIC`, resumes. Invoked from `motors_tracking_start`
  (`:1525-1528`) when base outgrows Fine.
- **Tracking/stop** `motors_tracking_start` (`:1516-1531`), `motors_tracking_stop` (`:1607`).

### 2.3 Finite positioning, fine correction and HOME

All in `main/motors/motors_motion_task.c`:

- **`motors_slew_to`** (`:1342-1387`) → `slew_body` (`:1105-1245`): fixed `mount_profile.slew_mres`
  (`:1183`), quantum `256/slew_mres`, SpreadCycle (`:1206-1207`), trajectory via `curve_plan_finite`
  (`:1194-1198`), peak verified against `GEN_NORMAL_PULSE_HZ`.
- **Exact HOME**: odd-displacement rejection for target (0,0) (`:1171-1176`); definitive destination
  snapped to the fine grid `fine_q = 256/128 = 2` (`:1217-1222`).
- **Fine correction** `fine_correction_publish` (`:201-252`): coordinator-driven, after both axes
  stop; residual at `mount_profile.fine_mres` (128, quantum 2) + StealthChop; 0.9× pulse-budget speed
  capped at `fine_max_dps`; final verification against `s_fine_def_*` with fault on mismatch
  (`:2029-2035`).
- **`motors_slew_and_track`** (`:1262-1336`): same `slew_body`, pending tracking intent
  (`motors_slew_and_track_pending`); post-slew tracking established by `coordinator_finalize`
  (`:2049-2058`) → `tracking_establish` → `motors_continuous_start(true, ...)`.
- **HOME reference** `motors_set_current_as_home` (`main/motors/motors_reference.c:14-57`);
  `at_home` computed as `executed == 0 && !uncertain` (`motors_motion_task.c:1672`).

### 2.4 Position accounting, generator and safety

- Canonical unit `MOTORS_AXIS_CANONICAL_MICROSTEPS = 256` (`main/motors/motors_internal.h:369`);
  `motors_steps_per_pulse() = 256 / active_mres` (`main/motors/motors_microsteps.c:29-34`).
- Generator: `GEN_TIMER_HZ = 80000`, `GEN_EMIT_US = 25`, `GEN_NORMAL_PULSE_HZ = 20000`
  (`motors_step_generator_hw.c:25`, `motors_internal.h:233-234`); recovery ceilings
  `GEN_MAX_RECOVERY_TICKS = 200`, `GEN_MAX_PENDING_STEPS = 8000` (`motors_step_generator_hw.c:37-44`).
- `executed` is canonical steps, persistent across MRES changes; `gen_hw_set_executed` re-references
  HOME (`motors_step_generator_hw.c:316-330`).
- STOP does **not** set `position_uncertain`; only power loss sets it
  (`motors_power.c:52`), cleared only by `motors_set_current_as_home` (`motors_reference.c:45`).
- Limits: NVS per-profile `lim_<id>` (`motors_limits.c`), generator clamps (`gen_axis_step`).

### 2.5 TMC2209 control (the hybrid gap)

`TmcChopMode { TMC_CHOP_STEALTH, TMC_CHOP_SPREAD }` (`main/tmc/tmc.h:63-66`). `tmc2209_set_chop_mode`
(`main/tmc/tmc_set_chop_mode.c:51-90`) only read-modify-writes `GCONF.en_SpreadCycle` (bit 2),
accounting for the SPREAD pin inversion (`spread_forzado = en_SpreadCycle XOR SPREAD`), verified by
read-back. **The firmware never reads/writes `TPWMTHRS` and has no TSTEP/hybrid switching** — the
only mention is the init comment that `TPWMTHRS` "stays at reset 0" (`main/tmc/tmc_driver.c:146-148`).
Boot forces StealthChop (`tmc_driver.c:133-238`, GCONF bit 2 neutralizes the SPREAD pin); power
restore re-inits at `MOTORS_MAX_MICROSTEPS` (`motors_power.c:80`,
`runtime_setup.c:60` `tmc2209_hw_init(MOTORS_MAX_MICROSTEPS)`).

**Conclusion:** the hardware-controlled hybrid (StealthChop below threshold / SpreadCycle above via
`TPWMTHRS > 0` with `en_SpreadCycle` not forced) described in the design spec §7 is **not currently
implemented**. It requires a new TMC register path (TPWMTHRS write) and a new chopper-mode concept
beyond the current binary enum. The TMC2209 supports it (see `docs/reference/TMC.md` §7.1/§7.3:
`spread_forzado = en_SpreadCycle XOR SPREAD`; `TPWMTHRS=0` → StealthChop only; `TPWMTHRS>0` → hybrid;
TSTEP hysteresis 1/16).

### 2.6 Protocol (MOUNT v5)

- `PROTO_VERSION = 5` (`main/proto/proto_internal.h:18`). 17-command catalog, id 7 retired
  (`proto_internal.h:22-38`).
- CAPS 16 fields (`proto_capabilities.c:29-63`): `max_slew_dps`/`max_continuous_dps`/`accel`/`decel`
  read directly from `mount_profile`; `max_manual_dps` = `proto_manual_dps_wire(motors_effective_manual_dps())`
  (`:57-60`).
- STATE 18 fields (`proto_state.c:11-53`) via one `motors_state_snapshot`; velocity fields are the
  admitted commanded reference (not instantaneous).
- Result codes 0/1/2/3/4/10/11/12/13; `MotorResultCode → wire` mapping at `proto_internal.h:200-213`.
- Idempotency ring `PROTO_SEEN_IDS = 8` (`proto_session.c:27`); all 13 write commands cached.
- D31/D32 hold: no MRES/microsteps/chopper/gear/canonical/Fine/Dynamic on the wire (confirmed absent
  in `main/proto/`).

### 2.7 Gateway (Alpaca) — capability and velocity consumption

Confirmed in the current `mount_panel` working tree (ALP01 package names):

- **AxisRates** `getAxisRates` (`internal/alpacatelescope/properties.go:283-313`) returns a single
  `[{"Minimum":0,"Maximum":hi}]` per axis (empty for the tertiary axis and when `hi ≤ 0`), where
  `hi = Mount.MoveAxisMax()` (`internal/mount/capabilities.go:35-41`) returns the firmware CAPS field
  **`MaxManualDps`** unchanged (`internal/mountproto/capabilities.go:81`, field index `f[15]`). It does
  not use `max_continuous_dps` nor `max_slew_dps`. The advertised range is non-negative `[0, hi]`,
  while the firmware accepts signed rates `[-hi, +hi]`.
- **MoveAxis** `putMoveAxis` (`internal/alpacatelescope/methods.go:171-199`) validates only `Axis ∈
  {0,1}` and delegates to `Mount.MoveAxis` (`internal/mount/move_axis.go:14-37`), which forwards the
  rate verbatim to `MOVE_AXIS` (`internal/mountproto/control.go:41-59`; the response id becomes the
  authorization id, D30). **No rate range or finiteness validation is applied in the Alpaca/mount
  layer** (non-finite is caught by the protocol parser). The gateway relies on firmware `OUT_OF_RANGE`
  (10) → `ErrInvalidValue` (1025) rejection; it never clamps or saturates.
- **MoveAxis renewal** `internal/mount/renewal.go:9-12` — cadence `100 ms`, one combined
  `MOVE_AXIS_RENEW` in flight, serialized under `opMu`; the firmware 250 ms expiry is not a Go
  constant.
- **CanMoveAxis** `getCanMoveAxis` (`internal/alpacatelescope/capabilities.go:117-138`) = `MoveAxisMax()
  > 0` (a firmware-capability value, not a state predicate). `CanSlew`/`CanSetTracking`/`CanSetGuideRates`
  are static `true`.
- **`parseCaps`** (`internal/mountproto/capabilities.go:55-96`) rejects the CAPS report as a protocol
  error if `MaxManualDps > MaxContinuousDps` (`:84-91`) — a consistency bound, not a mirrored formula.
- **Configuration-agnostic** — no `fine`/`dynamic`/`high` concept exists anywhere in `internal/`; the
  gateway sends only angular velocities/accelerations and never selects MRES or chopper.
- **No local mechanical-capability computation** — the only local velocity work is the UI preset
  ladder `siderealDps × {2,8,32,128,256}` (`internal/mount/capabilities.go:6-30`) and a slew-ETA
  estimate (`internal/mount/geometry.go:229-305`) explicitly documented as "not a second motion
  planner".
- **MoveAxis result-code mapping** `mountErrorNumber` (`internal/alpacatelescope/errors.go:51-75`):
  10 → `ErrInvalidValue` 1025; 11/12/13/4 → `ErrInvalidOperation` 1035; 2 → `ErrNotConnected` 1031.

---

## 3. Owner-approved decisions

The following architectural direction is owner-approved (supplied in the CP0 mandate). The final
consolidation (§3.1) is authoritative: where an item below conflicts with §3.1 (e.g. restoration after
manual movement, reject-not-saturate), §3.1 prevails.

1. **MA09 is deprecated** and retained exclusively as a historical record. Its replacement must not
   preserve obsolete implementation mechanisms merely for internal compatibility.
2. **Exactly two mechanical configurations**: Fine (fixed MRES, StealthChop) and High (fixed MRES,
   hardware-controlled hybrid StealthChop/SpreadCycle).
3. **Two motion types**: continuous velocity-controlled, and finite position-controlled.
4. **Remove Dynamic** and **remove automatic microstepping promotion during active movement**.
5. **High and the main finite slew trajectory share the same mechanical configuration.**
6. **Mechanical profile simplification**: replace redundant angular velocity/acceleration constants
   with the physical parameters `full_step_deg`, `gear_ratio`, `fine_mres`, `high_mres`,
   `fine_max_rpm`, `high_max_rpm`, `hybrid_threshold_rpm`, `accel_rpm_s`. Preserve independent
   mechanical safety restrictions where applicable.
7. **Capabilities are calculated centrally in the firmware** as `min(motor RPM limit, STEP-generation
   capacity, independent mechanical limit)`; the panel **consumes** these without duplicating the
   calculations.
8. **Three configuration-selection policies** over the same two mechanical configurations:
   - Astronomical tracking: **explicit** Fine/High selection from the panel.
   - Manual MoveAxis: **automatic** selection at the start of the manual session (Fine if the initial
     effective velocity fits Fine, else High if admissible); subsequent updates retain the session
     configuration; no MRES promotion/demotion mid-session.
   - Finite slew: **High**.
9. **Safe restoration** of the preceding tracking configuration when manual movement terminates
   (investigation required).
10. **Explicit High selection** remains available for variable-speed satellite tracking, including
    sessions that begin at low velocity.
11. **Alpaca `AxisRates` publishes a stable full supported velocity range**, independent of the
    selected tracking configuration; no mode-dependent AxisRates; no silent saturation of externally
    requested velocities; no automatic MRES promotion during an active manual session. Distinguish
    published global capabilities from state-dependent command admission.
12. **Continuous acceleration limiter** — minimal, based on the maximum permitted change in signed
    STEP frequency per control interval; retains current executed velocity between updates; handles
    acceleration/deceleration/direction reversal; preserves regular hardware-generated pulses; does
    not restart the ramp on command renewal; preserves safety precedence. No second trajectory
    planner or new motion state machine.

Investigation is also mandated for: simultaneous axes, session ownership, authorization renewal,
tracking composition, safe configuration transitions, PulseGuide timing, STOP and braking distances,
TMC2209 TPWMTHRS/chopper configuration, safe MRES reconfiguration, canonical position units and
destination representability, and existing tests that protect contracts independently of MA09.

### 3.1 CP0 consolidation — additional owner-confirmed decisions (final)

The following are **owner-approved** and distinct from the supervisor proposals in §15:

- **Finite positioning uses High throughout (supersedes the 128 final correction).** The entire
  SLEW_TO runs at the High resolution with the hybrid chopper — acceleration, cruise, deceleration and
  any final adjustment — with no separate final correction resolution.  The displacement is quantized
  onto the High grid and the executed counter reports the actual reached position, never an unexecuted
  destination.  (Supersedes the earlier CP0/CP1 decision to retain a 128-microstep final correction.)
  **Superseded at CP7:** the final architecture restored a residual **Fine** correction after the
  principal High trajectory (see §7 and `FINE_HIGH_DESIGN_SPECIFICATION.md` §10) — this CP0 "High
  throughout" decision is retained only as the historical record of an intermediate decision.
- **Mechanical configurations.** Fine = fixed profile MRES + StealthChop; High = fixed profile MRES +
  hardware-controlled hybrid StealthChop/SpreadCycle; the main finite slew trajectory shares High.
  Dynamic and automatic MRES promotion during active continuous movement are obsolete.
- **Selection policy (startup) and immutability.** The Fine/High selector is the panel's **startup
  policy** for a new continuous session from REST: Fine starts in Fine if the initial effective
  velocity fits Fine, else High if required; High always starts in High. The active configuration is
  immutable until the session terminates. A manual MoveAxis during active tracking belongs to the
  existing session (no separate configuration, no temporary High, no restoration). Final normative
  behavior is in `FINE_HIGH_DESIGN_SPECIFICATION.md`.
- **Velocity limiting (saturation).** A valid requested velocity exceeding the active configuration's
  capability is **saturated** to the applicable maximum, preserving direction; the configuration is
  never changed to satisfy it. Malformed and independently-prohibited requests remain rejected.
  Requested, limited and executed velocity are distinguished in telemetry.
- **Capability calculation.** Minimal physical profile parameters; effective velocity limits computed
  centrally as `min(configured motor RPM limit, STEP-generation frequency limit, independent
  mechanical restriction)`. The panel consumes the calculated capabilities and does not reproduce the
  calculations. The experimental profile targets are retained and are **not** presented as physically
  validated capabilities.
- **Alpaca.** A stable full `AxisRates` range, independent of the selected regime; global capabilities
  are distinguished from state-dependent command admission; no automatic MRES promotion during an
  active manual session.

---

## 4. Superseded MA09 contracts

The following MA09 mechanisms are superseded by the Fine/High direction (they are removed or
replaced, not preserved for internal compatibility):

1. **`dynamic_mres` / the Dynamic configuration** — replaced by High. `CONTINUOUS_CONFIG_DYNAMIC`
   (`motors_internal.h:446-449`), `continuous_config_ceiling` Dynamic branch, and the Dynamic ceiling
   `max_continuous_dps` as a "second continuous regime" are removed. (Whether `max_continuous_dps`
   survives as an independent mechanical ceiling, or is replaced by `high_max_rpm`-derived capacity, is
   decided in §7/§9 — see the redundant-constant question below.)
2. **Fine→Dynamic promotion** — `motors_continuous_promote` (`motors_motion_task.c:1395-1480`) and
   the D-MA09-03 promotion-while-guiding rejection guard are removed. No promotion of any kind during
   active movement.
3. **Manual saturation** (D-MA09-01/D-MA09-02) — `manual_saturate` (`motors_motion_task.c:343-362`)
   is superseded. The new contract **rejects** requests that exceed the active session's capacity
   (atomic reject, prior operation preserved), and never silently saturates an externally requested
   velocity. D-MA09-02 (saturate-to-zero) disappears with it.
4. **Runtime peak-velocity slew-MRES selection** — already removed in MA09 CP5; `slew_body` pins
   `slew_mres`. It is superseded by the shared **High** MRES for the main finite trajectory.
5. **`fine_max_dps` as a velocity ceiling for the Fine *tracking* regime** — replaced by a
   `fine_max_rpm`-derived capacity (and possibly a distinct final-correction resolution, §6/§7).
6. **`slew_mres` as an independent third MRES** — superseded by `high_mres` (High == main finite
   slew). The independent Slew configuration field disappears.
7. **`max_manual_dps` / `max_continuous_dps` / `max_slew_dps` / `accel_dps2` / `decel_dps2` as
   redundant angular constants** — these cease to be the source of truth where they are derived from
   the physical parameters (§7); any genuinely independent mechanical ceiling is preserved explicitly.
8. **`continuous_mres_dps` / `slew.gentle_distance_deg`** — already removed in MA09 CP6/CP5.

---

## 5. Contracts that must remain unchanged

These approved contracts are not part of the Fine/High replacement and must be preserved (or only
changed through the explicit owner-approved change in §3):

- **REF02 canonical position authority** — `MOTORS_AXIS_CANONICAL_MICROSTEPS = 256`,
  `motors_axis_deg_per_step()`, round-to-nearest, executed-position accounting
  (`MOT-001`, D12). **The representability/exact-HOME consequence is the central unresolved item in
  §6.1 — it must not be silently dropped.**
- **D13** — generalized fast positioning + fine correction (single absolute positioning primitive,
  firmware-internal fine correction, no speed parameter).
- **D14** — absolute positioning only.
- **D15/D16/D19/D22/D29** — one continuous velocity mechanism, independent signed base velocities,
  timed-correction replacement without queue, four-combination admission, single dimensioning.
  *(The D22 "no continuous ramps" consequence is superseded by the owner-approved limiter — §7.6.)*
- **D17/D23/D20/D28** — SlewAndTrack composite, tracking session lifecycle, movement termination,
  explicit transitions (no implicit replacement).
- **D18/D25** — global stop on limits (no auto-restore); fault recovery and mechanical-reference
  authority; STOP never auto-resumes; STOP does not redefine HOME or unpark.
- **D24/D30** — renewable MoveAxis authorization (250 ms / 100 ms experimental), originating
  transaction-id identity, per-axis expiry, no expired-authorization resurrection.
- **D27/D31/D32/D33/D35/D36/D37** — 17-command catalog, CAPS/STATE minimality (no MRES/chopper/gear/
  canonical on the wire), operation identity, precision 6/9/6, minimal result codes, protocol v5.
  *(CAPS/STATE surface changes are the protocol-change proposal in §9, which requires owner approval.)*
- **MRES-002/MRES-005/MRES-006** — session-stable MRES, exact-HOME representability, no MSCNT
  compensation.
- **REF-001/REF-002/SAFE-001/SAFE-002/SAFE-003** — HOME reference, PARK, limits, uncertainty latching
  (power-loss-only), failure handling.
- **GEN-001..GEN-004** — one generator, timing, bounded debt, cache-safety.
- **PROTO01_COMMON** framing/grammar/handshake/idempotency/session rules.
- **Flashing policy**, **HOME-preservation testing rules**, and the incremental-validation policy
  (`CLAUDE.md`, `docs/VALIDATION.md`).

---

## 6. Unresolved architectural and functional questions

### 6.1 REF02 destination representability vs a coarse Fine MRES — RESOLVED (owner-approved)

**Resolution (owner, final):** retain the 128-microstep internal final-positioning correction; two
selectable configurations (Fine, High); the internal 128 correction is not a third selectable regime
(§3.1). The analysis below remains as the rationale and the representability constraint that the
retained correction preserves.

The design spec §12 flags the conflict explicitly. The current code enforces `fine_mres ==
MOTORS_MAX_MICROSTEPS` (128) in `motors_fixed_config_validate_for` (`main/motors/motors_fixed_config.c:42-44`),
and the exact-HOME / final-representability guarantee is built on the finest grid (`quantum = 256/128
= 2`).

The proposed profile table (§6 of the design spec) sets `fine_mres = 32` for BFT/H300 (and `high_mres
= 4`) so that `fine_max_rpm = 80` fits the 20 000 Hz pulse budget (BFT ≈ 17 067 Hz). A quantum of
`256/32 = 8` canonical steps is **not** the finest grid, so:

- destinations previously representable at quantum 2 are not representable at quantum 8;
- exact HOME (odd-displacement rejection + final verification at quantum 2) requires a 128 resolution
  somewhere.

This is the exact tension the design spec names: *"Dos regímenes de usuario siguen siendo la
arquitectura, pero si se exige literalmente solo dos MRES físicos, habrá que resolver este conflicto
de contrato antes de implementar."*

The two "exactly two configurations" are the user-facing regimes; the open question is whether a
**third, internal** MRES (128) may exist exclusively for the finite final-correction phase (as today's
`fine_correction_publish` already does at `mount_profile.fine_mres = 128`). That internal MRES is not a
"configuration" the panel selects and is not a continuous regime, but it is a third physical MRES.

### 6.2 Fine ceiling vs guiding capacity

Raising Fine to `fine_max_rpm = 80` (0.96 °/s BFT, 1.6 °/s H300) while dropping `fine_mres` to 32
also re-opens the MA09 R02 question in a new form: does the full public guide-rate range (0–1 °/s)
fit Fine? Under the old Fine=128 the answer was "only up to ~0.19–0.25 °/s". Under Fine=32 the pulse
budget is no longer the binding constraint (BFT fine ≈ 17 kHz at 0.96 °/s), so `fine_max_rpm` itself
becomes the binding limit, but the **StealthChop characterisation** at 80 RPM is unproven. The
unresolved decision is whether Fine must admit the default 0.25 °/s guide combined with sidereal
(now satisfied by the raised ceiling) and whether the full 0–1 °/s range is guaranteed (still not).

### 6.3 TPWMTHRS hybrid — new driver capability, chopper transition risk

The hybrid chopper is not implemented (§2.5). Unresolved specifics: the exact TPWMTHRS write path and
verification; the per-axis threshold derived from `hybrid_threshold_rpm` (`TPWMTHRS ≈ fCLK / (N · R_threshold
· 256 / 60)`, design spec §7); the 20-bit range and quantization error; the fact that the threshold
depends on STEP frequency (per-axis, independent) not on the requested velocity; and the torque/
resonance/step-loss risk at the threshold crossing, especially with repeated direction reversals. If
the hybrid fails physical validation, the fallback is **High forced to SpreadCycle**, decided as a
design change — not a hidden third regime (§7.4).

### 6.4 PulseGuide under a continuous acceleration limiter (BLOCKING for the limiter)

A timed correction contributes `P` for an exact duration; its angular area is `P · duration`. Applying
the continuous ramp to `B + P` would either alter the requested area or prolong the correction past
its authorized duration. The design spec §11 proposes to ramp `B`/`M` but preserve `P`'s timed
mechanism (and reject cases where the transition cannot be physically guaranteed). This interaction —
and how a guide-velocity change is admitted while the limiter is active — is unresolved and is a
gate for the limiter checkpoint (§10 CP4).

### 6.5 Continuous acceleration limiter — exact mechanism

Unresolved design details (design spec §10): where the limiter state lives (coordinator re-loading a
ramped velocity each control interval vs a generator-internal varying-velocity mechanism); the control
interval and deadline; anomalous-`dt` clamping; phase continuity across ordinary updates; direction
reversal (decelerate to zero, safe DIR setup/hold, accelerate opposite); and ordinary braking
distance `v²/(2a)` before limits (BFT 6 °/s @ 2.04 °/s² ≈ 8.82°; H300 10 °/s @ 2 °/s² ≈ 25°) vs
STOP/LIMIT/FAULT precedence (which bypass the ramp). The requirement "do not restart the ramp on
command renewal" implies a persistent limiter reference that survives idempotent `TRACKING`/`MOVE_AXIS`
renewals.

### 6.6 Configuration selection and immutability — resolved (final model)

The earlier "manual MoveAxis auto-selects a separate configuration during tracking" and "tracking
restoration after manual movement" questions are obsolete. The final model (§7.7, spec §6/§7): the
Fine/High selector is a startup policy for new sessions from REST; the active configuration is
immutable until termination; a manual MoveAxis during active tracking belongs to the existing session.
No open question remains here.

### 6.7 MA08 (External Tracking) / AST05 overlap — now a supervisor proposal (§15.4)

MA08 (External Tracking, documented not implemented; `PRODUCT_AND_ARCHITECTURE.md` §16) specifies a
fast continuous mode with `max_slew_dps` ceiling, SpreadCycle, MRES sized for max slew, fixed session,
controlled deceleration, anticipatory braking. The Fine/High **High** configuration and the continuous
limiter substantially overlap MA08's mechanism and the owner's "explicit High for variable-speed
satellite tracking". Unresolved: whether Fine/High **subsumes** MA08 (and parts of AST05), or whether
MA08 remains a distinct session-policy layer on top of High. This affects roadmap registration (§9.4).

### 6.8 Selected startup policy vs active configuration — resolved

Fine/High changes occur only at REST. The wire distinguishes `selected_policy` (the startup policy)
from `active_config` (the configuration in effect). The boot default is Fine; the selection is not
persisted initially. The admission/result codes for a selection not at REST are defined at the
protocol checkpoint (§9.5).

### 6.9 Protocol surface — capability vs diagnostic vs selection

Unresolved (design spec §13): the exact wire shape for (a) per-regime capabilities, (b) a Fine/High
selection command with unambiguous idempotent result, (c) coherent state including confirmed
selection, active configuration, target vs instantaneous velocity reference, and limiting-factor
flags, and (d) optional diagnostics (MRES, RPM, STEP Hz, resolution, hybrid threshold). This requires
a **protocol revision** (proposed v6, unassigned) because it changes CAPS/STATE semantics
incompatibly — see §9.

### 6.10 Independent mechanical safety ceilings

Whether any existing angular ceiling (`max_slew_dps`, `max_continuous_dps`, `max_manual_dps`) survives
as an *independent* mechanical restriction (not derivable from RPM/STEP) must be established per
profile. The design spec §4 says preserve "any independent mechanical ceiling"; the current 2.0 °/s
manual ceiling is such an example (E522). This decides whether `max_manual_dps` remains a profile field.

---

## 7. Proposed resolutions, alternatives and consequences

### 7.1 REF02 representability (owner-approved)

**Recommendation.** Keep **exactly two user-facing configurations** (Fine = `fine_mres`, High =
`high_mres`), and retain a **firmware-internal final-correction resolution of 128** used *only* by the
finite positioning phase (the existing `fine_correction_publish` path already does this). Formally:

- The internal final-correction MRES is **not** a third selectable configuration and is **not** a
  continuous regime; it is a finite-positioning implementation detail with the same status as the
  current fine-correction phase (D13 "fine correction is internal to SlewTo").
- REF02 destination representability and exact HOME are preserved exactly (quantum 2 final
  verification), as today.

**Consequence.** The firmware has three physical MRES values (Fine, High, 128-correction) but two
*selectable* configurations; the panel is unaware of the correction MRES (consistent with D31/D32).
`motors_fixed_config_validate_for`'s `fine_mres == 128` constraint (`motors_fixed_config.c:42-44`) is
**replaced** by a new invariant: `fine_mres`/`high_mres` are supported powers of two; the
final-correction resolution is pinned to `MOTORS_MAX_MICROSTEPS` internally.

**Alternative A.** Redefine the destination grid to the Fine grid (no 128 final correction). Rejected:
it breaks REF02 exact-HOME and destination representability, requires re-validating HOME/reference
migration, and is not owner-approved. Consequence: **not recommended**; requires explicit owner
authorization to even propose (§6.1 of the design spec).

**Alternative B.** Keep Fine = 128 (as MA09) and accept a lower Fine ceiling (STEP-limited to ~0.28
°/s BFT / ~0.47 °/s H300). Consequence: the owner's `fine_max_rpm = 80` target cannot be met at
MRES 128 within the 20 000 Hz budget; this contradicts the supplied profile targets. Flagged for
owner decision (target speed vs resolution priority).

### 7.2 High == finite slew (resolved by owner)

The main finite slew trajectory uses `high_mres` and the hybrid chopper. `slew_mres`/`slew_max_dps`
fields are removed; the finite-planning path reuses the High configuration's MRES and derived
velocity/acceleration. The final-correction phase remains 128/StealthChop (§7.1). Consequence:
`motors_slew_to`/`slew_body` change MRES selection from `slew_mres` to `high_mres` and chopper from
forced SpreadCycle to hybrid (`TPWMTHRS > 0`).

### 7.3 Centralized capability calculation

**Recommendation.** Introduce a single immutable per-profile capability computation (at profile load/
boot) that yields, per axis and per configuration (Fine/High): `R_eff = min(R_config, R_step, R_mech)`,
`V_eff`, `f_eff`, `A_axis`, `A_step`, `budget_used`, and the limiting factor (RPM / STEP / mechanical),
using the design-spec §5 formulas. All consumers (CAPS, admission, STATE velocity references, panel)
read this single source; the panel never recomputes. The firmware stays the sole mechanical-capability
authority (D01/D07/D31). Consequence: replaces the scattered `motors_effective_manual_dps`,
`motors_microsteps_fits`, `motors_pulse_budget_dps` uses for the *published* capability with a single
derived table; the pulse-budget predicate itself is retained for admission and validation.

### 7.4 Hybrid chopper

**Recommendation.** Add a TMC path to write `TPWMTHRS` (and read back), keep `en_SpreadCycle` not
forced (neutralized against the SPREAD pin as today), and add a third *driver state* concept ("hybrid")
distinct from the current binary `TmcChopMode`. Derive the per-axis threshold from
`hybrid_threshold_rpm` at profile load. If physical validation fails, **High forced to SpreadCycle** is
decided as a design change, not a hidden fallback. Consequence: new TMC register access + validation;
per-axis independent switching; no MRES change at threshold crossing.

### 7.5 PulseGuide under the limiter

**Recommendation.** Ramp only `B` and `M`; preserve `P`'s timed mechanism unchanged (its velocity is
applied stepwise at admission, not ramped). Reject a guide whose transition cannot be physically
guaranteed under the active composition, rather than compensating by extending the pulse.
**Consequence:** the guide's angular area is preserved; the limiter must not smooth `P`; admission of
a guide is unchanged except where the base/manual ramp would already be moving.

### 7.6 Continuous acceleration limiter

**Recommendation.** A minimal per-axis limiter in the coordinator: maintain `current_step_hz` (signed)
and, each control interval, move it toward `target_step_hz` by at most `accel_step_hz_s · dt`, then
re-load the open-ended velocity. A renewal/update **does not reset** `current_step_hz`. STOP/LIMIT/
FAULT/power-loss/authorization-expiry bypass the ramp (safety precedence). No acceleration/cruise/
deceleration state machine. **Consequence:** supersedes the D22 "no continuous ramps" consequence with
an owner-approved limiter; requires a defined control interval and `dt`-anomaly clamp; the generator's
open-ended `gen_hw_load_velocity` is reused (position continuity preserved, no trajectory restart).

### 7.7 Configuration selection and immutability (owner-approved final)

Configuration selection occurs only when starting a new continuous session from REST, governed by the
Fine/High startup policy: Fine starts in Fine if the initial effective velocity fits, else High; High
always starts in High. Once started, the configuration is immutable until the session terminates. A
manual MoveAxis during active tracking belongs to the existing session — no separate configuration,
no temporary High, no restoration after manual movement, and no promotion/demotion. The earlier
"manual session start during tracking selects a separate configuration" and "restoration after manual
movement" notions are removed (obsolete).

### 7.8 Admission — velocity saturation (owner-approved final)

**Owner-approved final behavior.** A valid requested velocity that exceeds the active configuration's
capability is **saturated** to the applicable maximum, preserving direction; the configuration is never
changed to satisfy it. Malformed requests and operations prohibited by independent safety or
operational contracts remain rejected. Requested, limited and executed velocity are distinguished in
telemetry (§9.5). This supersedes the earlier "reject-not-saturate" proposal (removed). A zero velocity
remains cancellation (existing contract).

---

## 8. Affected files and dependencies

### 8.1 Firmware — production (`mount_firmware/main/`)

- `profiles/profiles.h` — replace the MA09 fixed-config fields with the physical parameter set
  (`fine_mres`, `high_mres`, `fine_max_rpm`, `high_max_rpm`, `hybrid_threshold_rpm`, `accel_rpm_s`);
  decide which of `max_slew_dps`/`max_continuous_dps`/`max_manual_dps` survive as independent ceilings.
- `profiles/profile_H300.c`, `profile_bft.c`, `profile_monturita.c` — new parameter values.
- `motors/motors_internal.h`, `motors/motors.h` — replace `continuous_config_t {FINE,DYNAMIC}` with
  `{FINE,HIGH}`; remove `motors_continuous_promote`; add capability table and limiter declarations;
  fix the stale `motors_microsteps_active()` comment (§2.7 observation).
- `motors/motors_motion_task.c` — the bulk of the change: selection policies, remove promotion,
  replace saturation with rejection, High==slew, fine-correction-at-128, coordinator limiter.
- `motors/motors_microsteps.c`, `motors_fixed_config.c` — capability calculation + validation; replace
  `fine_mres == 128` invariant with the new resolution/pulse-budget invariants.
- `motors/motors_effective_manual.c` — re-derive the published manual capability from the new table.
- `tmc/tmc.h`, `tmc/tmc_internal.h`, `tmc/tmc_driver.c`, `tmc/tmc_set_chop_mode.c`, a new
  `tmc_set_hybrid`/`tmc_set_tpwmthrs` path — hybrid chopper + TPWMTHRS.
- `motors/motors_curve.c`, `motors_step_generator.c`, `motors_step_generator_hw.c` — generator support
  for the limiter (re-load open-ended velocity) and any fractional continuity needs; otherwise
  retained unchanged.
- `proto/proto_capabilities.c`, `proto_state.c`, `proto_control.c`, `proto_action.c`,
  `proto_internal.h`, `proto_session.c`, `proto_dispatch.c`, `proto_config.c` — the new capability/
  selection/state surface (§9) if the protocol revision is approved.

### 8.2 Firmware — tests and docs (`mount_firmware/test/`, `docs/`)

- `test/host/*` — migrate/replace MA09-specific tests (see §11); `test/proto_unit/*`, `test/proto/*`
  — wire changes.
- `docs/specifications/MA09_SPECIFICATION.md` — reclassify as historical.
- `docs/specifications/PROTO01_SPECIFICATION.md` + `PROTO01_COMMON.md` — the protocol revision (§9).
- `docs/reference/PROFILE_DIMENSIONING.md` — replace with the Fine/High dimensioning procedure.
- `docs/VALIDATION.md`, `docs/README.md` — navigation/status.

### 8.3 Gateway (`mount_panel/`)

- `internal/mountproto/` — CAPS/STATE decoding of the revised fields; the selection command.
  `capabilities.go` (`parseCaps` `:55-96`, the `MaxManualDps ≤ MaxContinuousDps` bound `:84-91`, field
  indices `:26-42`), `state.go` (`parseState` `:45-72`), `control.go` (TRACKING/MOVE_AXIS/
  MOVE_AXIS_RENEW `:16-27`, `:41-59`, `:98-120`), `cmd.go` (arity map `:65-83`).
- `internal/mount/` — capability consumption and admission: `capabilities.go` (`MoveAxisMax` `:35-41`,
  preset ladder `:6-30`), `move_axis.go` (`:14-37`, `:47-93`), `renewal.go` (`:9-12`, worker
  `:49-130`), `motion_intent.go` (authorization store), `tracking.go` (`:13-60`, `:74-100`),
  `tracking_rates.go` (`:19-31`), `slew.go`, `guide.go`, `move_relative.go`.
- `internal/alpacatelescope/` — `properties.go` (`getAxisRates` `:283-313`), `methods.go`
  (`putMoveAxis` `:171-199`), `capabilities.go` (`getCanMoveAxis` `:117-138`, static Can* `:14-97`),
  `errors.go` (`mountErrorNumber` `:51-75`), `setters.go` (tracking `:12-51`).
- `test/alpaca/`, `test/cdc/` — gateway-side regression (the `[0, 2.0]` AxisRates expectation in
  `test/alpaca/man_test.go:273-307` is a contract to preserve or consciously revise).
- Gateway documentation (`docs/` root, `docs/specifications/PERF01.md` if the shared-state cache
  interacts with the new capability/selection surface).

---

## 9. Proposed protocol and documentation changes

### 9.1 Protocol

The current MOUNT v5 (16-field CAPS, 18-field STATE, no Fine/High) cannot represent the new surface
without changing semantics. Proposed (conceptual names; ids/format unassigned):

- **Per-regime capabilities (read)** — Fine/High availability; effective continuous and finite
  ceilings per axis; acceleration; the limiting factor (RPM/STEP/mechanical) as a diagnostic.
- **Configuration selection (write)** — Fine/High, admitted at REST, unambiguous idempotent result.
- **Coherent state (read)** — confirmed selection, active configuration, target velocity reference,
  instantaneous velocity reference, limiting flags, existing lifecycle fields.
- **Diagnostics (optional read)** — MRES, nominal/effective RPM, STEP Hz, resolution, hybrid
  threshold, observed chopper.

This is an **incompatible semantic change** → a new MOUNT protocol version (proposed **v6**, not
assigned). It requires updating `PROTO01_SPECIFICATION.md`, `PROTO01_COMMON.md` (if any shared rule
changes), the CSV schema/sizes/ids/errors, handshake negotiation, transaction cache and cross-tests,
and a coordinated firmware + gateway migration (no compatibility layer, per D37 style). **No retired
id is reused; no new identifier is assigned without owner approval (§12).**

### 9.2 Alpaca

`AxisRates(axis)` publishes the **stable full supported velocity range**, independent of the selected
startup policy. `CanMoveAxis` reflects availability, not the active regime. The panel distinguishes
global mount capabilities from the lower effective limit of an active Fine session; a `MoveAxis`
request that exceeds that limit is **saturated** by the firmware (surfaced through STATE telemetry),
not silently clamped by the panel and never promoted. A zero rate remains cancellation.

### 9.3 Documentation

- `docs/specifications/MA09_SPECIFICATION.md` → historical record (roadmap/navigation updated).
- New normative Fine/High specification (or the promoted `FINE_HIGH_DESIGN_SPECIFICATION.md`, once
  approved) in `mount_firmware/docs/specifications/`.
- `mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md` §10/§16 — microstepping policy and MA08 external
  tracking must be reconciled with Fine/High.
- `mount_panel/docs/ROADMAP.md` — register the new initiative (new identifier, §9.4), mark MA09
  deprecated.
- `docs/reference/PROFILE_DIMENSIONING.md` — replace with the new physical-parameter dimensioning.

### 9.4 Roadmap / ADR identifiers

Current sequences: ADRs end at **D37** (the next is **D38**); the roadmap's highest MA identifier is
**MA09** (MA08 External Tracking exists, not implemented). No Fine/High identifier exists. **Proposed
(not assigned):** a new ADR **D38** (or D38–D4x if split) recording the Fine/High architecture, and a
new roadmap identifier **MA10** (the next free MA slot) — subject to owner assignment; the
relationship to MA08/AST05 (§15.4) should be resolved at the same time.

### 9.5 Minimal coordinated protocol change proposal (supervisor proposal — §15.3)

A minimal, coordinated protocol revision limited to the Fine/High surface; no unrelated redesign, no
dual compatibility layer (D37 pattern).

**Version.** New MOUNT protocol version (proposed **v6**, unassigned); the `proto` equality handshake
rejects mismatches with `INCOMPATIBLE_PROTOCOL`.

**Affected commands / surfaces.**

| Surface | Change |
|---|---|
| `CAPS` (1) | Extend with per-regime effective capabilities `fine_max_dps`, `high_max_dps` (the centralized `V_eff` per configuration); acceleration `accel_dps2` is already present. Re-derive or deprecate `max_manual_dps`/`max_continuous_dps` against the per-regime table (decided at protocol approval). |
| `STATE` (2) | Add `selected_policy` (Fine/High startup policy) and `active_config` (Fine/High/none); expose requested velocity, limited target velocity and executed (instantaneous) velocity as distinct references, plus limiter status. The 18 existing fields keep their meaning. |
| New `SELECT_CONFIG` (write) | `{0=Fine, 1=High}`; admitted only at REST (`INVALID_STATE` 11 otherwise); idempotent via the existing cache; result `0`/`11`. |
| Diagnostics (optional read) | MRES, nominal/effective RPM, STEP Hz, resolution, hybrid threshold, limiting factor — clearly separated from the functional capability surface. |

**Semantics.** Global capabilities (published, stable) are distinct from the lower effective limit of
an active session. `AxisRates` exposes the stable full range; a MoveAxis update that exceeds the active
session's capability is **saturated** to that limit, never promoted. Telemetry distinguishes requested,
limited and executed velocity.

**Version implications.** Breaking semantic change → coordinated firmware + gateway deployment; the
gateway `parseCaps` consistency bound (`MaxManualDps ≤ MaxContinuousDps`,
`internal/mountproto/capabilities.go:84-91`) and the CAPS field indices must be revised together; no
retired id is reused; the three accessory protocols are unchanged (D37).

---

## 10. Incremental implementation checkpoints

No checkpoint begins before owner approval of the supervisor proposals in §15, assignment of the
identifiers (§9.4), and owner approval of CP1 scope. Proposed sequence (identifiers provisional):

| CP | Deliverable and exit gate | Status |
|---|---|---|
| **CP0** | Design: approve the Fine/High specification, resolve REF02 and protocol surface; assign MA10/D38. | **Closed** |
| **CP1** | Profiles + centralized capabilities; formula/validation tests. | **Closed** |
| **CP2** | Driver configuration (TPWMTHRS hybrid chopper) + finite positioning in High. | **Closed** |
| **CP3** | Continuous motion: startup policy, configuration immutability, velocity saturation, acceleration limiter, preventive braking; remove Dynamic/promotion. | **Closed** |
| **CP4** | MOUNT protocol revision (v6): capabilities, selection, telemetry, idempotency. | **Closed** |
| **CP5** | Comprehensive code cleanup + documentation consistency audit (transitional fields, obsolete interfaces, tests, dimensioning, ADRs, roadmap). | **Closed** |
| **CP6** | Panel, UI and Alpaca integration. | **Closed** |
| **CP7** | Full regression + final validation. | **Closed** |

**CP4 completion.** MOUNT v6 is implemented (firmware `main/proto/`): 16-field CAPS (effective
Fine/High velocity + resolution, derived symmetric acceleration; the MA09 `max_slew_dps`/
`max_continuous_dps`/`decel_dps2`/`max_manual_dps` fields removed), 24-field STATE (`selected_policy`,
`active_config`, `ra/dec_limited_dps`, `ra/dec_exec_dps`), and the `SELECT_CONFIG` (id 18) startup-policy
command. The finite slew and continuous motion use the centralized effective High capability; the active
configuration reports High during finite Slew; no STOPPING state or stopping wire field was introduced.
`PROTO01_SPECIFICATION.md` is the normative v6 contract.

**CP6 integration requirements (final).** `internal/mountproto` — `ProtoVersion=6`, `CmdSelectConfig=18`,
16-field `MountCaps` (drop `MaxSlewDps`/`MaxContinuousDps`/`DecelDps2`/`MaxManualDps`; add
`FineVelocityDps`/`HighVelocityDps`/`FineResolutionArcsec`/`HighResolutionArcsec`), 24-field
`StateResponse` (`SelectedPolicy`/`ActiveConfig`/`RaLimitedDps`/`DecLimitedDps`/`RaExecDps`/
`DecExecDps`), a `SelectConfig` sender, and removal of the `MaxManualDps ≤ MaxContinuousDps`
consistency bound. `internal/mount` — `MoveAxisMax`/`MoveAxisSpeeds` and the slew ETA derive from
`HighVelocityDps`; `status.go` debug uses the executed velocity.

CP5 explicitly includes: removal of deprecated/transitional code and obsolete profile fields/unused
interfaces; architectural-consistency and duplicated-authority review; test-consistency review;
`PROFILE_DIMENSIONING.md`; `docs/reference/TMC.md`; the Fine/High normative specification; protocol
documentation; and the applicable ADRs, architecture documents and roadmap. `docs/reference/TMC.md`
remains a technical chip reference and is not rewritten to match application behaviour.

Each implementation checkpoint carries a defined behavioral contract, exact file scope, preserved
invariants, focused regression coverage, and independent review + owner acceptance (per
`docs/VALIDATION.md` incremental policy: the agent validates focused H300 suites; the owner runs the
complete three-profile regression).

### 10.1 CP1 — foundation checkpoint: profile simplification + centralized capability calculation

**Objective.** Replace the redundant angular velocity/acceleration profile constants with the minimal
physical parameter set (`full_step_deg`, `gear_ratio`, `fine_mres`, `high_mres`, `fine_max_rpm`,
`high_max_rpm`, `hybrid_threshold_rpm`, `accel_rpm_s`) and compute a single centralized, immutable
per-profile capability table; make no change to motion execution yet.

**Authorized scope.** `main/profiles/profiles.h` (add the physical fields), the three `profile_*.c`
(experimental targets), a capability module (new `motors_capabilities.c` or extend
`motors_fixed_config.c`/`motors_effective_manual.c`), and profile/capability validation. The existing
MA09 fixed-config fields remain present and continue to drive execution until CP2/CP3 replace them;
CP1 is behavior-preserving.

**Expected behavior.** At profile load the firmware computes, per axis and per configuration (Fine,
High): `R_eff = min(R_config, R_step, R_mech)`, `V_eff`, `f_eff`, `A_axis`, `A_step`, `budget_used`,
and the limiting factor (RPM / STEP / mechanical). The table is validated (non-finite/zero/negative
inputs rejected; High ≥ Fine in effective capacity; supported MRES; pulse budget respected). The
published capability surface (CAPS) and the motion paths are unchanged in CP1.

**Preserved contracts.** REF02 canonical units and representability; D13–D37; MOUNT v5 wire (CAPS/STATE
unchanged in CP1); HOME exactness; renewable authorization; generator timing; SAFE-*/GEN-*.

**Affected components.** `profiles.h`, `profile_H300.c`, `profile_bft.c`, `profile_monturita.c`,
`motors_fixed_config.c` (validation), `motors_effective_manual.c` (or the new capability module),
`motors_init.c` (call the new validation), `test/host/harness.py` + `host_main.c` (expose the new
fields/table), `test/host/test_profile_contract.py` + `test_fixed_config.py` (+ a new
`test_capabilities.py`).

**Required tests.** Per-profile formula tests (STEP-limited RPM, tie between RPM and STEP, independent
mechanical ceiling, conservative rounding, invalid inputs), the compiled-profile capability/validation
tests, and the derived-table tests.

**Acceptance criteria.** Focused H300 host build + capability/validation/profile-contract tests green;
the owner runs the complete three-profile host regression and the ESP-IDF build. No behavioral change
to motion execution.

**Deliverables.** The profile struct + experimental values, the centralized capability computation and
validation, and the corresponding host tests — reviewed independently and owner-accepted before CP2.

---

## 11. Validation and independent review criteria

- **Formulas** — three profiles; STEP-limited RPM (e.g. Fine at high RPM clamped by budget), ties,
  independent mechanical ceiling, rounding that never exceeds a ceiling, invalid inputs.
- **Selection/lifecycle** — REST Fine/High startup policy, low-velocity High, active-change
  rejection, Monturita equal-MRES case, no promotion, configuration immutability, velocity saturation.
- **Ramp/limiter** — start, update-during-ramp, reversal, deceleration, variable `dt`, two axes,
  frequency never exceeded, regular pulses, no ramp restart on renewal, STOP/expiry/limit bypass.
- **Safety** — STOP during ramp, authorization expiry, limits with braking distance, disconnect,
  FAULT, power loss, failed reconfiguration.
- **Guide** — `P` area/duration preserved, `B+P`, manual/guide mutual exclusion, cancellation,
  simultaneous axes, no config change by guiding.
- **Positioning** — short/long, destination not representable in High/Fine, REF02/HOME exactness,
  SLEW_AND_TRACK transition, no tracking after failure.
- **Driver** — TPWMTHRS, forced-Spread fallback, UART read/write, MRES constant, both directions,
  threshold crossing.
- **Protocol** — handshake, versions, fields, max frame, duplicates, idempotency, snapshot coherence,
  boot/reconnect.
- **Alpaca** — AxisRates stable full range per axis, stale request after selection change, InvalidValue,
  cancellation, NINA/other clients with cache.
- **UI** — real vs requested regime, limiting factor, refresh after reboot, no duplicated formulas.

### 11.1 Existing host-test disposition (`test/host/`)

Concrete mapping of the current on-disk host tests (Class A = MA09-specific → superseded; Class C =
contract-preserving with MA09 fixture/symbol coupling → adapt; Class B = contract-preserving, keep):

| File | Class | Disposition |
|---|---|---|
| `test_promotion.py` | A | Entire file — MA09 CP4 Fine→Dynamic promotion, guide-blocked promotion, saturated-manual preservation. Superseded; the durable position/authorization/limit invariants it exercises must be re-asserted through the Fine/High transition tests, not lost. |
| `test_saturation.py` | C | MA09 CP3 `manual_saturate`, saturation-to-zero, re-saturation — retained and generalized to the Fine/High ceiling (saturation is the approved behavior). |
| `test_config_selection.py` | A | Entire file — MA09 CP2 automatic Fine/Dynamic selection + promotion. Superseded by explicit Fine/High selection. |
| `test_fixed_config.py` | C | `FixedConfigValidationTests` (A — including `fine_mres == 128`) → rewrite for Fine/High invariants; `FixedConfigInitGuardTests` (B) → preserve. |
| `test_fixed_slew.py` | C | First 4 tests (A — fixed Slew MRES + permanent SpreadCycle) → rewrite for High hybrid chopper; tests 61–99 (B — Fine final correction / exact HOME) → keep exactness. |
| `test_effective_manual.py` | C | Static capability contract (B) + `dynamic_mres` derivation (A) → re-derive from the Fine/High capability table. |
| `test_pulse_guide_fine.py` | C | Guide admission/displacement/duration (B) + `FINE_CEILING_DPS=0.26`/`CONFIG_FINE` fixtures (A) → update fixtures. |
| `test_home_exact.py` | C | HOME exactness/SET_HOME/uncertainty (B) + two `chop_mode()==1` fixed-Slew assertions (A, `:85`, `:98`) → update chopper expectation. |
| `test_move_axis_guide_interaction.py` | C | MoveAxis↔PulseGuide exclusion (B) + two D-MA09-01 saturation tests (`:108-137`, A) → replace with rejection assertions. |
| `test_tracking_start.py` | C | Unified TRACKING lifecycle (B) + `dynamic_mres`/saturation cases (`:58`, `:156-166`, A) → adapt. |
| `test_tracking_resolution.py` | C | Fine/Dynamic selection tests (`:38-68`, A) + guide-stability (B) → adapt selection to explicit Fine/High. |
| `test_profile_contract.py` | C | Scale/polarity/speeds/limits (B) + `test_fixed_configurations_match_declared` (`:78-88`, A) → replace MA09 fixed-config literals. |
| `test_fine_positioning.py` | C | REF02 definitive destination/fine correction/HOME/D18 (B) + `host.slew_mres()` fixtures (`:167`,`:204`,`:254`) → rename to High MRES; the literal-128 assertion (`:195`) is subject to the §6.1 decision. |
| `test_slew_completion.py` | C | Destination quantization/completion (B) + `slew_mres` double-rounding fixture (`:212`) → replace with High MRES. |
| `test_slew_and_track.py` | C | Composite contract (B) + `slew_mres`/`dynamic_mres` transition fixture (`:209-210`) → replace with High / selected continuous regime. |
| `test_unified_tracking.py` | C | B/M/P composition + D22 atomic rejection (B) + Dynamic-targeted session fixture (`_begin` via `host_continuous_begin_dynamic`, `:48`) → re-establish via explicit selection. |
| `test_move_axis_authorization.py` | B | Renewable-authorization contract; only fixture uses `host_continuous_begin_dynamic` (`:318`, `:457`) → new session entry point. |
| `test_fw07_guide_mres.py` | B | Guide reuses session MRES; only `host_continuous_config()==0` fixture → adapt naming. |
| `test_control_operations.py`, `test_curve_math.py`, `test_emission_delay.py`, `test_finite_positioning.py`, `test_profile_validate.py`, `test_stop_barrier.py`, `test_step_generator.py`, `test_peak_selection.py` | B | Preserve unchanged (trajectory/generator/STOP/limits/authorization/state-machine contracts). |

**Note.** `test_microsteps_select.py` and `test_move_axis_setpoint.py` are **absent from disk** (only
stale `.pyc` remain in `test/host/__pycache__/`), and `test/README.md` is stale (lists
`test_move_axis_setpoint.py` and omits most MA09-era files) — both are documentation/hygiene defects
to fix during implementation.

Contracts preserved (HOME exactness, REF02 representability, D13–D37, authorization, STOP/limits/
faults, SAFE-*/GEN-*, PROTO01_COMMON) keep their existing tests; MA09-specific tests (promotion,
saturation, `slew_mres`/`dynamic_mres` selection, `manual_saturate`) are migrated or removed with a
trace to the replacement contract, never deleted to hide a regression. The complete three-profile
regression and physical validation are owner steps.

---

## 12. Current authorization status

- **CP0 closed.** The owner approved the six supervisor proposals (§15), assigned **MA10** and **D38**
  (§9.4), and authorized CP1.
- **Authorized (CP1):** introduce the MA10 physical profile parameters and the centralized capability
  calculation; focused host validation; documentation (roadmap, ADR, specification, planning).
- **Not authorized:** CP2+; hybrid TMC/TPWMTHRS; new MRES transitions; removal of MA09 motion paths;
  manual session selection behavior; continuous acceleration limiting; braking-distance enforcement;
  new protocol commands/fields or a protocol version change; panel/UI/Alpaca changes; Git/flash/
  hardware operations; the full regression campaign (owner step).
- **Status:** final design consolidation (documentation-only) applied; the normative model (startup
  policy selector, configuration immutability, velocity saturation) is fixed in
  `FINE_HIGH_DESIGN_SPECIFICATION.md`. CP1 code is unaffected. CP2 is not begun.

---

## 13. Inconsistencies identified (design proposal vs owner decisions vs normative contracts)

Items 1 (REF02), 3 (AxisRates) and 4 (manual MoveAxis selection) are **resolved** by the CP0-
consolidation owner decisions (§3.1); item 5 (reject vs saturate) is carried as supervisor proposal
§15.1. The remaining items are pre-existing defects/hygiene to fix during implementation.

1. **REF02 vs Fine MRES 32** — the supplied profile table (`fine_mres` 32/32/128) contradicts the
   normative `fine_mres == MOTORS_MAX_MICROSTEPS` invariant (`motors_fixed_config.c:42-44`) and the
   exact-HOME/final-representability contract. The design spec acknowledges it ("Bloqueante REF02");
   it is not resolved by the owner decisions. **(Blocking.)**
2. **"Exactly two configurations" vs a 128 final-correction MRES** — the design spec's own resolution
   (§12) implies three physical MRES values; the owner decision says "exactly two mechanical
   configurations." The distinction between *user-selectable configurations* and an *internal
   final-correction resolution* must be made explicit by the owner.
3. **Alpaca AxisRates** — the design spec §14 still says "régimen continuo confirmado"; the owner
   decision supersedes it with a **stable full range**. The design spec text is stale on this point.
4. **Manual MoveAxis selection** — the design spec §8 "MOVE_AXIS desde REST → Inicia directamente en
   régimen seleccionado" (explicit) contradicts the owner decision that manual MoveAxis **auto-selects**
   by initial velocity. The owner decision governs.
5. **Reject vs saturate** — the design spec §9 proposes "rechazar … no saturar" (consistent with the
   owner decision); this supersedes the MA09 D-MA09-01/D-MA09-02 saturation contract. The supersession
   is a deliberate contract change requiring the owner's explicit confirmation (the owner decision in
   the mandate confirms it).
6. **D22 "no continuous ramps"** — the owner-approved continuous limiter supersedes this ADR
   consequence; the ADR should be updated (D22's core four-combination admission remains).
7. **Uncommitted `profile_monturita.c` `slew_mres` 16 → 128** — a working-tree change not part of an
   approved checkpoint; flagged for confirmation.
8. **Stale comment** — `motors_microsteps_active()` (`motors.h:150-154`) documents protocol exposure
   that does not exist (D32); a documentation/comment defect, not a wire defect.
9. **`max_manual_dps ≤ max_continuous_dps` gateway bound** (`mountproto/capabilities.go:84-91`) — if
   `max_continuous_dps` is replaced by a High-derived capacity, this bound must be re-verified or
   removed, or the gateway could reject a valid CAPS.
10. **Gateway audit-log omission** — `marshalCaps` (`internal/mountproto/audit.go:106-139`) omits
    `MaxManualDps` from the JSON even though the struct field exists — a minor pre-existing gap to fix
    when the capability surface changes.
11. **Gateway error-comment drift** — `internal/alpacatelescope/errors.go:13` cites
    `ErrNotConnected` as `1027` while the constant is `1031` (`internal/alpaca/constants.go:8`).
12. **Stale test references** — `test/host/__pycache__/` retains `.pyc` for removed
    `test_microsteps_select.py` / `test_move_axis_setpoint.py`, and `test/README.md` no longer
    matches the on-disk host suite (§11.1).

---

## 14. Concluding report (findings and decisions requiring owner approval)

**Findings.** MA09 (Fine/Dynamic/Slew with promotion and manual saturation) is fully implemented and
owner-confirmed. The central contract conflict — raising Fine speed to `fine_max_rpm = 80` forces
`fine_mres` down to 32, which would break REF02 destination/HOME representability — is **resolved** by
the owner's decision to retain the 128-microstep internal final correction while keeping exactly two
selectable continuous configurations (§3.1). The hardware-controlled hybrid chopper is not implemented
(no TPWMTHRS path) and is new driver work. The continuous acceleration limiter is new and must not
perturb PulseGuide timing or safety precedence. The protocol and Alpaca surface must change (proposed
MOUNT v6) to expose per-regime capabilities, a selection command, and a stable full AxisRates range.

**Decision status:**

- **Approved (owner, CP2):** the two-configuration architecture (Fine/High); finite positioning uses
  High throughout with no separate final correction resolution (superseding the earlier 128-correction
  decision); the startup-policy selector with strict configuration immutability; velocity saturation;
  the centralized capability calculation; the stable full Alpaca AxisRates range; the supervisor
  proposals (§15); **MA10** and **D38** (§9.4); the experimental profile targets; Monturita High at 128
  (§16.6).

CP0 is closed and the final design consolidation (documentation-only) is applied. CP1 (profile
parameters + centralized capability calculation) is implemented and focused-validated. The obsolete
proposals (temporary High during Fine tracking, restoration after manual movement, reject-not-saturate,
independent manual-session selection, promotion) are removed. CP2 is not begun.

---

## 15. Supervisor proposals (approved by owner at CP0 closure)

The proposals below were approved by the owner at CP0 closure (see §12); each records the contract
implication that required owner sign-off. §15.1 was subsequently **superseded** by the owner's final
decision to adopt velocity saturation (see §7.8), and is retained here only as a traceability note.

### 15.1 Velocity saturation (owner-approved final — supersedes the earlier reject proposal)

The owner approved **velocity saturation** as the desired product behavior: a valid requested velocity
exceeding the active configuration's capability is limited to the applicable maximum, preserving
direction. This **supersedes** the earlier "reject-not-saturate" proposal (removed). Malformed and
independently-prohibited requests remain rejected. Zero-velocity cancellation semantics are preserved.
`manual_saturate` (`motors_motion_task.c:343-362`) is retained and generalized to the Fine/High ceiling.

### 15.2 Hardware hybrid chopper without an automatic runtime fallback

`TPWMTHRS > 0` with `en_SpreadCycle` not forced; no silent SpreadCycle fallback. A failed TPWMTHRS
write follows the existing "latch a hardware fault, no hidden fallback" behavior (as
`motors_microsteps_apply` / `motors_chop_apply` already do). Permanent forced SpreadCycle is considered
only if physical validation demonstrates a need. **Genuine unresolved contract issue:** none new — this
extends the existing no-hidden-fallback fault behavior to the new hybrid mode; the permanent-SpreadCycle
alternative is a deferred design decision conditioned on physical evidence.

### 15.3 Coordinate the protocol revision across both repositories

Minimal revision (§9.5), no unrelated redesign, no dual compatibility. **Genuine unresolved contract
issue:** the concrete catalog/ids/version (proposed v6) is unassigned, and the gateway
`MaxManualDps ≤ MaxContinuousDps` consistency bound (`internal/mountproto/capabilities.go:84-91`) must
be re-defined against the new per-regime fields — both require owner sign-off at protocol approval.

### 15.4 Absorb MA08 mechanical continuous-motion responsibilities

Fold MA08's overlapping mechanical continuous-motion mechanism (fast continuous tracking, session-fixed
MRES/chopper, controlled deceleration, anticipatory braking) into Fine/High, while preserving AST05's
astronomical responsibilities (ephemerides, trajectory planning) in the gateway. **Genuine unresolved
contract issue:** MA08 is a registered roadmap initiative (documented, not implemented); absorbing it
means re-scoping or retiring the MA08 roadmap entry — a roadmap change requiring owner approval. The
mechanical-in-firmware vs astronomical-in-gateway split must be recorded.

### 15.5 Preserve the PulseGuide displacement/timing contract

Do not indiscriminately apply the continuous acceleration limiter to timed guide corrections; ramp
`B`/`M` only and preserve `P`'s timed mechanism and angular area. **Genuine unresolved contract
issue:** none new — this is a constraint on the limiter, consistent with D19/FUNC-003; a guide whose
transition cannot be physically guaranteed under the active composition is rejected rather than
compensated.

### 15.6 Operational limits vs ordinary braking distance

Continuous motion must respect operational limits when ordinary deceleration `v²/(2a)` needs a nonzero
braking distance; STOP/LIMIT/FAULT remain hard bypasses. **Genuine unresolved contract issue:**
admission/planning must not reach a state from which ordinary deceleration cannot stop within the
remaining limit margin — an admission constraint to be specified precisely (already sketched in the
design spec §10.1), not a new safety policy.

---

## 16. Additional planning checks (resolved)

### 16.1 Second axis joining an active session

A MoveAxis on the other axis during an active session preserves the session's configuration (no
reselect, no promote). Both axes share the one session configuration; the second axis's velocity is
saturated to the session ceiling when necessary. A both-axes update is applied coherently (D22).

### 16.2 Configuration selection and immutability

Configuration selection occurs only when starting a new continuous session from REST, by the Fine/High
startup policy. Once started, the configuration is immutable until the session terminates. Tracking
velocity updates, manual MoveAxis requests/updates, direction reversals, a second axis joining,
authorization renewals, PulseGuide corrections and selector changes never change the configuration. A
manual MoveAxis during active tracking belongs to the existing session (no separate configuration, no
temporary High, no restoration). If a session starts in High it stays in High even when the velocity
becomes Fine-compatible. Zero velocity on one axis does not by itself terminate the session.

### 16.3 Authorization renewal and expiration

Unchanged (D24/D30): 250 ms validity / 100 ms renewal, per-axis, expiry removes the manual component
only; the limiter and configuration selection never extend or restart deadlines. Expiration of the last
manual component follows the existing session-termination semantics (no configuration restoration).

### 16.4 Normal stopping vs protective/emergency stopping

Ordinary stop (TRACKING_STOP, manual release, ordinary deceleration to a new setpoint) applies the
limiter within the braking-distance margin. STOP, LIMIT, FAULT, power loss and authorization expiry are
protective/emergency and bypass the ramp (safety precedence, D18/D25/SAFE-*).

### 16.5 No configuration restoration after manual movement

There is no previous-configuration restoration after manual movement: manual movement within an active
session never changes the configuration, so there is nothing to restore. A session cancelled by
STOP/LIMIT/FAULT is never auto-resumed (D25); the next session from REST selects its configuration
afresh by the startup policy.

### 16.6 Uncommitted Monturita profile change

`profile_monturita.c` `slew_mres` 16→128 is a pre-existing working-tree change. It is neither reverted,
overwritten nor silently incorporated. The `slew_mres` field is superseded by `high_mres` in the
Fine/High profile rework, so the change becomes moot; the owner decides whether to discard it or fold
its intent (finest Monturita positioning resolution) into the new Monturita `high_mres`.
