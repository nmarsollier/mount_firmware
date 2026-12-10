# ASTRO01.7.7 — CLEAN-CP0 — Obsolete code inventory and cleanup plan

**Status:** ASTRO01.7.7 **closed**. CLEAN-CP0 through **CLEAN-CP5.3** are owner-accepted (audit
K.3.153–K.3.164): the residual audit (CP5, K.3.161), repository hygiene + logical Alpaca identity + mechanical/CAPS
analysis (CP5.1, K.3.162) and mechanical capability authority + MOUNT v5 (CP5.3, K.3.163). Both repositories are
owner-committed after successful software validation; the consolidated baseline is the ASTRO01.8 input. The active
checkpoint is now **ASTRO01.8** (equivalence, safety and regression validation); ASTRO01.9 remains.

**Date:** 2026-12-10.
**Repositories:** `mount_firmware` (firmware C) and `mount_panel` (Go gateway).

---

## 0. Baseline and authority

The committed baseline is the functionally validated MOUNT v4 firmware and gateway
(the accepted reference for ASTRO01.8). The owner has accepted firmware Host,
PROTO and standard CDC validation; Go CDC validation across all three profiles;
Alpaca integration across all three profiles; Wails functional validation; the
K.3.151 PERF01 acquisition/publication correction; and the K.3.152 relative
mechanical slew tracking preservation.

The normative decisions that authorize the removal of the firmware's astronomical
code are already **Accepted** and **Implemented (Go)** in the ADR register:

- **D07** — the gateway owns operation intent; the firmware owns execution.
- **D08** — the firmware's astronomical UTC/site is removed after migration.
- **D34** — configuration ownership (guide rates) migrates to the gateway.
- **AST-000** — astronomical calculations migrate one at a time; regression
  coverage follows the owning component (already re-homed to Go in ASTRO01.6).
- **D32** — STATE exposes no astronomical coordinates; **D31** — CAPS is minimal
  mechanical; **D14/D29** — v4 tracking is signed base velocities, not a mode.

K.3.141 records that "the astronomical C is deliberately retained (AST-000 →
ASTRO01.7.7)". This document is the inventory and plan for removing it.

**Verification method.** Every "no production caller" claim below was established
by whole-tree grep plus full reads of the consumers (`main/proto/*`, `main/runtime/*`,
`main/motors/*`, and the gateway packages), not by assumption. The two non-production
repositories were inspected read-only; `go build ./...` and `go vet ./...` pass on
the current gateway tree.

---

# Part 1 — Firmware C inventory

## 1.1 Summary classification

| Class | Scope |
|---|---|
| **Confirmed removable** | `main/mount/` (whole module), `main/geometry/` (whole module), `main/motion/slew_ramp.{c,h}`, `main/proto/proto_query.c` (already unbuilt), and the legacy `TrackingMode`-based + motion-wrapper layer in `main/motors/`. |
| **Partially removable** | `main/motors/motors_guide_rate.c` (write path dead; read path entangled with live MRES selection). |
| **Required** | The live v4 motors core, `motion/axis_units.{c,h}`, `utils/number_utils.c`, all of `main/proto/` except `proto_query.c`, `tmc/`, `led/`, `buzzer/`, `usb_cdc/`, and the profile metadata `geometry` + `ra_reference_offset_deg`. |
| **Unresolved** | The guide-rate read/MRES entanglement (FW-07); the `max_expected_dps` audit column (GW-02). |

---

## FW-01 — `main/mount/` astronomical orchestration module (whole module)

- **Repo:** `mount_firmware`. **Files:** all 22 files under `main/mount/` (20 `.c`
  + `mount.h`, `mount_internal.h`).
- **Symbols:** `mount_slew_to_coordinates`, `mount_destination_side_of_pier`,
  `mount_get_lst`, `mount_pulse_guide` (`GuideDirection` → sign translation),
  `mount_set_system_time` / `mount_time_string_is_valid` / `mount_time_is_valid`,
  `mount_get_visible_status`, `mount_settings_update` / `mount_settings_load` /
  `mount_settings_save` (site NVS), `mount_coordinate_tools` (`equatorial_to_axis`,
  `axis_to_equatorial`), `mount_move_axis_ra` / `mount_move_axis_dec`,
  `mount_set_move_axis_speed` / `mount_set_move_axis_rate`, `mount_set_tracking`,
  `mount_home` / `mount_park` / `mount_stop` / `mount_unpark` / `mount_limits_set`,
  `mount_init`, `mount_unix_now`, `mount_result_ok` / `mount_result_error` /
  `motors_result_code_error_result`, `mount_guide_rate_is_valid` /
  `mount_set_guide_rates` / `mount_get_guide_rates`. **Types/state:** `MountSettings`,
  `MountResult`, `GuideDirection`, `VisibleStatusData`, `mount_internal_state`,
  `mount_time_valid`.
- **Original responsibility:** astronomical coordinate transformation, sidereal
  time and UTC, GOTO planning, destination side-of-pier, observer site
  (latitude/longitude/elevation), astronomical status, tracking-rate selection,
  guiding-direction translation, and the mount-level orchestration wrappers over the
  motors layer.
- **Current responsibility owner:** the Go gateway — `internal/mount/geometry.go`
  (German/fork transforms + GOTO planning), `astronomy.go` (time/LST/alt-az),
  `tracking_rates.go`, `guide_direction.go`, `site.go`, `time.go` (UTC), `slew.go`
  (GOTO → `SLEW_TO`/`SLEW_AND_TRACK`), `move_axis.go`/`move_relative.go`, `park.go`.
- **Remaining production consumers:** none. The only external reference is
  `mount_init()` at `main/runtime/runtime_setup.c:57`, which itself only calls
  `mount_settings_load()` (site NVS) — and nothing in the firmware reads
  `mount_internal_state` except this dead module. The v4 protocol handlers
  (`proto_action.c`, `proto_control.c`, `proto_config.c`, `proto_state.c`,
  `proto_capabilities.c`) call `motors_*` directly, never `mount_*`.
- **Test-only consumers:** `test/host/host_main.c` (`mount_internal_state`,
  `host_mount_guide`, `host_mount_tracking`, `host_get/set_guide_rate`),
  `test/host/mount_stubs.c` (`host_guide`, `host_slew`, `host_slew_side`,
  `host_destination_side_of_pier`), `test/proto_unit/stubs.c` (11 astronomical
  link-stubs), and the self-compiling `test_fork.py` / `test_fork_mount_bft.py`.
- **Build dependencies:** `main/CMakeLists.txt` SRCS block (lines 78–97);
  `runtime_setup.c` `#include "mount.h"` + `mount_init()`; `proto_internal.h:7`
  `#include "mount.h"` (vestigial — proto uses nothing from it).
- **Proposed:** **confirmed removable** — delete the whole module and every consumer
  listed above; drop `mount_init()` from `runtime_setup.c` and the vestigial include
  from `proto_internal.h`. Do **not** erase the NVS `"mount"` namespace and do **not**
  add migration logic for the historical site settings (they are simply no longer
  read).
- **Evidence:** whole-tree grep shows every `mount_*` symbol has zero callers outside
  `main/mount/`; `proto_query.c` (the only historical wire consumer of
  `mount_destination_side_of_pier`) is already unbuilt.
- **Affected business rules / coverage:** D07, D08, D34, AST-000. The astronomical
  behaviour is covered by the owner-validated Go suites (`geometry_test.go`,
  `geometry_plan_test.go`, `tracking_guide_test.go`, `horizontal_test.go`) and the
  migrated Alpaca integration tests.
- **Risk / validation:** recompile the three profiles; re-link the host harness
  (see FW-11); CDC is wire-level and unaffected. Final equivalence is validated in
  ASTRO01.8, not here.
- **Checkpoint:** CLEAN-CP1.

---

## FW-02 — `main/geometry/` astronomical geometry module (whole module)

- **Repo/files:** `mount_firmware` — `geometry_common.c` (Julian date / GMST / LST),
  `geometry_german.c`, `geometry_fork.c`, `mount_geometry.h`.
- **Symbols:** `geometry_gmst_hours`, `geometry_lst`, `geometry_axis_to_equatorial`,
  `geometry_equatorial_to_axis`, `geometry_plan_goto`, and the `EquatorialCoordinates`,
  `AxisCoordinates`, `PierSideRequirement`, `GeometryLimits`, `GeometryContext`,
  `GotoPlan`, `GEOMETRY_SIDEREAL_DPS` declarations.
- **Original responsibility:** equatorial ↔ mechanical-axis conversion, hour-angle
  / LST, German pier-side policy and meridian flip, fork minimum-travel solution,
  GOTO arrival compensation.
- **Current owner:** Go `internal/mount/geometry.go` (owner-validated in ASTRO01.6).
- **Remaining production consumers:** none — the only callers are the dead
  `main/mount/` functions (FW-01). `geometry_fork.c`/`geometry_german.c` depend on
  `motion/axis_units` and `motion/slew_ramp`, which are shared with live motors code.
- **Test-only consumers:** `test_fork.py`, `test_fork_bft.py`,
  `test_fork_mount_bft.py`, `fork_driver.c`, `mount_stubs.c` (all astronomical).
- **Build dependencies:** `main/CMakeLists.txt:106` (`geometry_common.c`) and
  `:107` (`${MOUNT_GEOMETRY_SRC}`); the top-level `CMakeLists.txt:16-21`
  `MOUNT_GEOMETRY_SRC` selection (fork for `bft`, German otherwise).
- **Proposed:** **confirmed removable** — delete the module and the top-level
  `MOUNT_GEOMETRY_SRC` selection.
- **Evidence:** `geometry_*` symbols are referenced only from `main/mount/*` (dead).
- **Affected rules / coverage:** D07, DOM-001…DOM-004 (now Go-owned), J.5/J.6.
  Replacement: Go `geometry_test.go` etc.
- **Risk / validation:** three-profile rebuild; the fork geometry is no longer
  compiled by firmware, but is re-derived from CAPS by the gateway.
- **Checkpoint:** CLEAN-CP1.

---

## FW-03 — `main/motion/slew_ramp.{c,h}`

- **Repo/files:** `mount_firmware` — `main/motion/slew_ramp.c`, `slew_ramp.h`.
- **Symbol:** `slew_ramp_duration`.
- **Original responsibility:** closed-form finite-slew duration estimate, used by
  the geometry GOTO planners to compensate for sky motion during the slew.
- **Current owner:** Go `internal/mount/geometry.go` `slewDuration` /
  `SlewPlan` (ported in ASTRO01.6 increment 2).
- **Consumers:** only `geometry_german.c:204-205` and `geometry_fork.c:200-201`
  (dead). It includes `motors_curve.h` and calls `curve_plan_finite`, but
  `motors_curve` itself is live (used by `motors_motion_task.c:139` and the step
  generator) and is **retained**.
- **Proposed:** **confirmed removable** — delete `slew_ramp.{c,h}`; keep
  `motors_curve`.
- **Checkpoint:** CLEAN-CP1.

---

## FW-04 — `main/proto/proto_query.c`

- **Repo/files:** `mount_firmware` — `main/proto/proto_query.c`.
- **Status:** already **unbuilt** (its header comment states it was removed in
  MOUNT v3 and is retained only for history; it is absent from
  `main/CMakeLists.txt` `PROTO_CDC_SRCS`). `QUERY_SIDE` / DestinationSideOfPier is
  now computed by the gateway (D07/J.5).
- **Proposed:** **confirmed removable** — delete the file in CLEAN-CP1 (or fold
  into the residual documentation cleanup, CLEAN-CP5); it has no build impact.
- **Checkpoint:** CLEAN-CP1 (removal) / CLEAN-CP5 (any documentation residue).

---

## FW-05 — Legacy `TrackingMode` machinery in `main/motors/`

- **Repo/files:** `mount_firmware` — `motors_start_tracking.c`,
  `motors_get_tracking_speed.c`, and the legacy paths in `motors_motion_task.c`
  (`motors_motion_tracking` :1553, `tracking_begin` :866, `tracking_publish` :872),
  `motors_admission.c` (`motors_tracking_restore` :118, `motors_resume_tracking` :24),
  `motors_move_axis_speed.c` (`motors_saved_tracking` :17), `motors_stop.c`
  (`motors_manual_finish` :109), plus `TrackingMode` (`motors.h:38-47`) and
  `TRACKING_SPEED_SIDEREAL/SOLAR/LUNAR_DPS` (`motors.h:56-58`).
- **Original responsibility:** mode-based sidereal/lunar/solar tracking rate
  selection.
- **Current owner:** the gateway sends signed base velocities (`TRACKING` id 6,
  D16/D29); the firmware `motors_tracking_start(ra_dps, dec_dps, id)` never applies
  a `TrackingMode`. Source-verified: the live v4 path
  (`motors_continuous_start`/`motors_continuous_set_base`) writes
  `motors_state.tracking = TRACKING_NONE`; no live path assigns a non-NONE mode.
- **Consumers:** only the dead `mount_set_tracking` → `motors_start_tracking` →
  `motors_motion_tracking` chain. `motors_get_tracking_speed` is read only from the
  dead `tracking_publish` and the dead `motors_guide_rates_fit` write path.
- **Proposed:** **confirmed removable** — delete `motors_start_tracking.c`,
  `motors_get_tracking_speed.c`, the `TrackingMode` enum, and the three
  `TRACKING_SPEED_*_DPS` constants (see FW-07 for the one caveat), and excise the
  legacy `tracking_begin`/`tracking_publish`/`motors_motion_tracking`/
  `motors_tracking_restore`/`motors_resume_tracking`/`motors_saved_tracking` state
  and branches.
- **Evidence:** Agent call-graph trace — no live caller for any of these symbols;
  v4 `motors_slew_and_track`/`motors_tracking_start` use signed velocities.
- **Affected rules / coverage:** D15/D16/D29 (v4 continuous model supersedes the
  mode model). Host tests `test_tracking_resolution.py`,
  `test_slew_and_track.py`, `test_fine_positioning.py`, `test_slew_admission.py`,
  `test_mount_guard.py` use the `host_mount_tracking` wrapper and are re-pointed to
  the v4 `host_tracking_start` (FW-11).
- **Risk / validation:** mechanical (not astronomical) — must not disturb the v4
  continuous tracking; the MRES-selection contract (MRES-001/002/003) is preserved.
- **Checkpoint:** CLEAN-CP1 (second phase).

---

## FW-06 — Legacy mount-level motion wrappers in `main/motors/`

- **Repo/files:** `mount_firmware` — `motors_slew_to_angle.c`, `motors_slew_axis.c`,
  `motors_move_axis_speed.c`, `motors_home.c`, and the legacy internal paths
  `motors_motion_slew` (`motors_motion_task.c:1147`), `motors_motion_move_axis`
  (`:1645`), `motors_motion_move_axis_rate` (`:1669`), `move_axis_apply` (`:1595`),
  and the manual-session helpers (`motors_manual_setpoint_under_lock`,
  `motors_manual_invalidate_locked`, `motors_manual_finish`).
- **Symbols:** `motors_slew_to_angle`, `motors_slew_axis_ra/dec`,
  `motors_set_move_axis_speed`, `motors_set_move_axis_rate`, `motors_move_axis_stop`,
  `motors_home`.
- **Original responsibility:** the v2/v3 relative/absolute slew and continuous
  MoveAxis surface, all superseded by the v4 `motors_slew_to` /
  `motors_slew_and_track` / `motors_move_axis_authorize` / `motors_move_axis_renew`.
- **Consumers:** only the dead `mount_*` wrappers (FW-01). `motors_home` is also
  called by the host harness (`test/host/host_main.c:673`).
- **Proposed:** **confirmed removable** — delete the four files and the listed
  legacy internal paths; keep `slew_body` (`:948`), which is live.
- **Evidence:** caller grep — every symbol's only production caller is a dead
  `mount_*` function.
- **Affected rules / coverage:** D14 (absolute positioning only), D24/D30 (v4
  renewable authorization supersedes the manual-session model). Host tests
  `test_home_exact.py`, `test_move_axis_*` exercise the v4 entry points, not these
  wrappers (except the `motors_home` host binding, reconciled in FW-11).
- **Checkpoint:** CLEAN-CP1 (second phase).

---

## FW-07 — Motors guide-rate storage (`motors_guide_rate.c`) — partially removable

- **Repo/files:** `mount_firmware` — `main/motors/motors_guide_rate.c`.
- **Symbols:** `s_guide_rate_ra` / `s_guide_rate_dec` (frozen at `0.5 ×
  TRACKING_SPEED_SIDEREAL_DPS`), `motors_get_guide_rates`, `motors_set_guide_rates`,
  `motors_guide_rates_fit`, `MotorsGuideRates` (`motors.h:326-349`).
- **Original responsibility:** per-axis guide-rate configuration (guide speed in
  deg/s) and its resolution-dimensioning reservation.
- **Current owner:** the gateway computes the signed guide velocity
  (`guideDirectionCorrection` × configured rate) and sends it in the v4
  `PULSE_GUIDE` (`axis, velocity, duration`), D34.
- **Consumers:**
  - `motors_set_guide_rates` / `motors_guide_rates_fit` — **no live caller**
    (only the dead `mount_set_guide_rates`). The storage is therefore never written
    from v4.
  - `motors_get_guide_rates` — read at `motors_motion_task.c:1783` inside the
    **live** `motors_motion_guide` (`:1727`, reached by `proto_handle_pulse_guide` →
    `motors_pulse_guide_start`), but only in the `!running && !other.running` branch,
    and always the frozen defaults.
- **Proposed:** **partially removable** — delete `motors_set_guide_rates` /
  `motors_guide_rates_fit` and the write side. The read side is entangled with the
  guide MRES selection in `motors_motion_guide`; it should be re-expressed against
  the incoming signed velocity rather than the frozen stored default. This is the
  one point where removal requires a small mechanical refactor, not a pure delete.
- **Resolved in CLEAN-CP1.2 (the earlier timed_dps proposal is superseded).** The
  guide MRES is not re-derived from either the frozen guide seed nor the incoming
  `timed_dps`: `motors_motion_guide` reuses the active continuous-session MRES
  (dimensioned once from `mount_profile.continuous_mres_dps`), preserving
  MRES-002/003.
- **Checkpoint:** CLEAN-CP1 (decision point).

---

## FW-08 — Unused motors helpers

- **Repo/files:** `mount_firmware` — `motors_get_move_axis_speed.c`,
  `motors_tools.c` (`motors_tracking_to_string` :35, `motors_tracking_from_string`
  :51), `motors.h` (`MOTORS_MOVE_AXIS_SPEED_COUNT` :84, `MOVE_AXIS_SPEED_MULT`
  local to `motors_get_move_axis_speed.c:13`).
- **Consumers:** none in production; the v4 CAPABILITIES response does not emit
  `move_axis_speeds_dps`, and proto uses its own wire mappings. `motors_get_move_axis_speed`
  is referenced only by a stub in `test/proto_unit/stubs.c:65`.
- **Proposed:** **confirmed removable** — delete `motors_get_move_axis_speed.c` and
  the two string helpers, and drop `MOTORS_MOVE_AXIS_SPEED_COUNT` / `MOVE_AXIS_SPEED_MULT`.
- **Checkpoint:** CLEAN-CP1.

---

## FW-09 — Build-manifest and wiring changes (firmware)

- **Repo/files:** `mount_firmware` — `main/CMakeLists.txt`, top-level
  `CMakeLists.txt`, `main/runtime/runtime_setup.c`, `main/proto/proto_internal.h`.
- **Proposed changes (CLEAN-CP1):**
  - `main/CMakeLists.txt`: remove the `mount/*.c` block, `geometry_common.c`,
    `${MOUNT_GEOMETRY_SRC}`, `motion/slew_ramp.c`, and the legacy motors files
    (`motors_start_tracking.c`, `motors_get_tracking_speed.c`,
    `motors_get_slewing_speed.c`, `motors_get_move_axis_speed.c`,
    `motors_slew_to_angle.c`, `motors_slew_axis.c`, `motors_move_axis_speed.c`,
    `motors_home.c`, `motors_guide_rate.c` pending FW-07). Remove the now-empty
    `geometry` and `mount` include dirs if no other file uses them.
  - Top-level `CMakeLists.txt`: remove the `MOUNT_GEOMETRY_SRC` selection
    (lines 16–21) and the `geometry/geometry_*.c` branch.
  - `runtime_setup.c`: remove `#include "mount.h"` and the `mount_init();` call
    (line 57).
  - `proto_internal.h`: remove the vestigial `#include "mount.h"` (line 7); proto
    depends on `motors.h` and `profiles.h` only.
- **Preserved:** `motion/axis_units.{c,h}`, `utils/number_utils.c` (still used by
  `motors_limits.c` NVS persistence), and the profile metadata below (FW-10).
- **Checkpoint:** CLEAN-CP1.

---

## FW-10 — Preserved profile metadata (required)

- **Repo/files:** `mount_firmware` — `main/profiles/profiles.h`
  (`GeometryKind geometry`, `float ra_reference_offset_deg`), the three profile
  `.c` files.
- **Why required:** both are reported to the gateway through CAPABILITIES
  (`proto_capabilities.c:27-28`) so the gateway can select the German vs fork
  geometry and the reference offset without duplicating per-profile constants
  (D01/PROF-002). `runtime_setup.c:37` also logs the geometry. These are profile
  metadata required by MOUNT v4, **not** astronomical geometry to remove.
- **Proposed:** **required** — retain unchanged.
- **Checkpoint:** — (no change).

---

## FW-11 — Firmware test-dependency reconciliation

- **Repo/files:** `mount_firmware` — `test/host/Makefile`, `test/host/host_main.c`,
  `test/host/mount_stubs.c`, `test/host/fork_driver.c`, `test/proto_unit/stubs.c`,
  `test/host/test_fork*.py`, `test/proto/conftest.py`.
- **Host source collection** is explicit (no globbing): `test/host/Makefile` builds
  `libhost_<PROFILE>.so` from `MOTOR_SRCS` + `MOUNT_SRCS`
  (`mount_tools.c mount_pulse_guide.c mount_set_move_axis_speed.c mount_stop.c
  mount_park.c mount_unpark.c mount_set_tracking.c`) + `axis_units.c slew_ramp.c
  geometry_common.c number_utils.c profile_<PROFILE>.c`. Three self-compiling tests
  invoke `cc` themselves (`test_fork.py`, `test_fork_bft.py`,
  `test_fork_mount_bft.py`).
- **Fully astronomical tests (remove/rewrite):** `test_fork.py`,
  `test_fork_bft.py`, `test_fork_mount_bft.py` — their entire subject is the dead
  geometry/mount astronomy. Replacement coverage is the owner-validated Go geometry
  suites (ASTRO01.6).
- **Partially astronomical tests (edit to the motors equivalents):**
  `test_mount_guard.py`, `test_tracking_resolution.py`, `test_fine_positioning.py`,
  `test_slew_admission.py`, `test_slew_and_track.py` — re-point `host_mount_tracking`
  / `host_mount_guide` / `host_get/set_guide_rate` to `host_tracking_start` /
  `host_motors_guide` (signed mechanical velocity).
- **Harness ABI:** `host_main.c` must drop `mount_internal_state`, the dead wrappers,
  and the `GuideDirection`/`TrackingMode` bindings; `mount_stubs.c` and
  `fork_driver.c` are removed with their tests.
- **`proto_unit/stubs.c`:** remove the 11 astronomical link-stubs
  (`axis_to_equatorial`, `mount_get_lst`, `mount_get_visible_status`,
  `mount_get_guide_rates`, `mount_settings_update`, `mount_set_guide_rates`,
  `mount_set_system_time`, `mount_set_tracking`, `mount_slew_to_coordinates`,
  `mount_pulse_guide`, `mount_destination_side_of_pier`) and the astronomical types;
  the proto production path bypasses the mount layer, so only the stubs need to
  change.
- **CDC:** `test/proto/conftest.py:38-51` already lists the 12 deferred astronomical
  files in `collect_ignore` (`test_cfg.py`, `test_got*.py`, `test_mer.py`). These are
  wire-level deferrals independent of the C symbol removal; the 19 collected files
  are mechanical-only and unaffected.
- **Proposed:** **confirmed removable / reconcile** — perform these edits in the
  same checkpoint as the production removal so the tree still builds.
- **Checkpoint:** CLEAN-CP1.

---

# Part 2 — Gateway Go inventory

## GW-01 — Confirmed removable (production-dead)

| Symbol | Location | Consumers | Proposal |
|---|---|---|---|
| `axisCodes` | `internal/mountproto/cmd.go:63-64` | none (wire paths use `uint8`; Alpaca axis strings live in `mountaplaca`) | remove |
| `outOfRange` | `internal/mountproto/messages.go:30-37` | none (`slew.go:77` builds the error directly) | remove |
| `Mount.Name` | `internal/mount/mount.go:360-365` | none (`Status.Name` uses the `cap.name` field) | remove |
| `Mount.MinMoveAxisSpeed` | `internal/mount/capabilities.go:31-37` | none | remove |
| `Mount.MaxMoveAxisSpeed` | `internal/mount/capabilities.go:39-45` | none | remove |
| `Mount.Limits` + `Mount.config` | `internal/mount/config.go:5-9`; `mount.go:566-573` | no production consumer; 6 test refs | remove + update tests |
| `config.configured` | `internal/mount/config_file.go:46-51` | test-only; duplicates `Mount.siteConfigured` | remove (production) |
| `textField` | `internal/mountproto/parse.go:81-91` | test-only | remove |
| empty `else if` branch | `internal/mount/status.go:131-134` | no-op | remove branch |

- **Classification:** **confirmed removable**. These are migration-era remnants with
  no production consumer; each removal is a pure delete plus, for `Mount.Limits` /
  `Mount.config`, an update to the six `cache_test.go` references.
- **Checkpoint:** CLEAN-CP2.

## GW-02 — Partial / redundant (needs a decision or broader touch)

| Item | Location | Classification |
|---|---|---|
| ignored `speed` parameter on GOTO | `internal/mount/slew.go:45` (+ wrappers `:9,:107`, `ui/app.go:141-144`, `frontend/src/app.js:179`) | **partial** — API cleanup touching the Wails binding + JS; no behavior change (D14) |
| `PulseGuide` unreachable `!ok` branch | `internal/mount/guide.go:35-37` | **partial** — defensive; `guideDirectionCorrection` returns true for all four valid directions already validated at `:10` |
| `pierSideFromDecAxis` fork branch | `internal/mount/geometry.go:258-261` | **partial** — production callers all pass `GeometryGerman`; fork case is test-only |
| `TrackingModeSidereal` constant | `internal/mount/tracking_rates.go:11` | **partial** — referenced only by name in tests; value reachable via the default branch |
| `statecache` single-flight (`loadResult`/`active`) | `internal/statecache/cache.go:33-41,49-51,93-110` | **required for package** (eaf/fan/amb still `Get` directly); redundant only for the mount read path |
| `max_expected_dps` audit column | `internal/events/schema.go:84-87,216` | **required by design** — retained-but-never-written to avoid a `schemaVersion` bump and audit-history loss (GO-CP1 decision) |

- **Unresolved:** the `max_expected_dps` column can only be dropped if resetting the
  audit schemaVersion and history is accepted (owner decision; not assumed). The
  ignored `speed` parameter is safe to remove but spans Go + Wails + JS, so it is
  best scheduled with CLEAN-CP3 to avoid cross-checkpoint churn.
- **Checkpoint:** CLEAN-CP2 (the pure-Go partials) and CLEAN-CP3 (the `speed` UI
  surface).

## GW-03 — Migration-era comments (documentation-only)

- **Locations:** `internal/events/details.go:31,57,99`; `internal/events/schema.go:19`;
  `internal/mountproto/config.go:10`; `internal/mount/capabilities.go:5-10`;
  `internal/mount/motion_intent.go:7-13`; `internal/mount/limits.go:5-8`;
  `internal/mount/move_relative.go:8`; `internal/mount/geometry.go:122,196`.
- **Issue:** stale "MOUNT v3" / A3-removal / "deferred" narrative that conflicts
  with the project rule against development-history comments.
- **Proposed:** **confirmed removable** (comment hygiene only). Fold into the
  residual documentation reconciliation.
- **Checkpoint:** CLEAN-CP2 (or CLEAN-CP5).

## Gateway non-issues (verified, no obsolete code)

- A3 machinery is fully absent (no `reconcile*`, `closeContinuousForFinite`,
  `TrackingStart`/`TrackingUpdate`, `maxExpectedDps`, `intentEpoch`,
  `stopPendingCount`).
- `trackingState` vs `slewingState` are not duplicates — both have distinct
  production callers.
- `internal/mountproto` is clean (id 7 absent; `responseArity`/`commandFamily`/
  `resultNames`/`stateNames`/`geometryNames`/`terminationNames` all used).
- `internal/alpaca`, `internal/mountaplaca`, `internal/ui` — every handler/constant
  referenced; no unused exported symbol (except `SetTime`, see UI-01).
- `statecache` public `loadState`/`loadConfig` wrappers already removed (K.3.151).

---

# Part 3 — Wails / frontend inventory

## UI-01 — Manual date/time update button chain

- **Repo:** `mount_panel`. The owner approved removing the manual date/time update
  button from Settings.

| Link | Location | Action | Post-removal |
|---|---|---|---|
| "Date & time" display row | `frontend/src/index.html:248-249` | shows `mountTime` | preserve (only the button is removed) |
| **Update button** | `frontend/src/index.html:250` | calls `updateTime()` | **obsolete — remove** |
| `updateTime()` | `frontend/src/app.js:187-196` | `SetTime(new Date().toISOString())` then `SetLocation(...)` | **obsolete — remove** |
| `mountTime` initializer/refresh | `frontend/src/app.js:19`, `:59` | sets `mountTime` from `Status.Time` | preserve with the row |
| `App.SetTime` | `internal/ui/app.go:146-151` | ignores arg, calls `mount.Get().SyncTimeToHost()` | **obsolete — remove** |
| `SyncTimeToHost` | `internal/mount/time.go:29-36` | clears `manualUTCOffset` | **obsolete after `SetTime` removal** |

- **Preserved consumers (must not be touched):** Alpaca `GET /utcdate`
  (`router.go:105`, `properties.go:227-232`), `PUT /utcdate` (`router.go:130`,
  `setters.go:40-53`), `Mount.UTCDate` / `Mount.SetUTCDate` / `Mount.nowUTC` /
  `Mount.unixSeconds` (`time.go:8-50`), `manualUTCOffset` (`mount.go:89-92`),
  `Status.Time` (`status.go:75`), `App.SetLocation` (`ui/app.go:153-156`) and
  `locationDraft()` (`app.js:185`).
- **Behavior note (to acknowledge in the change report):** `SyncTimeToHost` is
  currently the only operation that clears a manual UTC offset set via Alpaca
  `PUT /utcdate`; after removing the button, a manual offset persists until the
  process restarts or another `PUT /utcdate` replaces it. This matches the recorded
  decision (GO-CP0 §"Additional observations", K.3.151) but must not be mistaken for
  a change to the internal astronomical clock — that clock is preserved unchanged.

## UI-02 — Generated bindings and build artifacts

- **No committed Wails bindings:** there is no `frontend/wailsjs/`; the binding is
  produced at runtime by `wails.Run(... Bind: []any{app})` (`main.go:49-72`).
  Removing `App.SetTime` requires no generated-file edit.
- **Committed frontend artifact is stale after the change:**
  `frontend/dist/index.html` still contains `updateTime`/`SetTime`.
  Regeneration: `cd frontend && npm run build` (script `node build.js` inlines
  `alpine.min.js`, `style.css`, `app-logic.js`, `app.js` into `dist/index.html`).
- **`go:embed`:** `main.go:23-24` embeds `all:frontend/dist`; rebuild the Go binary
  (`make build`, `make build-windows`) so the shipped executable reflects the
  removal. `main_test.go` does not assert the button, so a stale `dist` will not be
  caught by tests — regeneration is mandatory.
- **Proposed:** regenerate `dist` and the desktop binaries in CLEAN-CP3.
- **Checkpoint:** CLEAN-CP3.

---

# Part 4 — Regression traceability

For every obsolete test, the disposition is established before removal (GOV-006).

| Obsolete test / coverage | Removed / retained | Replacement |
|---|---|---|
| `test_fork.py` (German forward/reverse/flip/pier-side policy, guide sign) | remove | Go `geometry_test.go`, `tracking_guide_test.go` (owner-validated ASTRO01.6) |
| `test_fork_bft.py` (fork forward/reverse/oracle) | remove | Go `geometry_test.go`, `geometry_plan_test.go` |
| `test_fork_mount_bft.py` (fork GOTO/PulseGuide sign/pole) | remove | Go `geometry_plan_test.go`, `tracking_guide_test.go` |
| CDC `test_got*`, `test_mer`, `test_cfg` (12 files) | already `collect_ignore` | Go geometry/tracking/guide + Alpaca `test/alpaca/*` (got_sites/meridian/flip/seq/time/speed) |
| `test_mount_guard`, `test_tracking_resolution`, `test_fine_positioning`, `test_slew_admission`, `test_slew_and_track` (dead-wrapper calls) | retain, re-point to `host_tracking_start`/`host_motors_guide` | the mechanical assertions are already v4; only the wrapper changes |
| `motors_home` host binding (`host_main.c:673`) | re-point to `SLEW_TO(0,0)` path or drop | `test_home_exact.py` (v4 `motors_slew_to(0,0)`) |
| `proto_unit/stubs.c` astronomical stubs | remove | the proto production path already bypasses the mount layer (no behavioral coverage lost) |
| `Mount.Limits`/`Mount.config` (6 `cache_test.go` refs) | remove + update | `config_file_test.go`, `site.go` `siteConfigured` already cover site config |
| Alpaca UTCDate read/write | **retain** | `test/alpaca/cfg_test.go`, `time_source_test.go` |
| Internal astronomical clock (offset/advancement) | **retain** | `time.go` unit coverage (unchanged) |
| `SetTime`/`SyncTimeToHost` | remove | no Alpaca contract affected; no test references them |

AST-000 is preserved until its replacement coverage is established. The Go geometry
replacement is owner-validated at the unit level (ASTRO01.6 increments 1–3);
end-to-end equivalence is confirmed in ASTRO01.8, not asserted by this analysis.

---

# Part 5 — Implementation checkpoints (proposed)

Each checkpoint is independently buildable and reviewable; no production change is
authorized until the owner accepts CLEAN-CP0. **Numbering amended during execution:**
the single proposed "CLEAN-CP1" below was split into CLEAN-CP1.1/CLEAN-CP1.2/CLEAN-CP1.3,
and the coordinated H300 rename was inserted as CLEAN-CP4, so the residual audit below
(originally "CLEAN-CP4") is CLEAN-CP5. The definitive sequence is recorded in `docs/ROADMAP.md`.

- **CLEAN-CP1 — firmware C cleanup.** Remove `main/mount/`, `main/geometry/`,
  `motion/slew_ramp`, `proto_query.c` (FW-01…FW-04); remove the legacy motors layer
  and unused helpers (FW-05, FW-06, FW-08); resolve FW-07 (guide-rate read/MRES —
  owner decision); apply FW-09 build-manifest/wiring changes; reconcile the host and
  proto_unit harnesses (FW-11). Preserve FW-10 profile metadata and the live v4
  motors core. *Internal sequencing: (1) astro modules + wiring + test recon →
  (2) legacy motors + TrackingMode + guide-rate decision.* Validation: three-profile
  `idf.py build`, then `make -C test test-host` (NRM-HA) and `make -C test test-proto`;
  CDC is unaffected (wire-level).
- **CLEAN-CP2 — gateway Go cleanup.** Remove GW-01 dead symbols and GW-03 stale
  comments; decide the GW-02 pure-Go partials. Validation: `go build ./...`,
  `go vet ./...`, `go test ./...`, `go test -race ./...`.
- **CLEAN-CP3 — Wails/frontend/bindings cleanup.** Remove the Update button,
  `updateTime()`, `App.SetTime`, `SyncTimeToHost` (UI-01); apply the ignored-`speed`
  API cleanup if accepted (GW-02); regenerate `frontend/dist` and the desktop
  binaries (UI-02). Validation: `node --test`, `go build ./...`, `make build`.
- **CLEAN-CP5 — residual-code audit and documentation reconciliation.** Verify no
  orphaned includes, headers, build fragments, or obsolete comments remain in either
  repository; confirm the normative docs (`PRODUCT_AND_ARCHITECTURE.md`,
  `PROTO01_*`, ADR register) no longer describe the firmware as astronomical;
  consolidate and close this analysis into the permanent documentation.

---

# CLEAN-CP1.1 — implementation record (pending owner validation)

FW-01, FW-02, FW-03, FW-04, the FW-09 build/initialization dependencies and the
FW-11 host/proto reconciliation are implemented. The full evidence (removed files,
migration decisions, validation results and the FW-07 reachability finding) is
recorded in the central audit at **K.3.154**; this section is the summary.

- **Removed:** `main/mount/` (22 files), `main/geometry/` (4 files),
  `main/motion/slew_ramp.{c,h}`, `main/proto/proto_query.c`; build-manifest and
  wiring edits in `main/CMakeLists.txt`, top-level `CMakeLists.txt`,
  `runtime_setup.c`, `proto_internal.h`. Profile metadata `geometry` +
  `ra_reference_offset_deg` preserved (still in CAPS).
- **Host harness:** `test/host/Makefile`, `host_main.c`, `harness.py` re-point the
  mechanical wrappers to `motors_*` and migrate the astronomical guide/tracking
  wrappers to explicit mechanical velocity (`host_motors_guide`) / the retained
  `motors_start_tracking` (`host_start_tracking_mode`, deferred FW-05/FW-06).
- **Tests removed** (replacement coverage in parentheses): `test_fork*.py` +
  `mount_stubs.c`/`fork_driver.c` (Go geometry suites), `test_slew_duration.py`
  (`test_curve_math.py`), `test_mount_guard.py` (v4 MoveAxis + D34),
  `test_slew_admission.py` (v4 SLEW_TO/SLEW_AND_TRACK). All remaining mechanical
  assertions preserved with only their setup re-pointed. `proto_unit/stubs.c` and
  its Makefile drop the astronomical stubs and include dirs.
- **FW-07 (resolved in CLEAN-CP1.2):** `motors_get_guide_rates()` at
  `motors_motion_task.c:1783` is **reachable** only from a zero-base maintained
  session with both axes idle; it dimensions the guide MRES from the frozen stored
  guide rates instead of the active session MRES (MRES-003). Correction (the earlier
  "dimension from `timed_dps`" idea is superseded): reuse `motors_microsteps_active()`
  — see K.3.155.
- **Validation (hardware-free):** `idf.py build` for `nrm_ha`/`bft`/`monturita`
  all complete; `make -C test/proto_unit test` (124 + 108, 0 failures);
  `make -C test/host build` clean; focused NRM-HA host regressions **167 passed,
  4 profile-skips, 0 failures**. Full host regression, extra profiles and
  CDC/hardware/Alpaca execution remain owner-side.

---

# CLEAN-CP1.2 — implementation record (implemented; audit K.3.155)

The deferred motors cleanup (FW-05/FW-06/FW-07/FW-08) plus the orphaned helpers.
Implemented and validated; see the audit K.3.155 for the full evidence. The plan
below is retained as the approved plan; the FW-07 resolution was corrected to reuse
the continuous-session MRES (not `timed_dps`), as recorded.

## FW-07 — guide-MRES selection (resolved)

`motors_motion_guide` selects the guide MRES at `motors_motion_task.c:1773-1790`:

- When the guided axis is running, or the *other* axis is running, it uses the
  active session MRES (`motors_microsteps_active()`).
- When **both axes are idle**, it reads the stored guide rates
  (`motors_get_guide_rates()`, frozen at 0.5×sidereal) and selects a *fresh* MRES
  (`motors_microsteps_select(fmaxf(guides.ra, guides.dec))`), then re-applies it.

**Reachability.** This branch is reachable exactly when a PulseGuide is admitted
from a maintained session whose base velocity is zero on both axes — i.e.
`TRACKING(0,0)` (both axes idle). Under normal sidereal/lunar/solar tracking at
least one axis runs, so the branch is not taken.

**Confirmed defect.** The branch is legacy machinery and is wrong in v4:

1. PulseGuide *requires* a maintained session (`maintained` gate at `:1750`), so a
   session MRES is *always* active — selected once from `mount_profile.continuous_mres_dps`
   by `motors_continuous_begin` (`:331-338`). Selecting a fresh per-guide MRES
   violates **MRES-002** (resolution fixed for the session).
2. The frozen guide rate (0.5×sidereal ≈ 0.00209°/s) makes
   `motors_microsteps_select` return the **finest** resolution (128), which the
   drivers are then re-configured to. At MRES 128 a subsequent **nonzero base
   update or MoveAxis authorization is rejected** — `continuous_combinations_fit`
   fails the pulse budget (`motors_microsteps_fits(v, 128)` is false for any v ≳
   0.5°/s), so `TRACKING(0.5,0)` or `MOVE_AXIS` after the guide returns
   OUT_OF_RANGE. The combination ceiling `max_continuous_dps` (2.5°/s) is below the
   dimensioning speed `continuous_mres_dps` (3.0°/s), so the session MRES already
   carries every admitted combination (base + manual + timed) — the separate
   guide-rate MRES path is never needed.

**Minimum justified solution.** Reuse the existing continuous-session dimensioning
policy: in `motors_motion_guide`, replace the `if (!other.running)` fresh-selection
block with `guide_mres = motors_microsteps_active()` unconditionally (delete the
`gen_hw_axis_snapshot(axis ^ 1, &other)` + `motors_get_guide_rates()` block). The
subsequent `motors_microsteps_apply(guide_mres)` becomes a no-op (already active),
and `continuous_combinations_fit(..., guide_mres)` keeps the exact budget/ceiling
admission. This:

- preserves **MRES-001/002/003** and **REF02** (the session MRES, fixed from
  `continuous_mres_dps`, carries the timed correction);
- removes the last production reader of `motors_get_guide_rates`, making the
  guide-rate storage fully dead;
- does **not** dimension from `timed_dps` (which would re-introduce a per-guide
  fresh resolution and again violate MRES-002) — the continuous dimensioning policy
  is the correct reuse.

## FW-05/FW-06/FW-08 — legacy motors machinery (removal boundaries)

All listed symbols have **no production consumer** after CLEAN-CP1.1; their only
remaining reachability is the host harness. `TrackingMode`/`motors_state.tracking`
and the pause/resume machinery are coupled to the legacy slew, so FW-05 and FW-06
are removed together.

**Whole files to delete (9, in `main/motors/`):**
`motors_start_tracking.c`, `motors_get_tracking_speed.c`, `motors_get_slewing_speed.c`,
`motors_get_move_axis_speed.c`, `motors_slew_to_angle.c`, `motors_slew_axis.c`,
`motors_move_axis_speed.c`, `motors_home.c`, and — after the FW-07 fix —
`motors_guide_rate.c`.

**Symbols to excise from shared files:**
- `motors_motion_task.c`: `motors_motion_tracking` (`:1553`), `tracking_begin`
  (`:866`), `tracking_publish` (`:872`), `slew_reject_restore` (`:923`),
  `motors_motion_slew` (`:1147`), `motors_motion_move_axis` (`:1645`),
  `motors_motion_move_axis_rate` (`:1669`), `move_axis_apply` (`:1595`), and the
  `TrackingMode`-restore branches in the coordinator (`:1894-1896`, `:2076-2081`)
  and the slew path (`slew_body`'s pause/resume of `motors_state.tracking` /
  `motors_resume_tracking`, `:969-979`, `:923-943`).
- `motors_admission.c`: `motors_tracking_restore` (`:118`), `motors_resume_tracking`
  (`:24`).
- `motors_stop.c`: `motors_manual_invalidate_locked` (`:97`), `motors_manual_finish`
  (`:109`).
- `motors_move_axis_speed.c`: `motors_saved_tracking` (`:17`) — removed with the file.
- `motors_tools.c`: `motors_tracking_to_string` (`:35`), `motors_tracking_from_string`
  (`:51`).
- `motors.h`: `TrackingMode` enum (`:38-47`), `TRACKING_SPEED_SIDEREAL/SOLAR/LUNAR_DPS`
  (`:56-58`), `MOUNT_MAX_GUIDE_RATE_DPS`/`MOTORS_MAX_GUIDE_RATE_DPS`,
  `MOTORS_MOVE_AXIS_SPEED_COUNT` (`:84`), and the declarations of the deleted
  functions.

**Orphaned helpers (dead since the mount removal, minor addition to CP1.2):**
`motors_set_current_as_ra_left_limit`, `motors_set_current_as_ra_right_limit`,
`motors_set_current_as_dec_left_limit`, `motors_set_current_as_dec_right_limit`,
`motors_limits_reset` (`motors_limits.c:229-320`). Note `motors_limits_save`
(`:151`) is **live** (CONFIG_LIMITS via `apply_limits_if_valid` + SET_HOME) and is
retained; `motors_status_is_parked` is an inline used widely and is retained.

## FW-05/06/08 — host-test adaptation

The host harness exposes these legacy paths; removing them requires re-pointing
each consumer to the v4 entry point (mapping verified by grep):

| Legacy host binding | Consumers | v4 replacement |
|---|---|---|
| `host_start_tracking_mode` (→ `motors_start_tracking`) | `test_fine_positioning` (`test_unexpected_limit_stops_both_axes`), `test_tracking_resolution` (`_start_tracking`), `test_slew_and_track` (`test_admission_from_tracking`) | `host_tracking_start` (signed base velocity) |
| `host_slew_to_angle` (→ `motors_slew_to_angle`) | `test_tracking_resolution` (2 legacy-slew tests), `test_tracking_start` | `host_slew_to` / `host_slew_and_track` |
| `host_enqueue_slew` / `host_enqueue_slew_rates` (→ `motors_motion_slew`) | `test_emission_delay`, `test_fine_positioning`, `test_peak_selection`, `test_home_exact`, `test_slew_and_track`, `test_slew_completion` | `host_slew_to` (max_slew_dps) |
| `host_home` (→ `motors_home`) | `test_fine_positioning`, `test_home_exact` | `host_slew_to(0,0)` |
| `host_set_move_axis_speed` / `host_set_move_axis_rate` (→ `motors_set_move_axis_speed/rate`) | `test_move_axis_limit`, `test_move_axis_setpoint`, `test_move_axis_authorization` (`test_v2_manual_movement_unaffected`), `test_stop_barrier` | `host_move_axis_authorize` (renewable) |
| `host_get/set_guide_rate_*`, `host_guide_rates_fit` (→ `motors_get/set_guide_rates`, `motors_guide_rates_fit`) | `test_tracking_resolution` | remove — guide-rate config is gateway-owned (D34); the resolution-fit predicate dies with FW-07 |
| `host_tracking` (reads `motors_state.tracking`) | `test_control_operations`, `test_fine_positioning`, `test_home_exact`, `test_finite_positioning`, `test_move_axis_authorization`, `test_move_axis_guide_interaction`, `test_tracking_start`, `test_unified_tracking`, `test_slew_and_track`, `test_tracking_resolution` | `host_tracking_maintained` (and `host_status`) |

**Adaptation note (decision required).** The fine-positioning host tests drive the
shared `slew_body` with an *explicit* speed via `host_enqueue_slew` to control the
primary resolution; the v4 `motors_slew_to` uses `max_slew_dps` (no speed
parameter). Migrating to `host_slew_to` requires computing the expected primary
resolution from `host_max_slew_dps()`, and the "primary grid is already the
finest" scenario (which needs a low speed) is no longer reachable through a public
entry point and must be dropped or re-expressed. Flag for owner confirmation
before implementation.

**Build changes.** Remove the nine `motors/*.c` files from `main/CMakeLists.txt`
and `test/host/Makefile` `MOTOR_SRCS`; drop the now-unused `motors`/`motors.h`
declarations above.

---

# Preparatory inventories (subsequent checkpoints)

## Structural cleanup — header convention + axis_units relocation + proto README

**Header convention.** Enforce public `pkg/pkg.h` / internal `pkg/pkg_internal.h` /
internal sub-module `pkg_feature_internal.h`. Deltas identified (all `#pragma once`
already):

| Current | Proposed |
|---|---|
| `motors/motors_curve.h` | `motors/motors_curve_internal.h` (pure math, internal + host driver) |
| `motors/motors_step_generator.h` | `motors/motors_step_generator_internal.h` |
| `motors/motors_step_generator_hw.h` | `motors/motors_step_generator_hw_internal.h` (included by `motors_internal.h`) |
| `proto/proto_csv.h`, `proto/proto_line.h` | keep or `_internal` — deliberately included by `test/proto_unit` (pure, test-exposed) |
| `profiles/mount_profile.h` | keep (data contract; referenced widely) |
| `runtime/runtime.h` (`setup_*`) | optional rename to `runtime_*` + add `runtime_internal.h` |
| `tmc/tmc.h` (`tmc2209_*`) | optional rename to `tmc_*` (large churn; flag only) |
| `utils/utils.h` | optional `utils_*` prefix |

**`motors.h` — internal-only / legacy / dead.** True external production consumers
are ~20 functions (the v4 entry points). Move to `motors_internal.h`:
`motors_enter_error_state`, `motors_get_ra_deg`, `motors_get_dec_deg`,
`motors_has_power`, `motors_limits_load`, `motors_microsteps_active` (and fix the
stale "protocol layer reports it" comment at `:203-205`), `motors_get_slewing_speed`,
`motors_get_guide_rates`. The legacy/dead declarations are removed in CLEAN-CP1.2
(section above). The host harness defines `motors_state`/`motors_state_lock`
(normally in `motors_init.c`) and writes internal globals directly — any
`static`/accessor change must update `test/host/host_main.c` in lockstep.

**`axis_units` relocation → `utils/`, remove `main/motion/`.** Consumers are only
`main/motors/motors_internal.h:5` (`#include "motion/axis_units.h"`) and the symbols
used transitively (`motors_internal.h:220,225,257`, `motors_current_state.c:44`,
`motors_motion_task.c:123,297,189,1049,1076,1115`, `motors_microsteps.c:33`,
`test/host/host_main.c:217`); no test includes `axis_units.h` directly. Exact moves:
`main/motion/axis_units.{c,h}` → `main/utils/axis_units.{c,h}`; edit
`motors_internal.h:5`, `main/CMakeLists.txt` (`"motion/axis_units.c"` → `"utils/axis_units.c"`,
drop `"motion"` include dir), `test/host/Makefile` (drop `-I main/motion`, retarget
`axis_units.c`), `test/proto_unit/Makefile` (drop unused `-I main/motion`). Keep a
separate `utils/axis_units.h` (distinct mechanical-conversion concern; avoids
renaming `axis_*` → `utils_*`). Stale docs to update: `CLAUDE.md:198,202,203`,
`docs/DEVELOPMENT.md:38`, `docs/PRODUCT_AND_ARCHITECTURE.md:362`,
`docs/adr/ownership-and-wire-surface.md:98`, `test/README.md:23,120`.

**`main/proto/README.md`.** An 11-line pointer that itself says "the authoritative
spec is `docs/specifications/PROTO01_SPECIFICATION.md`; do not duplicate it here",
and `CLAUDE.md:37` mis-describes it as holding message families/framing. Recommended:
**remove** it and point `CLAUDE.md:37` at `docs/specifications/PROTO01_SPECIFICATION.md`
+ `PROTO01_COMMON.md` (the real normative homes, already linked from `docs/README.md`).

## H300 rename — inventory (former model-name "NRM-HA" / `nrm-ha` / `nrm_ha`)

A product rename of the NRM-HA model to "H300". Full inventory below (both repos,
excluding build artifacts).

**Stable runtime identity — must not change silently:**
1. **`device_id` `"nrm-ha"`** — `main/profiles/profile_nrm_ha.c:8`, emitted in the
   HANDSHAKE at `main/proto/proto_dispatch.c:42`, validated by the gateway
   `internal/mountproto/client.go:30` `knownDeviceIDs` and `:88-93` (reject on
   unknown id). Bound by `PROTO_TEXT_MAX_DEVICE_ID = 16` (firmware
   `main/proto/proto_csv.h:56`) and gateway `maxDeviceID = 16` (`client.go:33`).
2. **NVS limits namespace `lim_nrm-ha`** — `main/motors/motors_limits.c:28`
   (`snprintf("lim_%s", mount_profile.id)`), documented at
   `docs/PRODUCT_AND_ARCHITECTURE.md:529`. Changing `.id` orphans persisted
   `lim_nrm-ha` limits (mount boots on factory defaults for the new namespace);
   NVS namespaces are ≤15 chars (`"lim_" + id`), and the new id must stay distinct
   from `lim_bft`/`lim_monturita`. A migration decision (adopt legacy limits vs
   reset) is required.
3. **USB manufacturer string `"NRM-WO"`** — `sdkconfig.defaults:29`
   (`CONFIG_TINYUSB_DESC_MANUFACTURER_STRING`); OS-visible. Port auto-detection uses
   VID/PID (`test/proto/client.py:34-35,105`), not this string.
4. **Alpaca identity** — the mount Alpaca UniqueID is already `bft-telescope-001`
   and ServerName `"Mount Panel"` (`internal/mountaplaca/constants.go:5,9`,
   `internal/alpaca/constants.go:14`), so it does **not** embed `nrm-ha`; unaffected
   (but note it as a pre-existing naming inconsistency worth flagging). The
   accessory `nrm-eaf-*` UniqueIDs are separate devices, not the mount model.

**Cosmetic / freely changeable:** CAPS display `name` `"NRM-HA"`
(`profile_nrm_ha.c:9`), the startup log (`runtime_setup.c:34`), all `// NRM-HA`
comments, build dirs (`build/nrm_ha`, `build/nrm-ha`, `libhost_nrm_ha.so`, clangd
index), docs/README/CLAUDE, and the stale `.claude/settings.local.json`
`/Users/nestor/Dev/nrm_ha` paths.

**Full occurrence set (both repos):**
- Firmware filenames: `main/profiles/profile_nrm_ha.c`, `.claude/skills/nrm-test/`.
- Firmware identifiers: `profile_nrm_ha.c:8-9` (`.id`/`.name`), `test/proto_unit/stubs.c:22-23`,
  `test/proto_unit/test_dispatch.c:82,351,393`, `test/proto_unit/test_proto.c:324,326`,
  `test/proto/client_checks.py:56-99`.
- Build/selection: `CMakeLists.txt:4,5,11,12,14,15` (regex `^(nrm_ha|bft|monturita)$`
  and `profiles/profile_${MOUNT_PROFILE}.c` — the filename is bound to the id),
  `test/Makefile`, `test/host/Makefile:12,13,41,52,58`, `test/proto/conftest.py`,
  `test/cdc/setup_test.go:70,75-79` (`nrm_ha`→`nrm-ha` mapping).
- Tests: `test/host/harness.py:12,13,40`, `test/host/test_curve_math.py`,
  `test/host/test_profile_contract.py:15`, `test/proto/profiles.py:16-19,62`,
  `test/proto/client.py:44` `KNOWN_DEVICE_IDS`, `internal/mountproto/csv_test.go`,
  `parse_test.go`, `internal/mount/*_test.go`, `internal/proto/csvfield_test.go`.
- Docs: `CLAUDE.md` (both), `README.md` (both), `docs/DEVELOPMENT.md` (both),
  `docs/PRODUCT_AND_ARCHITECTURE.md`, `docs/specifications/PROTO01_*.md`,
  `docs/reference/proto01/*`, `docs/ROADMAP.md`, `docs/VALIDATION.md`, `test/README.md`.

**Sibling-model consistency.** `bft`/`monturita` are not renamed, but the shared
build regex, the per-profile NVS namespace scheme, the firmware test profile maps,
the CDC `KNOWN_DEVICE_IDS` allowlist and the gateway `knownDeviceIDs` must all
handle the new id consistently (add alongside, or replace `nrm-ha`).

**Note (brand vs model).** `nrm` is also a brand/prefix distinct from the model id:
the gateway accessory UniqueIDs `nrm-eaf-*`, USB `"NRM-WO"`, `NRM_VID`/`NRM_PID`
variable names, and the historical `~/Dev/nrm_ha` path. These are out of scope for a
model rename unless the owner decides otherwise.

**Disposition (CLEAN-CP4, K.3.160).** The owner approved the complete replacement of the
retired `NRM-HA` mount identity with the canonical identity `H300`, and the NVS namespace change from
`lim_nrm-ha` to `lim_H300` (identity-derived, no migration, no compatibility alias, no erasure of
previously stored data). The rename was implemented across both repositories with no mechanical,
astronomical, protocol or schema change: the retired identity was removed from every active
implementation, build configuration, runtime identity, current fixture and current operational
instruction; the `NRM` brand (manufacturer string `NRM-WO`, `NRM_VID`/`NRM_PID`/`NRM_SERIAL`,
`NRM_TEST_PROFILE`, `nrm-eaf-*` accessory UniqueIDs, the `nrm-test` skill name) is preserved. Historical
audit records that document the previous identity retain it for traceability only. The owner must restore
and verify customized operational limits before physical operation of the renamed mount.

**Disposition (CLEAN-CP5.1, K.3.162).** The owner approved resolution of the five deferred CLEAN-CP5
findings: untrack the two generated desktop executables (keep `rsrc_windows_amd64.syso`), delete the orphaned
`test/changes.patch`, exclude local Claude configuration from ASTRO01 scope, adopt the logical Alpaca identity
`NRM - MOUNT` / `nrm-telescope-001` (with the NRM commercial brand applied across all four Alpaca device
display names), and eliminate the gateway's `moveAxisMaxDps` duplication of the firmware-owned
`mount_profile.max_manual_dps`. Repository hygiene and the Alpaca identity are implemented; the mechanical
capability change is analyzed and proposed as MOUNT v5 (a strict-arity CAPS extension), awaiting independent
architectural review — not implemented. See the CLEAN-CP5.1 delivery reports.

**Disposition (CLEAN-CP5.3, K.3.163).** The corrected CP5.2 analysis (CP5.2-R01) passed independent review and
MOUNT v5 is implemented: the firmware owns the static effective manual capability (`motors_effective_manual_dps`
= min of the nominal manual ceiling, the continuous ceiling and the pulse-budget ceiling), CAPS gains a
sixteenth `max_manual_dps` field, the handshake reports `proto = 5` (rejecting v4 and earlier), and the gateway
removes its duplicated `moveAxisMaxDps` constant and consumes the reported capability verbatim (AxisRates,
CanMoveAxis and the MoveAxis speed ladder all reflect it). Physical profile values are unchanged — H300, BFT and
Monturita each report 2.0 deg/s. The 17 commands, their IDs (id 7 retired), result codes and all mechanical
admission behavior are preserved.

---

# CLEAN-CP1.3 — structural cleanup plan (prepared, awaiting owner approval)

Package/header organization, the `motion` package removal, protocol documentation
and the permanent header convention. Analysis only — no production/test/build
change is proposed until the owner accepts CLEAN-CP1.2 and approves this plan.

## Package / header mapping

Convention: exactly one public header `pkg/pkg.h` and at most one private shared
header `pkg/pkg_internal.h`; no feature-specific headers; no empty internal
headers; no cross-package private-header includes; TU-local helpers stay `static`.

| Package | Public (proposed) | Private (proposed) | Action |
|---|---|---|---|
| `buzzer` | `buzzer.h` | `buzzer_internal.h` | unchanged |
| `led` | `led.h` | `led_internal.h` | unchanged |
| `tmc` | `tmc.h` | `tmc_internal.h` | unchanged (prefix `tmc2209_*` noted, not renamed) |
| `usb_cdc` | `usb_cdc.h` | `usb_cdc_internal.h` | unchanged |
| `runtime` | `runtime.h` | — | unchanged (no internal header; `setup_*` names noted, not renamed) |
| `motors` | `motors.h` | `motors_internal.h` | consolidate `motors_curve.h`, `motors_step_generator.h`, `motors_step_generator_hw.h` into `motors_internal.h` |
| `profiles` | `profiles.h` | — | rename `mount_profile.h` → `profiles.h`; update the 3 profile `.c` providers and every `#include "mount_profile.h"` |
| `proto` | `proto.h` | `proto_internal.h` | classify `proto_csv.h` and `proto_line.h` into `proto_internal.h` |
| `utils` | `utils.h` | — | unchanged (`float_to_uint32`/`uint32_to_float`) |
| `motion` | — | — | **remove the package** (axis units → motors, below) |

**Motors consolidation details.** Move the `curve_*` (Q28.36 math), `gen_axis_*`
(per-axis state machine) and `gen_hw_*` (GPTimer/GPIO layer) declarations from the
three feature headers into `motors_internal.h`; delete the three headers. The
`curve_*` and `gen_axis_*` declarations are pure (hardware-free) while `gen_hw_*`
depends on GPTimer/GPIO.

**Standalone-math resolution (no exception).** `test/host/curve_driver.c` and
`test/host/step_generator_driver.c` compile the pure math standalone (UBSan, no RTOS/TMC)
by including `motors_curve.h`/`motors_step_generator.h`. After consolidation they include
`motors_internal.h`; the existing `test/host/stubs/` (FreeRTOS, `driver/uart.h` for `tmc.h`,
`driver/gpio.h`/`driver/gptimer.h` for the HW layer) already cover the transitive
dependencies, with only the minimum necessary test-side declarations/stubs added if a gap
appears. No exception to the one-public/one-private rule; no production public-interface
expansion; independent mathematical testing and UBSan instrumentation are preserved.

**Proto consolidation details.** `proto_csv.h` (CSV grammar + stable wire constants
`PROTO_VERSION`/`PROTO_CMD_*`/`PROTO_RESULT_*`) and `proto_line.h` (LF framing) are
pure and currently included directly by `test/proto_unit/test_proto.c`/
`test_dispatch.c`. Classify them into `proto_internal.h`; the proto_unit harness
already includes `proto_internal.h`, so the pure-suite include changes to
`proto_internal.h` (or the pure declarations remain reachable there).

## Remove the `motion` package (axis units → motors)

**Owner decision (supersedes the earlier `utils` relocation).** The axis unit conversions
belong to the motors package. The prior "move to `utils`" / "consolidate into `utils.h`" and
"retain `axis_units.h`" proposals are **superseded**.

- Move `main/motion/axis_units.c` → `main/motors/motors_axis_units.c`.
- Consolidate its declarations into `main/motors/motors_internal.h`: rename
  `axis_deg_per_step` → `motors_axis_deg_per_step`, `axis_deg_to_steps` →
  `motors_axis_deg_to_steps`, `axis_steps_to_deg` → `motors_axis_steps_to_deg`, and the macro
  `AXIS_CANONICAL_MICROSTEPS` → `MOTORS_AXIS_CANONICAL_MICROSTEPS`. Delete
  `main/motion/axis_units.h` and the whole `main/motion/` directory.
- The existing thin wrappers (`motors_get_deg_per_microstep`, `motors_deg_to_steps` in
  `motors_internal.h`; `motors_steps_to_deg` in `motors_current_state.c`) are superseded by the
  renamed `motors_axis_*` functions — no aliases or wrappers.
- Consumers to update: `motors_internal.h`, `motors_current_state.c`,
  `motors_motion_task.c`, `motors_microsteps.c`, `motors_step_generator_hw.c` (comment), and
  `test/host/host_main.c` (uses the macro transitively via `motors_internal.h`).
- Build changes: `main/CMakeLists.txt` `"motion/axis_units.c"` →
  `"motors/motors_axis_units.c"` and drop the `"motion"` include dir; `test/host/Makefile`
  `$(ROOT)/main/motion/axis_units.c` → `$(ROOT)/main/motors/motors_axis_units.c` and drop
  `-I$(ROOT)/main/motion`; `test/proto_unit/Makefile` drop the unused `-I$(ROOT)/main/motion`.
- Verify no production consumer outside `motors` requires these conversions (they are internal);
  the host harness already includes `motors_internal.h`.
- Preserve the conversion formulas, rounding (round-to-nearest), the canonical scale and the
  canonical position accounting exactly.

## Protocol documentation (`main/proto/README.md`)

The 11-line file is a pure pointer ("the authoritative wire specification is
`docs/specifications/PROTO01_SPECIFICATION.md` … do not duplicate it here"). Its only
non-pointer content is the historical note that CSV replaced the length-prefixed JSON
protocol — already recorded in the PROTO01 spec history. **Remove**
`main/proto/README.md`; update `CLAUDE.md:37` to point directly at
`docs/specifications/PROTO01_SPECIFICATION.md` (families/framing/catalog) +
`docs/specifications/PROTO01_COMMON.md` (framing/grammar/handshake). No unique
normative content is lost; no redundant document is created.

## Permanent header convention (for CLAUDE.md + development docs)

> Each `main/<package>/` module exposes exactly one public header `<package>.h` and
> at most one shared internal header `<package>_internal.h`. Feature-specific
> headers are not permitted; every shared non-public declaration lives in the
> package's internal header. Translation-unit-local helpers stay `static`. Internal
> headers may include the package's public header and other packages' public
> headers, but never another package's internal header. Public functions are
> prefixed `<package>_`. No empty internal headers. The host test harness may
> include `motors_internal.h`/`tmc_internal.h` and the public headers; it must not
> force a production-interface expansion solely for test access.

**Superseded proposals (traceability).** The earlier structural-inventory proposals for
(1) feature-specific internal headers, (2) retaining `profiles/mount_profile.h`, and
(3) retaining a separate `axis_units.h` (or relocating it to `utils`) are **superseded** by
this plan. The historical analysis remains for traceability; the current authoritative plan
is unambiguous.

**Architectural consistency principle (permanent, both repos).** *"Architectural consistency
takes precedence over local implementation convenience. Existing inconsistencies must not be
treated as valid architectural precedents. Follow the canonical architecture and report
deviations rather than perpetuating them."* — to be added to both `CLAUDE.md` files and the
canonical development documentation.

**Naming-inconsistency report (scope only, broader renames deferred).** The `axis_*` →
`motors_axis_*` renames above are applied in CLEAN-CP1.3. The following project-owned
naming inconsistencies are reported for a later owner decision, not applied now:
`tmc` package functions are prefixed `tmc2209_*` (not `tmc_*`); `runtime` functions are
`setup_*` (not `runtime_*`); `utils` functions are `float_to_uint32`/`uint32_to_float`
(not `utils_*`); and `profiles` exposes `mount_profile` (not `profiles_*`). No compatibility
aliases or wrappers will be introduced.

---

# Investigation — `test_limit_preserved_during_base_update` intermittent host failure

**Status:** investigation complete; root cause established; **correction implemented and
validated** (audit K.3.156). No production code changed.

## Failure signature (owner's third Host execution)

```
test_move_axis_authorization.MoveAxisAuthorizationTests.test_limit_preserved_during_base_update
  h.wait_status(STATUS_READY, timeout=5.0)  →  AssertionError: timeout
  observed status=2(TRACKING) mres=16 fault=0 gen_fault=0 fault_reason=1 tracking_maintained=1
```

The mount stayed in a maintained TRACKING session instead of returning to READY after the
forced limit. (The `fault_reason=1` is a historical captured reason surviving `gen_hw_clear_fault`,
not an active fault — `gen_fault=0`.)

## Reproduction

- 50 isolated runs of the single test: **0 failures**.
- 6 runs of the full `MoveAxisAuthorizationTests` class: **1 failure** (run 3, 6.689 s ≈ the
  1.7 s baseline + the 5 s `wait_status` timeout).

So the failure is intermittent and only manifests in the full-class/full-suite context, not in
isolation.

## Root cause — a test synchronization gap (pre-existing, not CLEAN-CP1.2-introduced)

The test drives the sequence as three independent calls:

1. `host_tracking_start(1.0, 0.0, 7)` — established maintained tracking (base 1.0).
2. `host_gen_force_limit_finish(0)` — forces `RA.finish = GEN_FINISH_LIMIT` under the generator
   lock **only** (does not take the control mutex).
3. `host_tracking_start(0.5, 0.0, 8)` — the "ordinary base update".

The coordinator runs in its own pthread and serializes with the base update through the
control mutex. Because step 2 does **not** hold the control mutex, the coordinator can acquire
it between step 2 and step 3 and process the limit first:

- **Intended ordering** (base update first): `gen_axis_load_velocity` sees `finish == LIMIT` and
  returns no-op (the K.3.137 boundary guard), so the limit is preserved and the coordinator
  terminates the session → READY + `TERM_LIMIT`. Test passes.
- **Race ordering** (coordinator first): the coordinator's non-finite limit branch resets the
  session → READY + `TERM_LIMIT`; then step 3 sees `status == READY` and re-establishes a **new**
  maintained session (base 0.5). The mount stays TRACKING → `wait_status(READY)` times out. Test
  fails — and the boundary guard is never exercised.

The window is the coordinator's 50 ms poll (or a pending notify) firing between the two
back-to-back ctypes calls. In isolation the coordinator is idle, so the window is effectively
never hit (0/50); under full-suite load the pthread scheduling is perturbed and the window opens
(1/6 in the focused class).

**Not a CLEAN-CP1.2 regression.** CLEAN-CP1.2 did not modify the limit processing, the
control-mutex serialization, `gen_axis_load_velocity`/`gen_axis_stop_check_limit`/`gen_hw_stop_preserve_limit`
(the K.3.137 boundary guards), or `motors_continuous_set_base`. Its coordinator edit only removed
the legacy `TrackingMode`/`motors_state.tracking` restore; the reset→READY→`TERM_LIMIT` path is
unchanged. The gap predates CLEAN-CP1.2 (the test was added with the K.3.137 boundary-guard work).

## Proposed correction (test-side only; for owner review)

Add a test-only hook that performs the force and the base update atomically under the control
mutex — mirroring the existing `host_force_limit_and_expire` / `host_force_limit_and_stop_and_wait`
hooks — so the boundary guard is deterministically exercised:

```c
int host_force_limit_and_set_base(int axis, float base_ra, float base_dec) {
    if (!motors_control_lock()) return (int) MOTOR_ERR_HARDWARE_ERROR;
    gen_hw_force_limit_finish(axis);
    MotorResultCode rc = motors_continuous_set_base(base_ra, base_dec);
    motors_control_unlock();
    return (int) rc;
}
```

Then update the test to replace steps 2–3 with
`host_force_limit_and_set_base(0, 0.5, 0.0)`. The coordinator can no longer interleave, the
boundary guard is always exercised, and `wait_status(READY)` + the `TERM_LIMIT` /
`tracking_maintained == 0` assertions hold deterministically.

This introduces no production change, no timeout increase, no assertion weakening, and no retry.

**Implemented and validated.** `host_force_limit_and_set_base` was added (`test/host/host_main.c`,
binding in `harness.py`) and the test now uses it. `motors_continuous_set_base`/`motors_continuous_apply`
assume the caller holds the control mutex (no re-acquire), so no recursive lock is introduced.
Validation: the corrected isolated regression passed **50/50**; the full `MoveAxisAuthorizationTests`
class passed **20/20**. The forced LIMIT remains pending when the base update reaches the
`gen_axis_load_velocity` boundary guard, and the coordinator then terminates the session correctly.

---

# CLEAN-CP2 — implementation record (implemented; audit K.3.158)

Behavior-preserving gateway Go cleanup only. The full evidence is in the audit K.3.158; this section
records the final disposition of every GW-01, GW-02 and GW-03 item.

## GW-01 — final disposition (all removed)

Every item was revalidated against the current source before removal: whole-tree grep showed no
production consumer (only the test references noted below). Removed: `axisCodes`, `outOfRange`,
`Mount.Name()` (the `name` field is retained), `Mount.MinMoveAxisSpeed()`, `Mount.MaxMoveAxisSpeed()`,
`Mount.Limits()`, `Mount.config()` (`readConfig` retained for `Status`/`DestinationSideOfPier`),
`config.configured()` (test-only; duplicates `Mount.siteConfigured()`), `textField` (test-only), and the
empty no-op `else if errors.Is(sErr, errNotConnected)` branch in `status.go` (with its `errors` import
and `sErr` binding).

## GW-02 — final disposition

- `PulseGuide` `!ok` branch — **retained**: `guideDirectionCorrection`'s `ok` return is a domain contract
  (invalid direction), and the caller's check correctly consumes it.
- `pierSideFromDecAxis` fork branch — **retained**: a fork has no pier side; removing it would narrow the
  function to German-only and weaken `tracking_guide_test.go`.
- `TrackingModeSidereal`, `statecache` single-flight, `max_expected_dps` — **retained** (settled decisions).
- ignored `speed` parameter on `SlewTo`/`MoveAxisBy` — **deferred to CLEAN-CP3** (spans Go + Wails +
  frontend). This coordinated removal is recorded as a CLEAN-CP3 dependency; no partial signature
  migration was performed in CLEAN-CP2.

## GW-03 — final disposition (comment hygiene only)

Stale "MOUNT v3"/"v2"/"deferred"/GO-CP-history narratives corrected to the current contract in
`internal/events/details.go`, `internal/events/schema.go`, `internal/events/events_test.go`,
`internal/mountproto/config.go`, `internal/mountproto/parse_test.go`, `internal/mount/capabilities.go`,
`internal/mount/limits.go`, `internal/mount/move_relative.go`, `internal/mount/motion_intent.go` and
`internal/mount/geometry.go`. The `csv_test.go` "v3" references are retained deliberately (they test v3
rejection). No audit/ADR rewrite.

## Test migration (invariants preserved)

CONFIG snapshot caching re-pointed from `Limits()` to `Status()` / white-box `readConfig` (shared
acquisition, STOP-preserves-CONFIG, and dead-transport `errNotConnected` all still asserted).
`config.configured()` inlined in `config_file_test.go` for the loading/persistence/round-trip tests
(which inspect actual `loadConfigFrom`/`saveConfigTo` outputs); `TestConfigValidZeroCoordinates` and
`TestConfigIncompleteSite` are migrated to the production `siteConfigured()` predicate via the setters
(see the independent-review corrections below). `textField` test removed (shared `proto.EncodeText`
coverage remains).

## Validation (hardware-free, agent-side)

`go build ./...` ✓, `go vet ./...` ✓, `go test -count=1 ./...` ✓, `go test -race -count=1 ./...` ✓;
`test/alpaca` + `test/cdc` compile under `-tags integration` (not executed).

## Independent review corrections (CP2-R01…R03, addressed)

- **CP2-R01** — `TestConfigValidZeroCoordinates`/`TestConfigIncompleteSite` were tautological after
  inlining. Re-expressed against the production `siteConfigured()` predicate: `SetSite(0,0,0)` (zero
  coordinates configured) and `SetSiteLatitude`/`SetSiteLongitude`/`SetSiteElevation` alone (not
  configured). "Both coordinates establish a site" remains covered by `TestConfigEffectiveSiteExposure`;
  "latitude alone" by `TestPartialSiteSurvivesReload`. No production predicate or public API added.
- **CP2-R02** — `TestConfigSharedAcrossStatusSnapshots` (renamed) and `TestStopInvalidatesStateOnly` now
  capture the `Status` snapshots and assert the CONFIG_GET fixture's operational limits
  (−100/100/−150/150) before and after STOP, restoring the explicit acquisition-succeeded assertion;
  all STATE/CONFIG_GET acquisition-count assertions preserved.
- **CP2-R03** — the `schema.go` version-3 comment now distinguishes its historical MOUNT v3
  introduction from its deliberate retention under MOUNT v4 (`max_expected_dps` kept, never written).
  Schema version, SQL and migration behavior unchanged.

Validation re-run after corrections: all four commands pass.

---

# CLEAN-CP3 — implementation record (implemented; audit K.3.159)

Wails/frontend cleanup only. The full evidence is in the audit K.3.159; this section records the final
disposition of each CLEAN-CP3 inventory item.

## UI-01 — manual astronomical time update (removed)

Consumer chain confirmed before removal: `Settings "Update" button → app.js updateTime() →
App.SetTime() → Mount.SyncTimeToHost()`. Removed: the button (`index.html`), `updateTime()` (`app.js`),
`App.SetTime` (`ui/app.go`) and `SyncTimeToHost` (`mount/time.go`; its only consumer was `App.SetTime`).
Retained: the `Date & time` display row (`mountTime`), `UTCDate`/`SetUTCDate` (Alpaca `GET`/`PUT
/utcdate`), `nowUTC`/`unixSeconds`, `manualUTCOffset` and every astronomical clock consumer. The
astronomical clock subsystem is unchanged; a manual UTC offset set via Alpaca `PUT /utcdate` now persists
until process restart or another `PUT` replaces it (recorded GO-CP0/K.3.151 behavior).

## UI-02 — ignored positioning speed parameters (removed)

`Mount.SlewTo(ra, dec float64, speed int)` → `SlewTo(ra, dec float64)`; `Mount.MoveAxisBy(axis string,
degrees float64, speed int)` → `MoveAxisBy(axis string, degrees float64)`. Full consumer migration:
`SlewToCoordinates`/`SlewToTarget` internal callers, the Alpaca handlers (via those two), `App.SlewTo`/
`App.MoveAxisBy`, the JS call sites (`doSlew`/`doSlewToCoordinates`), `parseSlewTarget`, the two HTML
"Speed" selectors, the `slew.speed`/`slewTarget.speed` state fields, and the unit tests (`slew_test.go`,
`app-logic.test.js`). No overloads, aliases, dummy arguments or transition wrappers. Preserved: `MoveAxis`
signed velocity, `TRACKING` base velocities, `PulseGuide` velocity/duration, the joystick `joySpeed`
ladder, accessory speed parameters, and firmware positioning speed. The removed arguments were already
ignored (D14), so no positioning algorithm or admission rule changed.

## UI-03 — residual frontend cleanup (comment hygiene only)

No dead handlers, unused bindings, obsolete fields or unused constants were found beyond the UI-01/UI-02
items (every remaining `App` method has a JS caller; the joystick/fan speed fields are legitimate
velocity controls and retained). One stale migration-era comment in `app-logic.js` ("…in v3") was
corrected.

## Wails binding consistency

Bindings are generated at runtime from the `App` struct (`wails.Run(... Bind: []any{app})`); there is no
committed `frontend/wailsjs/`. The removed `SetTime` is therefore absent from the regenerated bindings and
the updated `SlewTo`/`MoveAxisBy` signatures match the JS callers. `frontend/dist/index.html` was
regenerated (`cd frontend && npm run build`) and verified free of the removed references.

## Validation (hardware-free, agent-side)

`go build ./...` ✓, `go vet ./...` ✓, `go test -count=1 ./...` ✓ (17 packages), `go test -race -count=1
./...` ✓ (17 packages), `go vet -tags integration ./test/...` ✓ (integration compile), `cd frontend &&
npm test` ✓ (27 tests), `cd frontend && npm run build` ✓.

## Independent review correction CP3-R01 (addressed)

A **pre-existing** frontend generation defect (predating CLEAN-CP3) was found during independent
verification of the generated HTML: `build.js` used `String.replace` replacement *strings*, which
interpret `$`-sequences, corrupting the minified Alpine source's two `$${n}` template-literal dollars into
`${n}`. Fixed by switching the three `.replace` calls to replacement *callbacks* (verbatim insertion).
`dist/index.html` regenerated and verified (the generated Alpine now carries the same two `$$` sequences
as the source). Regression coverage added in `frontend/test/build.test.js` (builds the real artifact and
asserts each source input is embedded verbatim). Re-validated: `cd frontend && npm test` (28 tests),
`cd frontend && npm run build`, and the hardware-free Wails production build all pass.

**Observation for CLEAN-CP5 (owner decision, no action taken):** the compiled `mount_panel` desktop
executable is a tracked git artifact (~39 MB); each `make build` overwrites it (restored after
validation). Deferred to CLEAN-CP5.

---

## References

- `mount_firmware/docs/audit/ASTRO01_AUDIT.md` (K.3.141, K.3.146, K.3.151, K.3.152,
  Part J astronomical implementation inventory).
- `mount_firmware/docs/PRODUCT_AND_ARCHITECTURE.md` (D-suffix contracts, AST-000).
- `mount_firmware/docs/adr/README.md` (D07, D08, D14, D16, D29, D31, D32, D34).
- `mount_firmware/docs/specifications/PROTO01_SPECIFICATION.md` / `PROTO01_COMMON.md`.
- `mount_panel/docs/analysis/ASTRO01_GOCP0_GATEWAY_MIGRATION_ANALYSIS.md` (GO-CP0…GO-CP5).
- Source: `mount_firmware/main/`, `mount_firmware/test/`, `mount_panel/internal/`,
  `mount_panel/frontend/`.
