# MA09 — Fixed Motion Configurations — CP0 Implementation Planning

**Status:** CP0 + CP0-R planning report (investigation + analysis only). No production code,
profile, protocol or `mount_panel` change was made.
**Reference date:** 2026-12-11.
**Scope:** `mount_firmware` only. `mount_panel` is strictly read-only during the whole MA09
campaign.
**Target file:** this document (`docs/analysis/MA09_CP0_IMPLEMENTATION_PLANNING.md`).

> **CP0-R revision.** This revision records the seven owner-approved decisions
> (D-MA09-01 … D-MA09-07, see §0) and corrects three CP0 analyses (R01 manual-saturation
> compatibility, R02 PulseGuide velocity requirements, R03 promotion displacement/timing).
> D-MA09-03 was finalized by the owner as immediate non-destructive rejection (recorded in
> §7.3); the earlier alternatives analysis (wait / deferred) is superseded and is not part of
> the approved contract.

This report is self-contained. It records the post-ASTRO01 source inventory, the current
MRES/driver-mode selection mechanisms, the proposed fixed-configuration ownership, the
per-profile pulse-budget verification, canonical-position and final-correction feasibility,
manual-saturation and authorization decision proposals, PulseGuide continuity, promotion
feasibility and risks, the MOUNT v5 / Alpaca compatibility assessment, the proposed
incremental implementation plan, existing test coverage and proposed regression additions,
the superseded mechanisms, the physical experimental baseline, the unresolved owner
decisions, and the exact file scope of the first implementation checkpoint.

Authoritative inputs read: `mount_firmware/CLAUDE.md`,
`docs/specifications/MA09_SPECIFICATION.md`, `docs/specifications/PROTO01_SPECIFICATION.md`,
`docs/specifications/PROTO01_COMMON.md`, `docs/DEVELOPMENT.md`, `docs/VALIDATION.md`,
`docs/WORKFLOW.md`, `docs/ASTRO01_CLOSURE_REPORT.md`, `mount_panel/docs/WORKFLOW.md`,
`mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md`, `mount_panel/docs/ROADMAP.md`,
`mount_panel/docs/VALIDATION.md`, `mount_panel/docs/adr/README.md` and the
`continuous-velocity-mechanism` / `renewable-moveaxis-authorization` ADRs.

---

## 0. Owner-approved MA09 decisions (D-MA09-01 … D-MA09-07)

All seven decisions are **owner-approved**. The experimental profile values remain conditional
on the actual PulseGuide-requirement verification (R02, §7.4).

- **D-MA09-01 — Manual saturation.** Preserve the independent manual-component admission
  ceiling (`max_manual_dps` = 2.0 °/s): requests above it stay **rejected**. For otherwise
  valid requests, **saturate** the applied manual component to the available capacity of the
  active Fine/Dynamic configuration. Never promote through MoveAxis; never silently restore a
  previously saturated velocity; preserve rejected-operation behavior.
- **D-MA09-02 — Saturation to zero.** A nonzero valid request that saturates to an applied
  component of zero **cancels** that axis's manual component and **invalidates** its renewable
  authorization. No retained zero-velocity authorization; no automatic restoration of the
  original requested velocity. (Consequences for MOUNT v5 response/renewal: §6.5.)
- **D-MA09-03 — Promotion during an active PulseGuide.** Immediate **non-destructive
  rejection** of a promotion-requiring TRACKING request while any timed guiding component is
  active (§7.3). Finalized; supersedes the wait/deferred alternatives.
- **D-MA09-04 — Experimental parameters.** The initial MA09 profile table is accepted; the Fine
  maximum is resolved by the owner as **0.26 °/s for all three profiles, preserving MRES 128**
  (so the default 0.25 °/s guide correction fits Fine combined with ordinary sidereal tracking —
  see §7.4). The complete 0–1 °/s guide-rate range is not guaranteed to fit Fine.
- **D-MA09-05 — CAPS.** Preserve static manual-only capability semantics: derive
  `max_manual_dps` from the fixed **Dynamic** configuration + the independent manual ceiling +
  the effective pulse-budget constraints. Do **not** publish the active Fine ceiling as the
  global static manual capability.
- **D-MA09-06 — Internal configurations.** Fine/Dynamic/Slew remain internal mechanical
  configurations. Preserve MOUNT v5, command identifiers, grammar, response arity and public
  state representation. No gateway change is authorized.
- **D-MA09-07 — Final positioning.** Preserve Fine MRES 128 and the REF02 canonical-position
  and final-positioning guarantees (§5). Do not reduce destination representability or exact
  HOME behavior.

---

## 1. Exact source inventory

### 1.1 Profiles — `main/profiles/`

| File | Responsibility |
|---|---|
| `profiles.h` | `MountProfile` struct: `full_step_deg`, `gear_ratio`, `max_slew_dps`, `max_continuous_dps`, `max_manual_dps`, `continuous_mres_dps`; per-axis `AxisProfile` (DIR polarity, hard/default limits); `SlewProfile` (`gentle_distance_deg`, `accel_dps2`, `decel_dps2`); `HardwareProfile` (STEP/DIR GPIO, UART, IRUN/IHOLD). No MRES field is stored — resolution is selected per motion from speed. |
| `profile_H300.c` | H300: `gear_ratio=300`, `full_step_deg=0.9`, `max_slew_dps=6.0`, `max_continuous_dps=2.5`, `max_manual_dps=2.0`, `continuous_mres_dps=3.0`, `slew.gentle_distance_deg=8.0`. |
| `profile_bft.c` | BFT: `gear_ratio=500`, `full_step_deg=0.9`, `max_slew_dps=4.0`, `max_continuous_dps=2.5`, `max_manual_dps=2.0`, `continuous_mres_dps=3.0`, `slew.gentle_distance_deg=8.0`. |
| `profile_monturita.c` | Monturita: `gear_ratio=4`, `full_step_deg=1.8`, `max_slew_dps=10.0`, `max_continuous_dps=2.5`, `max_manual_dps=2.0`, `continuous_mres_dps=3.0`, `slew.gentle_distance_deg=8.0`. |

### 1.2 Motors — `main/motors/`

| File | Key functions and role |
|---|---|
| `motors.h` / `motors_internal.h` | Public/internal contracts; `MOTORS_MIN/MAX_MICROSTEPS` (2..128), `MOTORS_MOVE_AXIS_AUTH_MS` (250), `MOTORS_AXIS_CANONICAL_MICROSTEPS` (256), `GEN_EMIT_US`/`GEN_NORMAL_PULSE_HZ` (25 µs / 20 000 Hz). |
| `motors_microsteps.c` | `motors_microsteps_select(_for)` (largest resolution fitting the budget at a speed); `motors_microsteps_fits(_for)` (pulse-budget predicate `f_STEP = |v|·R·MRES/θ ≤ 20 000`); `motors_pulse_budget_dps` (budget ceiling); `motors_microsteps_apply` (apply both drivers, verified); `motors_chop_apply`; `motors_steps_per_pulse`; `motors_microsteps_active`. |
| `motors_effective_manual.c` | `motors_effective_manual_dps(_for)` = `min(max_manual_dps, max_continuous_dps, pulse-budget ceiling at continuous MRES)` — the static MoveAxis capability published as `max_manual_dps` on the wire. |
| `motors_motion_task.c` | The core. `motors_continuous_begin/start/apply/set_base/set_manual/reset`; `continuous_combinations_fit` (the D22 four-combination B/B+M/B+P/B+M+P check against `max_continuous_dps` + pulse budget); `motors_tracking_start/stop`; `motors_slew_to/slew_and_track`; `slew_body` (peak-based MRES + chopper policy); `fine_correction_publish` (MRES 128 final correction); `motors_move_axis_authorize/renew/expire_check/invalidate`; `motors_motion_guide` (PulseGuide); `motors_state_snapshot`; the coordinator (`coordinator_finalize`, `motors_motion_task_run`). |
| `motors_step_generator.c` | Pure per-axis generator: `gen_axis_load_trajectory/load_velocity/guide/stop/step`; fractional accumulation; executed canonical accounting; limit clamping. |
| `motors_step_generator_hw.c` | GPTimer ISR + GPIO: `gen_hw_load_trajectory/load_velocity/guide/stop/stop_check_limit/stop_preserve_limit`; `gen_hw_enter_error/clear_error`; fault latch; DIR setup/hold; snapshot API. |
| `motors_admission.c` | Admission gate `s_stopping`, `motors_active_op`, `motors_slew_and_track_pending`; `motors_motion_admit`, `motors_guide_admit`. |
| `motors_curve.c` | Q28.36 trajectory planner `curve_plan_finite`, `curve_peak_velocity`, guide `curve_guide_*`; retained by MA09 (§18). |
| `motors_axis_units.c` | Degrees ↔ canonical steps (`motors_axis_deg_to_steps`); the single scale. |
| `motors_stop.c` / `motors_park.c` / `motors_reference.c` / `motors_limits.c` / `motors_power.c` / `motors_enter_error_state.c` / `motors_current_state.c` / `motors_is_slewing.c` | STOP/PARK barriers, SET_HOME, operational limits (NVS), power probe, ERROR latch, position refresh, slewing probe gate. |

### 1.3 TMC — `main/tmc/`

| File | Role |
|---|---|
| `tmc.h` | `tmc2209_hw_init/reinit/probe/set_microsteps/get_microsteps/set_chop_mode/get_chop_mode/is_initialized`; `TmcChopMode {STEALTH, SPREAD}`. |
| `tmc_driver.c` | `tmc_configure_drivers`; MRES↔register mapping (`128→1, 16→4, 8→5, …`); GCONF/IHOLD_IRUN/CHOPCONF/PWMCONF init; `tmc_microsteps`/`tmc_chop_mode` caches (written only after verified read-back). |
| `tmc_set_microsteps.c` | `tmc2209_set_microsteps` — read-modify-write CHOPCONF.MRES, verified; on partial failure invalidates `tmc_microsteps=0`. |
| `tmc_set_chop_mode.c` | `tmc2209_set_chop_mode` — read-modify-write GCONF.en_SpreadCycle (SPREAD-pin inversion), verified; on partial failure invalidates `tmc_microsteps=0`. |
| `tmc_probe.c` / `tmc_reinit.c` / `tmc_hw_init.c` / `tmc_uart.c` | Power probe; register re-init after power return; UART install. |

### 1.4 Proto — `main/proto/`

| File | Role |
|---|---|
| `proto_control.c` | `proto_handle_tracking`, `proto_handle_tracking_stop`, `proto_handle_move_axis` (wire id → authorization id, D30), `proto_handle_move_axis_renew` (combined per-axis outcomes). |
| `proto_action.c` | `proto_handle_slew_to`, `proto_handle_slew_and_track`, `proto_handle_pulse_guide`, `proto_handle_stop`, `proto_handle_set_home`, `proto_handle_park/unpark/reset`; idempotency admit/finish. |
| `proto_capabilities.c` | 16-field CAPS incl. `max_continuous_dps` (raw `mount_profile.max_continuous_dps`) and `max_manual_dps` = `proto_manual_dps_wire(motors_effective_manual_dps())`. |
| `proto_state.c` | 18-field STATE via `motors_state_snapshot`; `ra/dec_velocity_dps` = effective B+M+P (continuous) or signed cruise (slew). |
| `proto_config.c` | CONFIG_GET / CONFIG_LIMITS. |
| `proto_session.c` / `proto_dispatch.c` / `proto_csv.c` / `proto_frame.c` / `proto_line.c` | Boot/config identity, idempotency ring, CSV framing/parser, dispatch. |

### 1.5 Runtime / boot

- `runtime_setup.c:60` — `tmc2209_hw_init(MOTORS_MAX_MICROSTEPS)` boots both drivers at the
  finest allowed resolution (128) in StealthChop; each motion then selects its own MRES.
- `motors_init.c` — generator init, coordinator task, limits load, power-fault classification.

---

## 2. Current MRES and driver-mode selection mechanisms

### 2.1 Boot

`tmc2209_hw_init(MOTORS_MAX_MICROSTEPS)` → MRES 128, StealthChop, on both axes
(`runtime_setup.c:60`). This is the only resolution applied before a motion.

### 2.2 Continuous session (tracking + MoveAxis + PulseGuide)

- MRES is selected **once** per session from `mount_profile.continuous_mres_dps` (3.0 °/s for
  every profile) via `motors_microsteps_select()` in `motors_continuous_begin`
  (`motors_motion_task.c:352`) and `motors_continuous_start` (`:818`). It is fixed for the
  whole session (MRES-002); hot base/manual updates re-publish the effective velocity without
  touching MRES.
- Chopper is StealthChop, fixed for the session (`motors_continuous_begin:359`).
- Selected resolutions today: H300 **16**, BFT **8**, Monturita **128**
  (verified: `motors_microsteps_select(3.0)` and the `test_profile_contract.py`
  `continuous_mres` expectations).

### 2.3 Finite positioning (SLEW_TO / SLEW_AND_TRACK / HOME)

- MRES is selected from the **effective trajectory peak velocity** (`curve_peak_velocity`), not
  the cruise ceiling, in `slew_body` (`motors_motion_task.c:1028–1034`); the peak is common to
  both axes; the resolution is halved (128→…→2) until the definitive trajectory peak fits the
  budget (`:1044–1069`).
- Chopper follows the **displacement threshold**: SpreadCycle when
  `max(|displacement|) > mount_profile.slew.gentle_distance_deg` (8°), else StealthChop
  (`motors_motion_task.c:1010–1012`, `:1078–1079`). This is a speed-independent, distance-based
  chopper policy.

### 2.4 Final fine correction

`fine_correction_publish` (`motors_motion_task.c:201`) runs the residual between the primary
landing point and the definitive destination at **MRES 128 (quantum 2), StealthChop**, at
`min(0.9·budget-derived velocity, max_slew_dps)`.

### 2.5 Manual (MoveAxis)

- `motors_move_axis_authorize` (`motors_motion_task.c:494`) first enforces the functional ceiling
  `mount_profile.max_manual_dps` (2.0 °/s): a request above it is **rejected** (OUT_OF_RANGE),
  never clamped.
- Within an active session, the complete candidate is validated by `continuous_combinations_fit`
  (`:583–589`, `motors_continuous_apply:402`) against `max_continuous_dps` + the active MRES pulse
  budget; an inadmissible request is **rejected** (OUT_OF_RANGE). **There is no saturation today.**

### 2.6 PulseGuide

`motors_motion_guide` (`motors_motion_task.c:1509`) quantizes the correction to Q28.36, validates
the four reachable combinations against the active session MRES + `max_continuous_dps`
(`:1567–1574`), and **rejects** (OUT_OF_RANGE) if it does not fit — the guide velocity is never
saturated. Requires maintained tracking with no active manual component.

### 2.7 Effective manual capability (CAPS)

`motors_effective_manual_dps` (`motors_effective_manual.c:21`) derives
`min(max_manual_dps, max_continuous_dps, pulse-budget ceiling at the continuous MRES)`; with the
current profiles the binding constraint is the nominal 2.0 °/s manual ceiling (all three profiles
report 2.0 on the wire).

---

## 3. Proposed fixed-configuration ownership and representation

The MA09 objective replaces the runtime selection described in §2 with **three fixed,
profile-defined mechanical configurations**. This is an internal mechanical configuration of the
existing continuous/positioning machinery — not a new public mount state.

### 3.1 Proposed profile representation

Add six fields to `MountProfile` (`profiles.h`), mirroring `MA09_SPECIFICATION.md §3`:

```c
uint16_t fine_mres;       /* Fine MRES (StealthChop tracking)           */
double   fine_max_dps;    /* Fine maximum effective angular velocity    */
uint16_t dynamic_mres;    /* Dynamic MRES (StealthChop fast tracking)   */
double   dynamic_max_dps; /* Dynamic maximum effective angular velocity */
uint16_t slew_mres;       /* Slew MRES (SpreadCycle positioning)        */
double   slew_max_dps;    /* Slew maximum positioning velocity          */
```

Driver mode is derived directly from the configuration (Fine/Dynamic → StealthChop; Slew →
SpreadCycle); no chopper parameter is added.

### 3.2 Relationship to existing fields

- `max_continuous_dps` (2.5) becomes the **Dynamic ceiling** — `dynamic_max_dps` must equal it,
  or the field is re-verified to represent the same contract. The CAPS `max_continuous_dps`
  field continues to advertise the Dynamic ceiling unchanged.
- `continuous_mres_dps` (3.0) is **superseded** (it was only the runtime dimensioning reference).
  The proposed Dynamic MRES values (H300 16, BFT 8, Monturita 128) coincide with the current
  `motors_microsteps_select(3.0)` results, so the Dynamic resolution is unchanged from the
  ASTRO01 baseline for these profiles.
- `slew.gentle_distance_deg` (8°) is **superseded**: the Slew chopper is fixed SpreadCycle
  regardless of displacement.
- `max_manual_dps` (2.0) is **preserved** as the static manual-only capability. See §6 for the
  saturation interaction.
- `max_slew_dps` (6.0/4.0/10.0) is preserved as the finite-positioning velocity ceiling; it must
  equal `slew_max_dps` (the proposed values coincide).

### 3.3 Proposed internal session state

The minimum internal state needed to distinguish Fine and Dynamic is **one enum field** on the
continuous session (guarded by `motors_state_lock`, alongside `s_continuous_active` /
`s_continuous_maintained`), e.g.:

```c
typedef enum { CONTINUOUS_CONFIG_FINE = 0, CONTINUOUS_CONFIG_DYNAMIC = 1 } continuous_config_t;
static continuous_config_t s_continuous_config;   /* fine/dynamic of the active session */
```

Slew needs no persistent field: it is the finite-positioning phase selected by the operation
type (`slew_body`). The fine correction reuses `fine_mres`/StealthChop as a finite positioning
phase, not a session configuration.

No additional public state, scheduler, movement engine, hysteresis or periodic optimizer is
proposed (MA09 §20).

### 3.4 Where the three configurations are applied

| Config | Where selected/applied today | Where it would be applied |
|---|---|---|
| Fine | (new) | `motors_continuous_start` when the initial TRACKING candidate fits Fine; MRES = `fine_mres`, mode = StealthChop. |
| Dynamic | `motors_continuous_begin/start` via `continuous_mres_dps` | Same entry points, MRES = `dynamic_mres`, mode = StealthChop. |
| Slew | `slew_body` via `curve_peak_velocity` + `gentle_distance_deg` chopper | `slew_body`, MRES = `slew_mres`, mode = SpreadCycle. |

---

## 4. Per-profile pulse-budget verification

`f_STEP = |v| × R × MRES / θ`, budget `GEN_NORMAL_PULSE_HZ = 20 000 Hz`. Independent
double-precision calculation:

| Mount | R | θ (°) | Fine (0.26 °/s @ mres) | Dynamic (2.5 °/s @ mres) | Slew (max °/s @ mres) |
|---|---:|---:|---:|---:|---:|
| H300 | 300 | 0.9 | 11 093 Hz @ 128 | 13 333 Hz @ 16 | 16 000 Hz @ 8 (6.0 °/s) |
| BFT | 500 | 0.9 | 18 489 Hz @ 128 | 11 111 Hz @ 8 | 17 778 Hz @ 8 (4.0 °/s) |
| Monturita | 4 | 1.8 | 74 Hz @ 128 | 711 Hz @ 128 | 2 844 Hz @ 128 (10.0 °/s) |

All proposed values fit within the 20 000 Hz normal budget, with the largest headroom margin at
the Slew configuration (Monturita 2 844 Hz, ~14 % of budget). These values exactly match
`MA09_SPECIFICATION.md §3.2`.

Additional verification performed during CP0:

- **Supported MRES.** `fine_mres`/`slew_mres` ∈ {128, 8} and `dynamic_mres` ∈ {16, 8, 128} are all
  valid TMC2209 MRES register values (`tmc_microsteps_to_mres`, `tmc_driver.c:36`) and within
  `MOTORS_MIN_MICROSTEPS..MOTORS_MAX_MICROSTEPS` (2..128).
- **Dynamic ceiling headroom.** The pulse-budget ceiling at the Dynamic MRES is H300 3.75 °/s,
  BFT 4.5 °/s, Monturita 70.3 °/s — all above `dynamic_max_dps = 2.5`, so Dynamic admission is
  ceiling-bound (2.5 °/s), not pulse-bound.
- **Fine guiding headroom.** Fine `fine_max_dps = 0.2 °/s` is ~48× the sidereal base rate
  (0.00418 °/s), so the full approved normal-guiding range fits inside Fine in combination with
  base tracking with large margin (§10 of the MA09 spec).
- **Canonical compatibility.** See §5.

No value is applied or modified during CP0; these are the experimental starting points requiring
owner confirmation and physical validation.

---

## 5. Canonical position and final-correction feasibility

### 5.1 Canonical scale

`MOTORS_AXIS_CANONICAL_MICROSTEPS = 256` (independent of MRES). One emitted STEP advances
`256 / active_mres` canonical steps. Degrees per canonical step:

| Mount | deg / canonical step | Fine quantum (2 canonical steps) |
|---|---:|---:|
| H300 | 1.1719e-05 | 2.34e-05 ° |
| BFT | 7.0313e-06 | 1.41e-05 ° |
| Monturita | 1.7578e-03 | 3.52e-03 ° |

### 5.2 Final-position representability — no problem identified

- The proposed `fine_mres = 128` for **all three profiles** equals the current finest correction
  resolution (`MOTORS_MAX_MICROSTEPS`, quantum 2). The definitive destination is quantized on the
  finest grid (`fine_q = 256/128 = 2`, `motors_motion_task.c:1089–1093`), which is **unchanged**
  by MA09. Therefore destination representability and exact HOME behavior (REF02) are preserved
  exactly; MA09 does **not** reduce final-positioning precision.
- The proposed `slew_mres` (H300/BFT 8, Monturita 128) is **coarser** than the fine grid, so the
  primary positioning phase lands on a coarser grid and the existing fine correction removes the
  residual. This is exactly the current two-phase mechanism (`fine_correction_publish` +
  definitive verification, `motors_motion_task.c:201` and `:1793–1801`); no new short-movement
  mechanism is required.
- **Monturita caveat.** Its Fine and Slew MRES are both 128 (identical), so no fine correction is
  ever needed — the primary phase already lands on the finest grid. This is consistent with the
  current behavior (Monturita continuous MRES is already 128) and is not a representability
  problem, merely the degenerate "no residual" case.
- The odd-origin HOME rejection (`motors_motion_task.c:997–1002`) is unchanged and remains the
  exact-HOME guarantee.

---

## 6. Manual saturation and authorization (D-MA09-01 / D-MA09-02)

### 6.1 The proposed saturation rule (MA09 §9.2)

```
M_applied = clamp(M_requested, -L - B, L - B)
V = B + M_applied
```

with `L = fine_max_dps` or `dynamic_max_dps` (the active configuration ceiling) and `B` the
admitted base tracking velocity, applied independently per axis, plus the independent
manual-component safety ceiling (`max_manual_dps` = 2.0) still enforced.

### 6.2 Contract status — resolved by D-MA09-01 / D-MA09-02

Saturation **contradicted** D22 ("no clamp") and FUNC-004 ("never silently clamped") — a genuine
functional contract change. This is now **owner-resolved** by D-MA09-01/D-MA09-02 (recorded §0):
the independent manual ceiling rejection is preserved and only otherwise-valid requests are
saturated. The adopted contract is:

1. **Requests outside the independent manual ceiling** (`|M_requested| > max_manual_dps`, 2.0):
   remain **rejected** (OUT_OF_RANGE), never saturated. This preserves the D22/FUNC-004 rejection
   and the existing `mount_panel` MoveAxis over-ceiling behavior.
2. **Valid requests exceeding the active configuration capacity** (`|M_requested| ≤ 2.0` but
   `B + M_requested` outside `[-L, L]`): **saturate** to the available capacity.
3. **Nonzero request saturated to zero:** **cancel** that axis's manual component and
   **invalidate** its renewable authorization (D-MA09-02) — treated exactly like an explicit zero
   request; no retained zero-velocity authorization and no automatic restoration of the requested
   magnitude.
4. **Explicit zero-rate cancellation** (velocity 0): unchanged — cancels and invalidates the
   authorization, preserves the other axis, base and timed components.
5. **Authorization identity for saturated requests:** the originating MOVE_AXIS transaction id
   (D30), same 250 ms deadline; saturation does **not** extend the deadline.
6. **Renewal of saturated requests:** unchanged `MOVE_AXIS_RENEW` semantics; never changes
   velocity, never re-saturates, never restores the un-saturated component.
7. **Expiration during saturation:** `motors_move_axis_expire_check` removes the saturated manual
   component (→ base only); no automatic restoration.
8. **Base-velocity changes during saturation:** re-saturate the admitted manual component against
   the new capacity (keep the authorization); never reduce `B` to accommodate the manual
   component.
9. **Fine→Dynamic promotion with active manual authorization:** re-saturate against the Dynamic
   ceiling during promotion; preserve the authorization and deadline (§8).
10. **Independent axis authorization:** saturation is per-axis and independent.
11. **Existing mutual exclusion / cancellation:** preserved — a valid nonzero MoveAxis still
    cancels active PulseGuide components on both axes after validating the post-cancellation
    candidate; PulseGuide still requires no active manual component.

### 6.3 MOUNT v5 / Alpaca consequence of saturation (R01 — corrected)

See §9.7 for the corrected compatibility analysis. The essential correction: the existing
`mount_panel` tests reject magnitudes **above 2.0** (`2.01 / -2.01 / 3.0`), which remain rejected
under D-MA09-01 because the independent manual ceiling is preserved. Saturation only applies to
otherwise-valid (`≤ 2.0`) requests whose **Fine** capacity is exceeded — a new regime with no
existing gateway test. See §6.5 for the saturated-to-zero response/renewal consequence.

### 6.4 Explicit non-goals

- No retention of the historical requested velocity (no automatic restoration of a saturated
  component when capacity reappears).
- No change to rejected-operation preservation: an invalid (non-finite / out-of-ceiling / wrong
  state / active-op) request still leaves every prior component and authorization untouched.

### 6.5 Saturated-to-zero: MOUNT v5 response and renewal consequence (D-MA09-02)

A nonzero MOVE_AXIS request that saturates to an applied component of zero behaves, at the wire
level, exactly like an explicit zero request:

- **Response** `MOVE_AXIS → <id>,0` (OK). The request was otherwise valid, so it is admitted and
  answered OK; no new result code is introduced (MA09 §16 forbids protocol changes).
- **State** `move_axis_<axis>_active = false` (zero effective manual component) and
  `ra/dec_velocity_dps` reflect base (+ timed) only.
- **Renewal consequence.** The gateway `MoveAxis` returns the request id as the authorization id
  and stores it (`mount/motion_intent.go:16` `storeAuth`), but the firmware has already invalidated
  `s_auth[axis]`. The next `MOVE_AXIS_RENEW` (~100 ms) therefore answers `INVALID_AUTHORIZATION`
  (13); the gateway clears its stored id via compare-and-apply (`mount/motion_intent.go:61-74`) and
  never re-creates it. The net effect is a single self-correcting spurious renewal — no stuck
  authorization, no motion, no restoration. This is benign and does not require a gateway change.
- **Alpaca consequence.** Because `slewingState` derives `Slewing` from `move_axis_*_active`
  (`mount/state.go:17-22`), a saturated-to-zero MoveAxis de-asserts `Slewing` on that axis — a
  visible, correct consequence (no motion is actually running).

---

## 7. PulseGuide continuity assessment

### 7.1 Admission under fixed configurations

- PulseGuide **preserves the active configuration** and never promotes, changes MRES, changes
  driver mode, or establishes a session (`motors_motion_guide` already refuses while a discrete
  op is active and requires maintained tracking with no manual component).
- The four-combination admission (`continuous_combinations_fit`) must be evaluated against the
  **Fine** ceiling (`fine_max_dps`) and `fine_mres` when in Fine, and the **Dynamic** ceiling and
  `dynamic_mres` when in Dynamic.
- **Fine guiding capacity (R02 correction).** Fine 0.2 °/s admits *normal astronomical* guiding
  (sidereal-fraction rates, ≪ 0.2 °/s) with large margin, but does **not** admit the current
  gateway default guide rate (0.25 °/s) nor the full public guide-rate range (0–1 °/s) — see §7.4.
  A guide whose rate exceeds the active configuration's capacity is **rejected** (OUT_OF_RANGE)
  and the prior operation is preserved — no silent saturation of the timed correction (§10),
  because saturating would alter the requested angular correction.

### 7.2 TRACKING updates during guiding

A TRACKING base-velocity update while a timed correction is active must preserve the correction
and its remaining duration. In the current mechanism the timed correction is generator-owned and
survives a `motors_continuous_set_base` hot update (a velocity re-load does not clear the guide).
This is preserved under MA09 for updates that do not change configuration. A TRACKING update that
**does** require Fine→Dynamic while a timed correction is active is governed by D-MA09-03 (§7.3).

### 7.3 Promotion while a timed correction is active — D-MA09-03 (approved: non-destructive rejection)

**Owner decision (D-MA09-03, finalized).** When a TRACKING request requires Fine→Dynamic
promotion while **any** timed guiding component is active (either axis), the firmware performs an
**immediate, non-destructive rejection**:

- Reject the new TRACKING request **before** any side effect.
- Preserve the previously admitted tracking (base) velocities.
- Preserve the active PulseGuide corrections and their original deadlines.
- Preserve the existing continuous session (no termination).
- Preserve manual components and their existing authorization deadlines.
- Preserve MRES and driver configuration (no reconfiguration).
- Return the applicable existing rejection result (§7.3.1).
- Preserve canonical executed-position authority.

TRACKING updates that do **not** require promotion remain subject to the normal
configuration-specific admission/composition checks. STOP, LIMIT and FAULT retain their existing
precedence. A subsequent valid TRACKING request may promote once no timed guiding component
remains active; **no deferred promotion and no automatic promotion after guide completion** occur
— a new request is always required.

**Rationale (owner):** KISS and YAGNI; no demonstrated operational need for deferred promotion.
The earlier wait/deferred alternatives (investigated in CP0) are superseded and are not part of
the approved contract.

#### 7.3.1 Exact rejection result and gateway interpretation

- **Result code: `OUT_OF_RANGE` (10).** This is the existing rejection for a TRACKING candidate
  that exceeds the active configuration's capacity (`motors_continuous_apply` →
  `continuous_combinations_fit` → `MOTOR_ERR_OUT_OF_RANGE` → wire 10,
  `proto_internal.h:204`). A promotion-requiring candidate is, by definition, outside the current
  Fine admission domain; the active-guide condition is the reason promotion is refused rather than
  a distinct new code. (`INVALID_STATE` (11) is the alternative but is reserved for
  state-admission failures, not capacity.)
- **Gateway interpretation.** The gateway maps `OUT_OF_RANGE` to Alpaca `ErrInvalidValue` (1025)
  (`mountaplaca/errors.go:46-47`). `Mount.SetTracking`/`SetTrackingRate` return the error to the
  Alpaca caller and call `onSessionError`, which **only** tears down on `HANDSHAKE_REQUIRED`
  (`mount/mount.go:359-363`). An `OUT_OF_RANGE` rejection therefore does **not** disconnect, does
  **not** clear the authorization store, and does **not** cancel the existing tracking or guide —
  the firmware preserves the prior operation and the gateway merely surfaces an error to the
  caller. **No unintended cancellation of an existing tracking operation occurs.**

### 7.4 R02 — PulseGuide velocity requirements and Fine-ceiling compatibility

> **Resolved (D-MA09-04).** This section documents the CP0-R investigation that evaluated
> `fine_max_dps = 0.2`. The owner then resolved the Fine maximum as **0.26 °/s** (all three
> profiles, MRES 128 preserved). The trace below remains the authoritative PulseGuide velocity
> evidence; the numeric conclusion about `0.2` is superseded by the `0.26` decision in §0/§14.1.

#### 7.4.1 Complete gateway-to-firmware PulseGuide trace (read-only evidence)

| Attribute | Value | Source |
|---|---|---|
| Guide-rate **units** | **deg/s** (not sidereal fractions; documented "deg/s") | `mount/guide.go:46-48,58-61`, `mount/config.go:32-43` |
| Default guide rate | **0.25 deg/s** | `mount/config_file.go:12` (`defaultGuideRate = 0.25`), `mount/mount.go:172-173` |
| Accepted guide-rate range | **0 … 1 deg/s** inclusive (RA and DEC) | `mount/guide.go:48-49,60-61`, `config_file.go:86-90`, `mountaplaca/setters.go:190,218` |
| Sidereal→angular conversion | **None on the wire** — the stored rate is already deg/s | `guide_direction.go:27-57` (returns `±rateDps` directly) |
| Actual signed mechanical velocity over CDC | `±GuideRateRA` (East/West) or `±GuideRateDec` (North/South with geometry/pier-side sign), **deg/s** | `guide.go:34`, `guide_direction.go:28-53`, `mountproto/action.go:42-61` (`PULSE_GUIDE` field `velocity_dps`) |
| Duration units | **milliseconds**, 1 … 30 000 ms | `guide.go:13`, `PROTO01_SPECIFICATION.md §5.11` |
| Composition with base | Timed velocity offset superimposed on base: `V = B + P` (the four-combination D22 check) | firmware `motors_motion_guide`/`continuous_combinations_fit` |

The mechanical correction velocity actually transmitted is exactly the configured guide rate
(default 0.25, maximum 1.0) in deg/s, signed per the astronomical direction — there is no hidden
sidereal scaling and the duration is in milliseconds.

#### 7.4.2 Does Fine 0.2 °/s support the complete guiding contract?

During Fine tracking the admission requires `|B + P| ≤ fine_max_dps = 0.2` on the guided axis
(with base `B = 0.004178` °/s sidereal on RA, ~0 on DEC). The maximum admissible guide rate in
Fine is therefore ≈ **0.1958 °/s on RA** (0.2 − 0.00418) and 0.2 °/s on DEC. Three tiers:

| Tier | Guide rate | Fits Fine 0.2? |
|---|---|---|
| Normal astronomical guiding (0.1×–1× sidereal) | ~0.0004–0.0042 °/s | **Yes** (large margin) |
| Gateway **default** guide rate | **0.25 °/s** | **No** — `0.25 + 0.004 = 0.254 > 0.2` |
| Maximum public guide rate | **1.0 °/s** | **No** — `1.0 + 0.004 = 1.004 > 0.2` |

Additionally, the Fine **pulse budget** at MRES 128 caps the velocity ceiling itself: H300
0.469 °/s, BFT 0.281 °/s, Monturita 70.3 °/s (`GEN_NORMAL_PULSE_HZ / (R/θ × 128)`). So even a
raised `fine_max_dps` could not reach the 1.0 °/s public maximum on H300/BFT at MRES 128; the
default 0.25 °/s would need `fine_max_dps ≥ 0.254`, which is feasible on H300 (0.469) but leaves
thin margin on BFT (0.281).

**Conclusion.** The proposed `fine_max_dps = 0.2` satisfies **normal astronomical guiding**
(sidereal-fraction rates) with large margin, but does **not** satisfy the **current public
guide-rate contract** (default 0.25 °/s, range up to 1.0 °/s). A guider using the gateway default
would have its pulses rejected during Fine tracking. This is the precise "PulseGuide requirement"
verification that D-MA09-04 made conditional. It is an **unresolved decision** (see §14) and the
profile values are **not** confirmed until it is resolved.

#### 7.4.3 Alternatives (reported, not implemented)

1. **Raise `fine_max_dps`** toward the MRES-128 pulse-budget ceiling (H300 0.469, BFT 0.281,
   Monturita 70.3) — covers the 0.25 °/s default on H300/BFT but cannot cover the full 0–1 °/s
   range on H300/BFT, and trades away tracking smoothness margin at fine resolution.
2. **Document a Fine guide-rate bound** (≤ ~0.19 °/s) and require the operator to configure a
   guide rate within it — a functional regression versus the current single-configuration behavior
   (which admits guide rates up to 1.0 °/s at the 2.5 °/s continuous ceiling).
3. **Allow a high-rate guide to be rejected in Fine and rely on the gateway to use a Dynamic
   session for high-rate guiding** — but PulseGuide never promotes (D-MA09-01) and normal sidereal
   tracking selects Fine, so the gateway cannot reach Dynamic for guiding without an explicit
   fast-base request; this does not resolve the default-0.25 case.

Each alternative requires owner resolution; none is applied during CP0-R.

---

## 8. Fine-to-Dynamic promotion feasibility and risks

### 8.1 Existing safe-reconfiguration primitives

The architecture already provides the exact primitives MA09 §11 requires:

1. **Validate the complete candidate before side effects** — `continuous_combinations_fit`
   against the Dynamic MRES and ceiling (`motors_motion_task.c:325–350`).
2. **Prevent further STEP emission safely** — `gen_hw_stop()` (`motors_step_generator_hw.c:502`)
   cancels both axes, preserving an in-progress pulse for the ISR to finish.
3. **Establish a verified reconfiguration boundary** — `motors_wait_generator_rest()`
   (`motors_motion_task.c:52`) polls until `!running && !pulse_high` on both axes.
4. **Verify STEP outputs inactive** — `generator_at_rest()` reads `pulse_high == false`.
5. **Preserve executed canonical positions** — `gen_axis_stop` re-adopts `origin_q = executed`
   and never resets the `executed` counter, so the canonical position is preserved across stop +
   reconfiguration.
6. **Apply Dynamic MRES** — `motors_microsteps_apply(dynamic_mres)` (verified).
7. **Preserve StealthChop** — already StealthChop; `motors_chop_apply(TMC_CHOP_STEALTH)` is a
   no-op.
8. **Resume admitted velocities** — `motors_continuous_apply(base, manual)` re-loads open-ended
   velocities at the new quantum.

This is the same sequence `motors_continuous_start` (`motors_motion_task.c:818`) already performs
for a fresh session, so **promotion is feasible with the existing architecture** for the
base+manual case.

### 8.2 Promotion error analysis (R03 — corrected)

The total displacement/positioning error of a promotion is the **sum of four distinct terms**, and
**is not** bounded by one Dynamic microstep. Each term is analyzed separately; the canonical
executed position is never advanced for a pulse that was not physically emitted.

1. **Discarded fractional displacement** — the sub-quantum desired displacement (`pending_q` /
   `p`) that `gen_axis_stop` clears without emitting a pulse. This term **alone** is bounded by one
   Dynamic quantum (the generator only emits when `|desired − executed| ≥ quantum`; the dropped
   residual is strictly less than one pulse, i.e. `< 256/dynamic_mres` canonical steps, e.g. < 16
   on H300). It is dropped deliberately and is **not** accounted as executed position.
2. **Mechanical displacement not executed during the reconfiguration interval** — the tracking
   displacement the axis would have covered while STEP emission is stopped (the stop + rest-wait +
   UART MRES write + reload window). This term is **unbounded by the quantum** and scales with
   `base velocity × transition duration`. It must be measured (MA09 §11.2/§22), not assumed zero,
   and it is **not** accounted as executed position (the counters advance only on emitted pulses).
3. **Electrical-phase / rotor displacement associated with the MRES change** —
   `tmc2209_set_microsteps` rewrites CHOPCONF.MRES with the generator stopped. MRES-006 closed the
   MSCNT investigation with "no observable mechanical displacement" over 10 000 cycles but
   explicitly does **not** certify exactly-zero phase/rotor displacement. This term is currently
   **unquantified** and requires physical measurement.
4. **Authorization and timed-operation semantics** — the 250 ms manual-authorization deadline and
   any timed-correction duration must retain their **original** expiration across the transition:
   - Manual authorization deadlines are **not** restarted; a promotion must not restore an
     authorization that expired during the transition.
   - **Do not rely on the UART reconfiguration completing before an authorization expires**: the
     MRES write (read-modify-write + read-back with 30 ms retries, `tmc_set_microsteps.c`) can be
     slow; the expiry path (`motors_move_axis_expire_check`) must remain able to remove an expired
     manual component even while a promotion is in flight.
   - D-MA09-03 removes the timed-correction concern entirely for promotion: promotion is **rejected**
     while a timed correction is active, so a promotion never has to preserve or restart a guide.

**Existing synchronization primitives** available for a safe promotion: `gen_hw_stop` /
`motors_wait_generator_rest` (electrical+mathematical rest boundary), `motors_microsteps_apply`
(verified MRES switch), the control mutex (serializes promotion against STOP/PARK/CONFIG_LIMITS),
and `motors_state_lock` (atomic session/component/authorization reads). **Remaining physical
validation**: quantify terms 2 and 3 on the bench (transition interruption duration and
MRES-transition displacement) before adoption; neither is provable from host/CDC alone.

- **No downgrade.** A single internal field (`s_continuous_config`, §3.3) prevents Dynamic→Fine
  within a session; a legitimate new session (SLEW_AND_TRACK completion, or TRACKING from REST
  after TRACKING_STOP/STOP) may select Fine again.

### 8.3 Failure handling

If the MRES switch or the re-load fails after the motion was interrupted, the existing fault rules
apply: `motors_enter_hardware_fault` latches ERROR, clears the session, marks FAULT, and refuses
motion (`motors_microsteps_apply` already latches a fault on a failed switch). No speculative
rollback, scheduler or second engine is introduced.

### 8.4 Conclusion

Safe Fine→Dynamic promotion is **feasible with the existing architecture** for the base+manual
composition. The residual work is (a) a new internal configuration field and
selection/re-selection logic, (b) the D-MA09-03 rejection guard for promotion-while-guiding
(§7.3 — no new generator primitive is needed), and (c) physical measurement of the transition
displacement and interruption (R03 §8.2 terms 2 and 3). The timed-guide case is **resolved by
rejection** (D-MA09-03), so it is no longer a limitation to be engineered around.

---

## 9. MOUNT v5 and Alpaca compatibility assessment

### 9.1 Protocol surface — no wire change required

MA09 requires **no protocol revision and no wire change**. The firmware already receives everything
needed to distinguish base tracking (TRACKING), manual corrections (MOVE_AXIS), timed corrections
(PULSE_GUIDE), finite positioning (SLEW_TO) and composite positioning (SLEW_AND_TRACK), plus
renewal (MOVE_AXIS_RENEW). No Fine/Dynamic/MRES/driver-mode field is added to the gateway interface
(MA09 §16). Preserved: protocol version 5, seventeen active commands, sixteen-field CAPS, the CSV
grammar, result codes `0/1/2/3/4/10/11/12/13`, STATE layout, command identifiers.

### 9.2 CAPS `max_continuous_dps` and `max_manual_dps`

- **`max_continuous_dps`** continues to represent the **Dynamic ceiling** (`dynamic_max_dps`).
  Since the current value (2.5) already equals the proposed Dynamic ceiling and is
  firmware-owned, the field's meaning is preserved: "maximum admitted continuous velocity."
- **`max_manual_dps`** continues to represent the **static effective manual-only capability**
  (`motors_effective_manual_dps`). Under the fixed Dynamic configuration, the manual capability
  is bounded by `min(max_manual_dps, dynamic_max_dps, pulse-budget ceiling at dynamic_mres)`. With
  the proposed values this remains the nominal 2.0 °/s (the manual ceiling is binding), so the
  published value is unchanged. **No change to the field's static manual-only semantics is
  required** (MA09 §11).
- Fine is **not** exposed through CAPS (no genuine compatibility requirement identified).

### 9.3 STATE velocity fields

`ra/dec_velocity_dps` already report the admitted effective velocity `B + M + P`
(`motors_state_snapshot`, `motors_motion_task.c:1447–1451`). Under saturation, `M` becomes
`M_applied`, so the reported velocities automatically reflect the actual admitted (saturated)
manual component. This satisfies MA09 §16.2 "reported angular velocities must represent the
actual admitted effective velocities, including manual saturation." No wire change.

### 9.4 The one intentional semantic difference — manual saturation (R01 — corrected)

The observable semantic change is MoveAxis saturation of **otherwise-valid** (`|M| ≤ 2.0`)
requests when the active **Fine** configuration cannot accommodate `B + M`. This is a behavioral
change that:

- is invisible at the wire-syntax level (unchanged command, unchanged result code 0 for the
  saturated admission);
- does **not** affect the existing over-ceiling rejection path (`|M| > 2.0` remains `OUT_OF_RANGE`,
  preserved by D-MA09-01);
- does change the Alpaca-observable outcome for the Fine case: a `MoveAxis` that (in the current
  single-configuration firmware) would move at the requested rate now moves at the saturated rate,
  observable only through STATE `ra/dec_velocity_dps` and `move_axis_*_active` — the `MoveAxis`
  response is still OK.

Per MA09 §11 and §16.3, "unchanged wire syntax does not automatically establish unchanged
protocol semantics"; the reconciliation is that the firmware is the authority for mechanical
execution capacity and the applied (saturated) rate is reported through STATE, not echoed by
MoveAxis. This is a documented firmware behavior; it does **not** require a `mount_panel` code
change (the gateway already forwards verbatim and reads STATE), but it **is** a change to the
Alpaca "motion at the requested rate" expectation that must be surfaced in documentation. See
§9.7 for the corrected test-impact analysis.

### 9.5 Alpaca consumer assessment (from the authoritative contract + ADRs)

The following are read from the normative contract and ADRs; a concurrent read-only trace of the
Go consumers (`mount_panel/internal/mountproto`, `internal/mount`, `internal/mountaplaca`) was
performed for the specific call sites (see §9.6). Compatibility conclusions:

- **MoveAxis / CanMoveAxis.** The gateway sends `MOVE_AXIS {axis, velocity}` with the wire id as
  the authorization id, renews via `MOVE_AXIS_RENEW`, and filters the speed ladder using the
  firmware-reported `max_manual_dps`. It treats an out-of-range velocity as a firmware error.
  Under saturation, the gateway must not rely on a rejection to cap the joystick — the applied
  rate comes back through STATE. This is the compatibility point to reconcile (does any UI/speed
  preset depend on a rejection?).
- **Tracking / TrackingRate.** The gateway computes signed base velocities and sends `TRACKING`;
  it does not send a dimensioning value (the final MOUNT v5 implementation is firmware-owned
  dimensioning — `continuous_mres_dps` — superseding the D29 `max_expected_velocity_dps`
  description). Fixed-configuration selection is fully firmware-internal, so no gateway change is
  needed to select Fine/Dynamic.
- **PulseGuide.** Mapped directly to `PULSE_GUIDE`; no gateway change.
- **Slewing / AbortSlew.** `SLEW_TO`/`SLEW_AND_TRACK`/`STOP`; the slew speed is firmware-owned
  (`max_slew_dps`). Fixed Slew MRES/SpreadCycle is firmware-internal.
- **GOTO tracking preservation.** The gateway uses `SLEW_AND_TRACK` to preserve tracking across a
  GOTO; the continuous phase begins as a new session after positioning, so Fine may be selected
  again (MA09 §14) without violating the no-downgrade rule.
- **State interpretation.** The gateway reads `state`, `tracking_maintained`,
  `move_axis_*_active`, `pulse_guide_*_active`, `at_home`, `position_uncertain`,
  `positioning_completed`, `termination_reason`, `ra/dec_velocity_dps`; none of these change
  meaning under MA09.

**Conclusion.** No Alpaca compatibility blocker is identified for the fixed-configuration and
fixed-Slew parts of MA09. The manual saturation rule (D-MA09-01/D-MA09-02) is owner-approved; it
preserves the over-ceiling rejection path and only saturates otherwise-valid Fine requests, with
the applied rate reported through STATE. The one outstanding compatibility item is the **Fine
guide-rate capacity** (R02, §7.4), which is a firmware-side value decision, not a gateway change.

### 9.6 Go consumer call sites (read-only trace, exact references)

Package layout: `internal/mountproto` (CDC client), `internal/mount` (domain orchestration),
`internal/mountaplaca` (Alpaca `ITelescopeV4` handlers).

- **MoveAxis.** `putMoveAxis` (`mountaplaca/methods.go:127-146`) validates only `Axis ∈ {0,1}` and
  that `Rate` parses as float; it applies **no velocity cap**. `Mount.MoveAxis`
  (`mount/move_axis.go:14-37`) forwards the rate verbatim to `Client.MoveAxis`
  (`mountproto/control.go:41-59`); the only check is `f64` (rejects NaN/±Inf). The doc comment
  (`move_axis.go:10-11`) states the load-bearing assumption: *"The firmware rejects a rate beyond
  the MoveAxis functional ceiling (OUT_OF_RANGE)."* `OUT_OF_RANGE` (10) maps to Alpaca
  `ErrInvalidValue` (1025) via `mountaplaca/errors.go:46-47`. **No `moveAxisMaxDps` constant
  exists** (the only manual-rate constants are the gateway preset ladder `moveAxisPresets`,
  `mount/capabilities.go:6-12`, and the CAPS field `MaxManualDps`).
- **Tracking / TrackingRate / GOTO.** `Mount.SetTracking` (`mount/tracking.go:13-60`) issues
  `TRACKING`; `SetTrackingRate` (`tracking.go:74-100`) re-issues `TRACKING` as a hot base update.
  Rates are gateway-owned constants (`tracking_rates.go:15-31`; `siderealDps=0.004178074` in
  `geometry.go:268`). **GOTO sends a single `SLEW_AND_TRACK`** when tracking is maintained and a
  single `SLEW_TO` otherwise (`mount/slew.go:80-85`; same in `move_relative.go:33-37`) — never
  `SLEW_TO` then `TRACKING`, never a preliminary `TRACKING_STOP`.
- **PulseGuide.** `putPulseGuide` (`mountaplaca/methods.go:107-125`) → `Mount.PulseGuide`
  (`mount/guide.go:9-44`) → `Client.PulseGuide` (`mountproto/action.go:42-61`); direction→axis/sign
  via `guide_direction.go:27-57`; velocity is the gateway guide rate (default 0.25 °/s), not
  derived from CAPS.
- **AxisRates / CanMoveAxis.** `getAxisRates` (`mountaplaca/properties.go:235-256`) reports a
  single `[0, hi]` where `hi = MoveAxisMax() = Caps.MaxManualDps` (`mount/capabilities.go:35-41`)
  — the firmware CAPS field 15, not hardcoded and not `max_continuous_dps`. `getCanMoveAxis`
  (`mountaplaca/capabilities.go:99-121`) reports `true` iff `max_manual_dps > 0` and not ERROR.
- **Slewing / AbortSlew.** `slewingState` (`mount/state.go:17-22`) derives Slewing from
  `state == "slewing"` **or** either `move_axis_*_active` flag. `AbortSlew`
  (`mount/slew.go:116-189`): SLEWING → `STOP`; TRACKING with a guide → `abortPreservingTracking`
  (STOP + safety-check + re-TRACKING); TRACKING with manual → per-axis `MOVE_AXIS(axis, 0)`.
- **STATE interpretation.** `parseState` (`mountproto/state.go:45-72`) maps all 18 fields;
  `tracking_maintained` gates SlewAndTrack vs SlewTo and SetTracking/AbortSlew; `position_uncertain`,
  `power`, `operation_id`, `termination_reason` gate `abortPreservingTracking` (`slew.go:195-224`);
  `ra/dec_velocity_dps` are exposed to the UI/debug only, never used for admission.
- **MoveAxis renewal.** `mount/renewal.go`: cadence 100 ms (`renewal.go:12`), one combined
  `MOVE_AXIS_RENEW` in flight, session-bound; on `INVALID_AUTHORIZATION` (13) it clears only the
  axis whose stored id equals the sent id (`motion_intent.go:61-74`) — never re-creates or re-issues
  movement.
- **CAPS `max_continuous_dps` usage.** `MaxContinuousDps` is used **only** as a consistency bound
  in `parseCaps` (`mountproto/capabilities.go:84-91`): the CAPS response is **rejected as a
  protocol error** if `max_manual_dps > max_continuous_dps`. With the proposed values
  (`max_manual_dps = 2.0 ≤ dynamic_max_dps = 2.5`) this invariant holds; it constrains any future
  value change (see §9.7).

### 9.7 Manual saturation test/contract impact (R01 — corrected)

The read-only trace confirms the gateway relies on firmware **rejection** of over-ceiling MoveAxis
rates and maps `OUT_OF_RANGE` to Alpaca `ErrInvalidValue` (1025). The CP0 draft incorrectly claimed
this makes saturation break the gateway tests. **Correction** — the distinction R01 requires is
between the **independent manual admission ceiling** and the **active-configuration composition
ceiling**:

1. **Requests above the independent manual ceiling (2.0 °/s) remain rejected** (D-MA09-01). The
   gateway tests pin exactly this: `mount_panel/test/alpaca/man_test.go:231-247`
   (`TestMoveAxisRejectsOutOfRangeRate`, `2.01/-2.01/3.0` → 1025, "never silently clamped") and
   `man_test.go:249-271` (`TestMoveAxisRejectsOutOfRangeDuringSession`, a rejected `3.0` must not
   disturb an in-progress `1.0`). **These tests remain green** — saturation never applies to them
   because their magnitudes exceed 2.0.
2. **Only otherwise-valid requests (`≤ 2.0`) whose Fine capacity is exceeded are saturated.** In
   the **Dynamic** configuration the manual ceiling (2.0) sits below the Dynamic ceiling (2.5), so
   `B + M ≤ 2.004` always fits Dynamic for sidereal base — saturation is effectively a no-op there.
   Saturation is therefore a **Fine-only** observable, a new regime with **no existing
   `mount_panel` test**.
3. **CAPS magnitude tests stay green.** `test/cdc/client_test.go:43-44` and
   `test/alpaca/man_test.go:276-309` pin `max_manual_dps == 2.0`; under D-MA09-05 the derived value
   remains `min(2.0, dynamic_max_dps=2.5, pulse ceiling at dynamic_mres) = 2.0` for all three
   profiles. The `parseCaps` consistency bound (`max_manual_dps ≤ max_continuous_dps`,
   `mountproto/capabilities.go:84-91`) also holds.
4. **`slewingState` consequence** is correct, not a regression: a nonzero request saturated to
   zero (D-MA09-02) cancels the manual component, so `move_axis_*_active` becomes false and
   `Slewing` de-asserts — there is genuinely no motion. See §6.5.

**Corrected conclusion.** Manual saturation does **not** break any existing `mount_panel` test and
does **not** require a `mount_panel` change; CP3 is **not** blocked by the read-only restriction.
The one thing to reconcile is the Alpaca semantic "motion at the requested rate" versus the
Fine-only smaller applied rate (§9.4), which is a firmware-side documented behavior (applied rate
reported through STATE), not a gateway code change. The genuine remaining value decision is the
**Fine guide-rate capacity** (§7.4), also firmware-side.

---

## 10. Proposed incremental implementation plan

The MA09 sequence (§13) is sound; the only reordering candidate is merging CP4 (promotion) with
CP2 (initial selection) because selection and promotion share the internal configuration field
and the re-selection path. Recommended sequence:

| Checkpoint | Behavioral contract |
|---|---|
| **MA09-CP1** | Add the six fixed profile parameters + profile validation; retain current selection as the (unchanged) behavior; no behavioral change yet. |
| **MA09-CP2** | Initial configuration selection (Fine/Dynamic/Slew) and the fixed Slew MRES/SpreadCycle + Fine/Dynamic session MRES; no promotion yet (TRACKING updates to a coarser need are rejected). |
| **MA09-CP3** | Manual saturation + authorization semantics (§6), per the approved D-MA09-01/D-MA09-02. |
| **MA09-CP4** | Safe Fine→Dynamic promotion (§8) with the D-MA09-03 rejection guard while a timed correction is active (§7.3). |
| **MA09-CP5** | Final fine correction reuses `fine_mres`; verify exact HOME and destination representability. |
| **MA09-CP6** | Remove superseded runtime selection (peak-based slew MRES, `continuous_mres_dps`, `gentle_distance_deg` chopper threshold). |
| **MA09-CP7** | Complete regression + protocol compatibility validation (owner executes three-profile regression). |
| **MA09-CP8** | Experimental physical validation + owner acceptance. |

Each implementation checkpoint must carry: a defined behavioral contract, exact file scope,
preserved invariants, regression coverage, validation commands, and independent review + owner
acceptance. CP1's exact scope is §15. No transitional infrastructure is introduced; no later
checkpoint is implemented during CP0.

---

## 11. Existing test coverage and proposed regression additions

### 11.1 Existing coverage that verifies mechanisms superseded by MA09 (migration, not deletion)

| Test | What it protects | MA09 disposition |
|---|---|---|
| `test/host/test_microsteps_select.py` | The runtime selector (largest resolution fitting the budget). | **Migrate**: keep the pulse-budget predicate (`motors_microsteps_fits(_for)`) and the conservative ceiling; replace the "select largest" cases with fixed-config validation. The budget math remains necessary for profile validation and admission. |
| `test/host/test_peak_selection.py` | Peak-velocity-based slew MRES selection (`curve_peak_velocity`). | **Split**: `curve_peak_velocity` itself is retained (trajectory math), but its use for MRES selection is superseded. Keep the trajectory-math tests; drop/rewrite the "finer resolution for short slews" expectation. |
| `test/host/test_tracking_resolution.py`, `test_fw07_guide_mres.py`, `test_unified_tracking.py`, `test_tracking_start.py` | Firmware-owned continuous dimensioning from `continuous_mres_dps`; guide reuses session MRES. | **Migrate** to assert the fixed `dynamic_mres` (and `fine_mres`) instead of `motors_microsteps_select(continuous_mres_dps)`. |
| `test/host/test_profile_contract.py` (`continuous_mres`) | Current continuous MRES expectations (16/8/128). | **Replace** `continuous_mres`/`continuous_mres_dps` with the six fixed fields (Fine/Dynamic/Slew mres+dps). |
| `test/host/test_home_exact.py` (chopper vs `gentle_distance_deg`) | Short-HOME StealthChop vs long-HOME SpreadCycle. | **Migrate**: under MA09 Slew is always SpreadCycle; the short-HOME-keeps-StealthChop expectation is superseded (and the final fine correction is StealthChop). |
| `test/host/test_effective_manual.py` | Static manual capability = min(manual, continuous, budget at continuous MRES). | **Migrate**: budget term moves from "continuous MRES" to `dynamic_mres`; expected values unchanged (2.0). |
| `test/proto/test_move_axis_continuous.py` ("above 2.0 °/s inadmissible") | MoveAxis functional-ceiling rejection. | **Re-evaluate under CP3**: ceiling rejection stays, but "above continuous capacity" changes from reject to saturate. |

### 11.2 Proposed new regression coverage (per MA09 §21)

- **Fixed profile feasibility (math):** per-profile pulse budget for the three configs; supported
  MRES; Dynamic ≥ Fine; fine/slew canonical compatibility; conservative ceiling.
- **Admission (host lifecycle):** Fine from REST; Dynamic from REST; zero-base maintained; Dynamic
  standalone MoveAxis; Fine→Dynamic promotion; no downgrade; Fine after session termination;
  invalid TRACKING preserving motion; base-update-with-manual/timed.
- **Saturation (host + CDC):** the §6.3 cases — ceiling rejection, capacity saturation, zero
  saturation, cancellation, renewal, expiry, base-change re-saturation, per-axis independence.
- **Promotion safety:** STEP inactive during MRES change; canonical position preserved;
  authorization deadline preserved; no stale component restoration; failed MRES switch → FAULT;
  STOP/LIMIT/FAULT precedence.
- **Promotion-while-guiding rejection (D-MA09-03):** a promotion-requiring TRACKING is rejected
  (OUT_OF_RANGE) while either axis has an active timed correction; the rejection preserves the
  prior base velocities, the active guides and their deadlines, the manual components and their
  authorization deadlines, MRES/driver mode, and the session; no partial reconfiguration; a valid
  subsequent TRACKING promotes once no timed correction is active; no deferred promotion fires
  without a new request; STOP/LIMIT/FAULT retain precedence.
- **Finite positioning:** fixed Slew MRES + SpreadCycle; trapezoid/triangle; final fine
  correction; exact HOME; SLEW_AND_TRACK Fine/Dynamic continuation.

Per the incremental firmware test policy, the agent validates focused suites (H300 default); the
owner runs the complete three-profile regression at acceptance.

---

## 12. Superseded implementation mechanisms (removed in CP6)

1. `motors_microsteps_select` as a **runtime** selector for continuous and slew motions
   (`motors_continuous_begin/start`, `slew_body`). The pure pulse-budget predicate
   (`motors_microsteps_fits_for`) is retained for profile validation and admission.
2. `mount_profile.continuous_mres_dps` — the runtime continuous dimensioning reference.
3. Peak-velocity-based slew MRES selection (`slew_body` `curve_peak_velocity` → resolution); the
   trajectory peak itself is retained.
4. `mount_profile.slew.gentle_distance_deg` — the distance-based chopper threshold (Slew is fixed
   SpreadCycle).
5. Any residual velocity-based chopper selection (there is none beyond `gentle_distance_deg`).

**Retained** (§18): angular↔canonical conversion, trajectory planning, acceleration/deceleration,
STEP generation, fractional accumulation, velocity composition, manual saturation (new), pulse
budget verification, mechanical-limit enforcement, fine-positioning displacement, executed
position accounting.

---

## 13. Physical experimental baseline

ASTRO01 is functionally accepted but has **no certified quantitative physical baseline**
(`ASTRO01_CLOSURE_REPORT.md §11`). Before adopting MA09, prepare a reproducible comparison
methodology (prioritize H300 and BFT):

- **Tracking smoothness** and **PHD2 guiding RMS** (when available) — Fine vs Dynamic vs baseline.
- **Guiding effectiveness** and **PulseGuide response** at Fine MRES 128.
- **Finite-positioning repeatability** and **HOME accuracy** (exact-origin guarantee).
- **MRES-transition displacement** — measure physical displacement across the
  Fine→Dynamic promotion (the MSCNT/MRES-006 observation does not certify exactly-zero error).
- **Tracking interruption during promotion** — measure the stop/reconfigure gap and any lost
  tracking displacement.
- **Motor resonance** and **StealthChop stability** at Fine (low-speed) and Dynamic.
- **Thermal behavior** at the proposed currents (unchanged IRUN/IHOLD) across the configs.
- **Reliable operating velocity** per configuration.

No numerical acceptance tolerance is invented here; the measurement methods, instrumentation,
uncertainty and a reproducible baseline are future work (MA09 §22). The existing operational-limit
and mechanical-reference safety prerequisites (H300 `lim_H300` restoration, valid HOME,
position-certainty discipline) remain mandatory.

---

## 14. Decisions resolved vs. remaining owner decisions

### 14.1 Resolved (owner-approved, recorded §0)

- Manual saturation contract (D-MA09-01), including the preserved over-ceiling rejection.
- Nonzero-saturated-to-zero semantics (D-MA09-02): cancel + invalidate, no retained zero
  authorization.
- Promotion during an active timed correction (D-MA09-03): immediate non-destructive rejection with
  `OUT_OF_RANGE` (10).
- Fine maximum velocity (D-MA09-04): **0.26 °/s for all three profiles, MRES 128 preserved** —
  resolved by the owner (CP0-R final). The default 0.25 °/s guide rate fits Fine; the full 0–1 °/s
  range does not.
- CAPS static manual-only semantics derived from the Dynamic configuration (D-MA09-05).
- Fine/Dynamic/Slew remain internal; MOUNT v5 unchanged (D-MA09-06).
- Final positioning: Fine MRES 128 preserved (D-MA09-07).

### 14.2 Remaining owner decisions / conditional items

1. **ROADMAP synchronization.** The eventual `mount_panel/docs/ROADMAP.md` MA09 status update is
   deferred to the owner after the concurrent gateway work permits it (read-only during MA09).
2. **Cross-repository note (resolved, no action).** Per §9.7 the saturation change does **not**
   break `mount_panel` tests and does **not** require a `mount_panel` change; the Alpaca
   "motion-at-requested-rate" semantic difference is documented (§9.4) as firmware-owned behavior.

---

## 15. MA09-CP1 implemented file scope (actual)

CP1 is **behavior-preserving**: it introduces the fixed configuration definitions and their
validation, keeps the current runtime MRES/driver-mode selection active, and adds the
fixed-profile validation surface. It does not yet change selection, saturation, or promotion.

**Representation decision (DRY).** Four new fields were added; the Dynamic and Slew velocity
ceilings reuse the existing `max_continuous_dps` and `max_slew_dps` (single source of truth), so no
equivalent value is duplicated as an independent field:

```c
uint16_t fine_mres;      /* 128 (all profiles)                          */
float   fine_max_dps;    /* 0.26 °/s (all profiles)                     */
uint16_t dynamic_mres;   /* H300 16, BFT 8, Monturita 128               */
uint16_t slew_mres;      /* H300 8, BFT 8, Monturita 128                */
```

**Temporary legacy overlap (documented).** During CP1 the new `dynamic_mres` coexists with the
legacy runtime dimensioning field `continuous_mres_dps` (3.0 °/s), which still drives the active
continuous-MRES selection. `dynamic_mres` (H300 16, BFT 8, Monturita 128) numerically equals
`motors_microsteps_select(continuous_mres_dps)` today, so the two agree; `continuous_mres_dps` is
removed in **CP6** once the fixed configurations are selected at runtime (CP2–CP4). No permanent
compatibility alias is introduced.

**Files modified/added:**

1. `main/profiles/profiles.h` — added the four fixed-configuration fields with their ownership
   comment.
2. `main/profiles/profile_H300.c` / `profile_bft.c` / `profile_monturita.c` — added the four values
   per the approved experimental table (Fine MRES 128, Fine 0.26 °/s, Dynamic/Slew MRES).
3. `main/motors/motors_fixed_config.c` (new) — pure validation core
   `motors_fixed_config_validate_for(...)` (parameterized, host-testable) and
   `motors_fixed_config_validate()` (reads the live profile), reusing `motors_microsteps_fits_for`
   and `motors_steps_per_dps`.
4. `main/motors/motors_internal.h` — declared the two validation functions.
5. `main/motors/motors_init.c` — calls `motors_fixed_config_validate()` at startup and, on an
   infeasible profile, latches a **non-recoverable hardware fault**
   (`motors_enter_hardware_fault("invalid fixed motion configuration")` + `ESP_FAIL`) — the
   established initialization-fault path, not the recoverable power-loss `motors_enter_error_state`
   path (CP1-R R02).
6. `main/CMakeLists.txt` and `test/host/Makefile` — added `motors_fixed_config.c`.
7. `test/host/host_main.c` + `test/host/harness.py` — exposed the four fields and the validation
   core to the host suite.
8. `test/host/test_profile_contract.py` — extended `EXPECTED` with the four values + a
   `test_fixed_configurations_match_declared` assertion.
9. `test/host/test_fixed_config.py` (new) — per-profile pulse-budget and feasibility tests +
   synthetic rejection/boundary cases.

**Preserved invariants:** the current MRES/driver-mode selection behavior (CP1 makes no behavioral
change); REF02 canonical accounting; HOME exactness; MOUNT v5 wire surface; all existing result
codes and admission semantics; `max_manual_dps` static manual-only capability.

## 16. MA09-CP1 validation evidence

Focused host validation (the affected components only), H300 by default plus the BFT/Monturita
configuration contracts:

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE=H300` | clean compile (no warnings/errors) |
| `NRM_TEST_PROFILE=H300 python3 -m unittest test_profile_contract test_profile_validate test_fixed_config -v` | **29/29 OK** |
| `make -C test/host build NRM_TEST_PROFILE=bft` | clean compile |
| `NRM_TEST_PROFILE=bft python3 -m unittest test_profile_contract test_fixed_config -v` | **17/17 OK** |
| `make -C test/host build NRM_TEST_PROFILE=monturita` | clean compile |
| `NRM_TEST_PROFILE=monturita python3 -m unittest test_profile_contract test_fixed_config -v` | **17/17 OK** |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s . -v` (full host suite) | **344 OK, 1 legitimate skip** (unchanged operational behavior) |

Independent pulse-budget verification (matching the approved table): H300 Fine 11 093 Hz, BFT Fine
18 489 Hz (~92 % of the 20 000 Hz budget), Monturita Fine 74 Hz; Dynamic/Slew as approved. All three
profiles pass `motors_fixed_config_validate()` and the parameterized rejection/boundary cases.

### 16.1 CP1-R review corrections (applied)

- **R01 — independent mechanical-scale validation.** `motors_fixed_config_validate_for()` now
  requires `gear_ratio` and `full_step_deg` to be **individually** positive and finite before
  computing `steps_per_dps` (a negative/negative pair would otherwise yield a positive quotient and
  pass). The computed-scale check is retained and the existing `motors_steps_per_dps` /
  `motors_microsteps_fits_for` pulse-budget path is reused (no formula duplication). Regression:
  `test_mechanical_scale_inputs_validated_independently` (zero / negative / non-finite scale inputs
  and the negative/negative pair).
- **R02 — non-recoverable initialization failure.** The boot guard now uses
  `motors_enter_hardware_fault(...)` instead of `motors_enter_error_state()`. Verified safe before
  control/generator/motion-task initialization: every function on that fault path
  (`enter_error_locked` → `motors_admission_close`, `gen_hw_enter_error`,
  `motors_continuous_reset_locked`, `motors_mark_termination_reason_locked`) touches only
  statically-initialized state (`motors_state`, the spinlocks, `s_axis`, the session components), so
  no uninitialized resource is accessed. The latched hardware fault is never cleared by the
  power-restoration path (`motors_update_power` returns early on `motors_has_hardware_fault()`), so an
  invalid profile cannot become operational nor be recovered; it returns `ESP_FAIL` through the
  existing initialization-failure channel.

The ESP-IDF firmware build and the complete three-profile regression are the **owner's** acceptance
steps; the agent performed only the focused host compile and the directly relevant config tests
(incremental policy). `mount_panel` was not modified.

---

## 17. MA09 coverage audit (CP1-T)

Complete Host / PROTO requirements-to-tests traceability. The CP1-R production corrections are
accepted; this section is the outstanding comprehensive coverage audit. **"Current" means the CP1
behavior (unchanged runtime + fixed-config validation); "Planned" means a future checkpoint and is
not implemented.**

### 17.1 Complete test inventory

**Host harness (`test/host/`, production C with RTOS/GPTimer/GPIO/time/TMC mocked — 27 modules):**

| Module | Purpose | MA09 relevance |
|---|---|---|
| `test_curve_math.py` | Q28.36 curve/trajectory math (independent double oracle) | Retained trajectory math (MA09 §18); 31 cases |
| `test_step_generator.py` | per-axis generator (finite/velocity/guide/limits/faults) | Retained STEP generation; 24 cases |
| `test_microsteps_select.py` | runtime MRES selector + pulse-budget predicate | **Migrate CP6** (selector superseded; budget retained) |
| `test_peak_selection.py` | `curve_peak_velocity` + peak-based slew MRES | **Migrate CP6** (peak math retained, slew-MRES selection superseded) |
| `test_tracking_resolution.py` | continuous dimensioning from `continuous_mres_dps` | **Migrate CP2** (fixed `dynamic_mres`/`fine_mres`) |
| `test_fw07_guide_mres.py` | guide reuses session MRES | **Migrate CP2** (fixed session MRES) |
| `test_tracking_start.py` | unified TRACKING admission | Preserved; 14 cases |
| `test_unified_tracking.py` | continuous composition B/M/P + ceilings | Preserved + **CP3/CP4** additions; 25 cases |
| `test_move_axis_authorization.py` | renewable authorization D24/D30 | Preserved + **CP3** saturation cases; 31 cases |
| `test_move_axis_guide_interaction.py` | MoveAxis↔PulseGuide mutual exclusion | Preserved + **CP4** promotion-rejection cases; 25 cases |
| `test_effective_manual.py` | static manual capability (CAPS `max_manual_dps`) | Preserved + **CP2** `dynamic_mres` budget term |
| `test_fixed_config.py` | **fixed config validation + init-guard fault lifecycle (new, CP1)** | CP1 ✓ (12 cases: 10 validation + 2 fault-lifecycle) |
| `test_profile_contract.py` | independent profile values | CP1 ✓ (extended with fixed-config fields) |
| `test_profile_validate.py` | profile invariants | Preserved (12 cases; pre-existing fields) |
| `test_finite_positioning.py` | SLEW_TO/SLEW_AND_TRACK transitions + D18 | Preserved + **CP5** fixed-Slew cases; 22 cases |
| `test_slew_and_track.py` | composite + fine correction | Preserved + **CP5**; 19 cases |
| `test_slew_completion.py` | destination quantization + fine correction | Preserved + **CP5**; 9 cases |
| `test_fine_positioning.py` | generalized fine correction | Preserved + **CP5**; 11 cases |
| `test_home_exact.py` | exact HOME + chopper vs `gentle_distance_deg` | **Migrate CP5** (Slew always SpreadCycle); 11 cases |
| `test_control_operations.py` | TRACKING_STOP/STOP/PARK/UNPARK/SET_HOME/CONFIG_LIMITS | Preserved; 48 cases |
| `test_emission_delay.py` | recovery-ceiling fault | Preserved; 3 cases |
| `test_stop_barrier.py` | STOP rest barrier | Preserved; 1 case |

(Also `harness.py`, `host_main.c`, `host_gptimer.c`, `host_gpio.c`, `host_rtos.c`, `host_time.c`,
`tmc_stubs.c`, `host_internal.h` — fixtures/harness/stubs; `test_fixed_config.py` is new, the rest
pre-existing.)

**Protocol unit (`test/proto_unit/`, pure CSV, no hardware):**

| File | Scope | Cases |
|---|---|---|
| `test_proto.c` | framing, split, numeric grammar, text decode, writer | 124 checks |
| `test_dispatch.c` | result codes, handshake, idempotency, renewal, wire contract, dispatch | 141 checks |

**Protocol CDC (`test/proto/`, real hardware, capability-driven; the astronomical v2 modules are
deferred and excluded from collection):**

| Group | Modules | Commands covered |
|---|---|---|
| Mechanical (active) | `test_capabilities`, `test_state`, `test_val`, `test_csv`, `test_actions`, `test_trk`, `test_trk_preserve`, `test_stp`, `test_man`, `test_move_axis_continuous`, `test_gui`, `test_guide_effect`, `test_phd_calibration`, `test_prk`, `test_ref`, `test_limits`, `test_session`, `test_position_diagnostic`, `test_nvs_write` | CAPS/STATE/CONFIG, SLEW_TO, SLEW_AND_TRACK, TRACKING, TRACKING_STOP, MOVE_AXIS, MOVE_AXIS_RENEW, PULSE_GUIDE, STOP, SET_HOME, PARK, UNPARK, CONFIG_LIMITS |
| Deferred (excluded) | `test_cfg`, `test_got*`, `test_mer` | astronomy → gateway (D06/D07/D08/D34) |

### 17.2 Requirements traceability matrix

| Requirement / decision | Existing coverage (module.case) | Level | Status | Missing | CP | Acceptance |
|---|---|---|---|---|---|---|
| **D-MA09-01** manual saturation (ceiling reject + Fine/Dynamic saturate) | `test_move_axis_authorization` `test_ceiling_*` (reject), `test_unified_tracking` `test_reject_*_exceeding_capacity` (current reject) | Host + CDC | **Planned** | saturation of otherwise-valid Fine requests; base-preservation; per-axis | CP3 | saturated `M_applied = clamp(...)`, ceiling rejection preserved, no promotion |
| **D-MA09-02** saturated-to-zero → cancel+invalidate | (none) | — | **Planned** | cancel + invalidate, no retained zero auth, no auto-restore | CP3 | response OK, auth cleared, no restoration |
| **D-MA09-03** promotion-while-guiding rejected OUT_OF_RANGE | `test_move_axis_guide_interaction` (guide/MoveAxis exclusion, current), `test_tracking_start` `test_rejected_update_preserves_*` | Host | **Planned** | promotion-requiring TRACKING rejected while timed active; session/guide/manual preserved; subsequent promote | CP4 | non-destructive rejection, no partial reconfigure |
| **D-MA09-04** Fine 0.26 / MRES 128 | `test_profile_contract` `test_fixed_configurations_match_declared`, `test_fixed_config` `test_budget_boundary`/`test_compiled_profile_fixed_config_valid` | Host | **Current ✓** | — | CP1 | exact values all 3 profiles |
| **D-MA09-05** CAPS static manual-only | `test_effective_manual`, `test_capabilities` (`test_capabilities_speed_ceilings`), `test_dispatch` `test_manual_dps_wire` | Host + PROTO | **Current ✓** | (re-derive at `dynamic_mres` in CP2) | CP1 | `max_manual_dps` = min(manual, Dynamic, budget) |
| **D-MA09-06** internal configs, MOUNT v5 unchanged | `test_dispatch` `test_wire_contract`/`test_retired_id_7_rejected`, `test_capabilities`, `test_state` | PROTO | **Current ✓** | — | CP1 | 17 commands, 16 CAPS fields, arity/grammar |
| **D-MA09-07** Fine MRES 128 / representability / exact HOME | `test_fixed_config` `test_fine_must_be_finest_resolution`, `test_home_exact`, `test_fine_positioning`, `test_slew_completion` | Host | **Current ✓** | — | CP1 | finest grid preserved |
| Fixed-config validation (supported MRES, scale, velocity, budget, consistency) | `test_fixed_config` (10 cases) | Host | **Current ✓** | — | CP1 | all rejection/boundary cases |
| Invalid compiled config prevents init | (validator rejects) | Host | **Partial** | the `motors_init()` guard wiring is not host-exercised (§17.3) | CP1 | init returns ESP_FAIL + latches fault (owner build/boot) |
| Permanent fault latching | `test_fixed_config` `test_hardware_fault_latches_permanently` (new) | Host | **Current ✓** | — | CP1 | fault latched, re-assert no-op |
| No recovery via power restoration | `test_fixed_config` `test_hardware_fault_not_recovered_by_power_restoration` (new) | Host | **Current ✓** | — | CP1 | power return keeps ERROR + fault |
| Preserve current runtime + CAPS/MOUNT v5 | full host suite + proto_unit + proto CDC (mechanical) | Host + PROTO | **Current ✓** | — | CP1 | green suites |

**Future checkpoints (planned, not implemented):** CP2 initial selection is now **implemented**
(§18); the CP2 test migrations (`test_tracking_resolution`/`test_fw07_guide_mres`) are done. CP3
(saturation) → `test_move_axis_authorization`/`test_unified_tracking`/`test_move_axis_continuous`
saturation cases; CP4 (promotion) → `test_move_axis_guide_interaction` promotion-rejection cases; CP5
(final fine correction + fixed Slew) → `test_home_exact` chopper migration,
`test_finite_positioning`/`test_slew_and_track`/`test_slew_completion` fixed-Slew cases; CP6
(superseded removal) → delete/rewrite `test_microsteps_select`/`test_peak_selection` (the peak-based
slew-MRES selection) and the `continuous_mres_dps` dimensioning cases.

### 17.3 CP1-specific coverage and the initialization-failure lifecycle

- **What is directly tested:** the pure validator (`motors_fixed_config_validate_for/_validate`) and,
  new in CP1-T, the fault lifecycle the guard relies on — `FixedConfigInitGuardTests` exercises the
  production `motors_enter_hardware_fault` / `motors_update_power` to prove (1) the fault latch is
  permanent and (2) a latched hardware fault is **not** cleared by power restoration (R02).
- **Precise limitation:** the `motors_init()` guard wiring (`if (!motors_fixed_config_validate())
  { motors_enter_hardware_fault(...); return ESP_FAIL; }`) is **not** exercised by the host harness,
  because `motors_init.c` is excluded from the host build — it defines `motors_state` and
  `motors_state_lock`, which `host_main.c` redefines for the mock environment, and it initialises
  limits (NVS) and the real generator. Compiling it in would require removing those globals from the
  harness and adapting the NVS/generator init to the mocks — disproportionate infrastructure for a
  3-line guard whose two components (validator + fault mechanism) are independently tested.
- **Alternative validation:** the guard is verified by (a) the independent code review of the 3-line
  wiring, (b) the ESP-IDF build and boot of a valid profile at the owner's acceptance step, and (c)
  the component-level tests here. No dedicated throwaway invalid-profile host build is introduced.

### 17.4 PROTO audit (seventeen MOUNT v5 commands)

Covered by `proto_unit` (framing/parser/handshake/idempotency/result codes/wire contract) and the
mechanical CDC subset. `test_dispatch.c` `test_wire_contract` pins every command's arity/result; the
CDC modules pin semantics. **No PROTO test change is necessary for CP1**: the wire surface, grammar,
result codes, CAPS (16 fields), STATE (18 fields) and command catalog are unchanged, and the
fixed-configuration fields are firmware-internal (not on the wire). Changes arise only in CP2–CP6
(MoveAxis saturation semantics in CP3, and the effective-velocity reporting already exercised by
`test_state`/`test_trk`/`test_man`). No artificial PROTO diff is introduced.

### 17.5 Validation results (CP1-T)

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE=H300` | clean |
| `NRM_TEST_PROFILE=H300 python3 -m unittest test_profile_contract test_profile_validate test_fixed_config` | **31/31 OK** |
| `NRM_TEST_PROFILE=bft python3 -m unittest test_profile_contract test_fixed_config` | **19/19 OK** |
| `NRM_TEST_PROFILE=monturita python3 -m unittest test_profile_contract test_fixed_config` | **19/19 OK** |
| `make -C test test-proto` (proto_unit + client checks) | `test_proto` **124 checks, 0 failures**; `test_dispatch` **141 checks, 0 failures**; client **17 OK** |

The full H300 host regression (**344 OK, 1 skip**) was run **before** CP1-R; it has not been rerun
after CP1-R (only the focused config tests above were rerun, per the incremental policy). The
owner's acceptance runs the complete three-profile Host regression, the complete PROTO regression
and the three ESP-IDF builds.

### 17.6 Remaining coverage limitations

- The `motors_init()` guard wiring (§17.3) is not host-exercised; definitive validation is the
  ESP-IDF build + boot (owner step) plus code review.
- The 250 ms / 100 ms MoveAxis authorization timing and the 2.5 °/s continuous ceiling remain
  accepted-but-not-proven values (unchanged from ASTRO01).
- No quantitative physical baseline (tracking smoothness, guiding RMS, MRES-transition displacement)
  exists; MA09 §22 physical validation is future work.
- Future-checkpoint scenarios (saturation, promotion, fixed-Slew) are **planned, not implemented** and
  must not be counted as present coverage.

---

## 18. MA09-CP2 — initial Fine/Dynamic configuration selection

CP1, CP1-R and CP1-T are owner-accepted; the owner confirms the complete Host regressions
(H300/BFT/Monturita), the complete PROTO regression and the three ESP-IDF builds passed. CP2
activates the fixed Fine/Dynamic configuration selection for **initial** continuous-session
establishment; promotion (CP4), saturation (CP3) and fixed Slew (CP5) remain unimplemented.

### 18.1 Implementation decisions

- **Configuration identity** is explicit (`continuous_config_t { FINE, DYNAMIC }`, `motors_internal.h`),
  stored on the session (`s_continuous_config`, guarded by `motors_state_lock`). It is **not** inferred
  from MRES alone (Monturita has identical Fine/Dynamic MRES but different ceilings).
- **MRES and ceiling per configuration** via `continuous_config_mres()` / `continuous_config_ceiling()`;
  the Dynamic ceiling reuses `max_continuous_dps` (single source of truth).
- **Selection (initial):** in `motors_continuous_start`, a maintained (TRACKING) session selects Fine
  when both axes' base velocities fit Fine, else Dynamic when they fit Dynamic, else `OUT_OF_RANGE`; a
  MoveAxis-initiated session always selects Dynamic. The complete (base+manual) candidate is validated
  against the selected configuration before any side effect.
- **Fixed application:** `motors_continuous_begin(maintained, config)` applies the configuration's MRES
  and StealthChop; `continuous_combinations_fit` now takes the configuration ceiling.
- **Admission under the active configuration:** `motors_continuous_apply`, `motors_move_axis_authorize`
  and `motors_motion_guide` validate against the active session's ceiling (Fine 0.26 or Dynamic 2.5).
- **No promotion, no downgrade.** A TRACKING update requiring Dynamic from a Fine session is rejected
  (`OUT_OF_RANGE`, session preserved) — the documented interim behavior until CP4. A Dynamic session
  stays Dynamic even when the base drops to a Fine-compatible rate.

### 18.2 Preserved contracts

Canonical executed-position accounting, REF02 representability and exact HOME, limits, renewable
authorization/expiry, timed-guide duration, STOP/PARK/LIMIT/FAULT precedence, position-uncertainty
handling, rejected-operation preservation, MOUNT v5 (17 commands, 16-field CAPS, grammar, result
codes, STATE), and the static `max_manual_dps` Dynamic manual-only capability are unchanged.

### 18.3 Test migrations

- `test_unified_tracking.py` — the composition tests now target **Dynamic** (via the new
  `host_continuous_begin_dynamic` test entry); `_begin()` re-targeted to Dynamic.
- `test_tracking_resolution.py` — rewritten from "continuous_mres_dps dimensioning" to
  Fine/Dynamic selection (Fine for ordinary rates, Dynamic for a fast base, budget re-checked at the
  Fine ceiling); the rejected-guide case now uses a ceiling-exceeding offset.
- `test_fw07_guide_mres.py` — TRACKING(0,0) now asserts Fine, with Fine-compatible guide/manual values.
- `test_move_axis_authorization.py` — two maintained-session tests now establish Dynamic.
- **New `test_config_selection.py`** — 15 cases covering Fine/Dynamic selection, exact boundaries,
  both-axis / one-axis, exceeding-Dynamic rejection, standalone MoveAxis→Dynamic, StealthChop in both
  configurations, no-downgrade and the interim promotion-rejection.

### 18.4 Validation results

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE=H300` | clean |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s . -v` (full host) | **363 OK** |
| `NRM_TEST_PROFILE=bft python3 -m unittest test_config_selection test_profile_contract test_fixed_config test_tracking_resolution test_fw07_guide_mres` | **43 OK** |
| `NRM_TEST_PROFILE=monturita …` (same set) | **43 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

`mount_panel` was not modified.

---

## 19. MA09-CP2-R — coverage completion and review corrections

No production change was required by CP2-R; it completes the outstanding coverage and the CDC
expectation audit. Disposition of R01–R04:

### 19.1 R01 — explicit default PulseGuide compatibility (implemented)

**New `test/host/test_pulse_guide_fine.py`** (9 cases) verifies, through the production
`motors_motion_guide` path inside a Fine session, that a **0.25 deg/s** guide composes with a
±sidereal base inside Fine (never saturated, full duration, displacement `(base+guide)×T`), that a
guide composing over the Fine ceiling (0.26 and 1.0) is rejected non-destructively, and that
simultaneous guides on both axes compose independently. Expected composed velocities are independent
literals (`+0.254178`, `-0.245822`, etc.) from the approved specification.

### 19.2 R02 — configuration lifecycle coverage (implemented)

**`test_config_selection.py` extended** (+8 cases): STOP terminating Fine/Dynamic resets the
configuration identity; a new session selects independently after STOP; TRACKING updates within Fine
preserve MRES and apply the base; TRACKING updates within Dynamic preserve the configuration;
`test_rejected_promotion_preserves_admitted_base_velocity` verifies the actual admitted velocity (not
only the identity); SLEW_AND_TRACK selects Fine (sidereal) and Dynamic (fast). Reused where existing
coverage already asserts the rule (canonical position, STOP barrier, config-failure reset).

### 19.3 R03 — CDC expectation audit (documented + migrated, pending owner execution)

Affected by CP2 because ordinary tracking now selects Fine (ceiling 0.26), so guide corrections above
0.26 are rejected:

| CDC module | Change |
|---|---|
| `test_gui.py` | guide velocity 0.5 → `GUIDE_DPS = 0.2`; added `test_guide_above_fine_ceiling_rejected` (0.3); kept 3.0 rejection |
| `test_guide_effect.py` | `GUIDE_VELOCITY` 0.5 → 0.2, magnitude duration 500→2000 ms |
| `test_phd_calibration.py` | `GUIDE_VELOCITY` 0.5 → 0.2, `PULSE_MS` 500→1000 ms |
| `test_trk_preserve.py` | guide 0.5 → `GUIDE_DPS = 0.2` (MoveAxis velocities unchanged) |

`test_man.py` / `test_move_axis_continuous.py` (MoveAxis→Dynamic, manual ceiling 2.0 preserved) and
`test_trk.py` (displacement in degrees, MRES off-wire) are unaffected. `proto_unit` needs **no change**
(the wire surface is unchanged). These CDC changes are prepared but not executed (hardware); the owner
runs the CDC suite.

### 19.4 R04 — documentation consistency (this section)

The matrix (§17.2) and §18 are updated with exact modules/cases. The historical CP0 pulse-budget
calculations using **0.2 deg/s** are retained only as the superseded CP0-R investigation (§7.4.2,
explicitly marked "Resolved"); the **current approved Fine ceiling is 0.26 deg/s** (§3.1, §4, §18).

### 19.5 Validation results (CP2-R)

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_pulse_guide_fine test_config_selection` | **32 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **380 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

The full H300 host suite was re-run after CP2-R (result below). The owner's acceptance runs the
complete three-profile Host regression, the complete PROTO regression, the CDC suite and the three
ESP-IDF builds.

---

## 20. MA09-CP2-R2 — final regression corrections

No production change. Disposition:

### 20.1 R01 — CDC MoveAxis expectations

`test_trk_preserve.py` established Fine tracking then requested MoveAxis velocities (0.5/0.3) above
the Fine ceiling, which CP2 rejects (no saturation). Migrated to a shared `MANUAL_DPS = 0.2`
(Fine-compatible); `test_limits.py` (MoveAxis from REST → Dynamic) and `test_prk.py` (parked
rejection) are unaffected. Added explicit rejection coverage:
`test_move_axis_guide_interaction.py::test_moveaxis_exceeding_fine_ceiling_preserves_guide` (Host,
manual 0.3 > Fine ceiling rejected, active timed correction + Fine config preserved) and
`test_trk_preserve.py::test_manual_exceeding_fine_rejected_preserves_guide` (CDC, `OUT_OF_RANGE`,
guide preserved) — both marked for migration to CP3 saturation semantics.

### 20.2 R02 — complete PulseGuide Host assertions

`test_pulse_guide_fine.py` extended: the four sign combinations now cover **both** axes with a
nonzero DEC base; rejection asserts the **admitted base velocity** is unchanged; a new
`test_rejected_replacement_preserves_active_guide` proves a rejected replacement preserves the
previously active correction; `test_guide_duration_preserved` measures the correction duration on the
host's **virtual clock** (`host_time_now_us()`), independently of the displacement assertion.

### 20.3 R03 — traceability and validation

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_pulse_guide_fine test_move_axis_guide_interaction test_config_selection test_fixed_config` | **74 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **385 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

The full H300 host suite re-run result is recorded below. CDC tests remain owner-executed.

---

## 21. MA09-CP3 — manual velocity saturation

CP2, CP2-R and CP2-R2 are owner-accepted; the owner confirms the complete Host regressions
(H300/BFT/Monturita), the complete PROTO regression and the three ESP-IDF builds passed.

### 21.1 Implementation and ownership

- `manual_saturate(requested, base, ceiling)` — the approved `M_applied = clamp(M_requested, -L - B,
  L - B)` (D-MA09-01), magnitude never increased.
- `motors_move_axis_authorize` within-session branch **saturates** the new manual component (replacing
  the CP2 rejection); the independent manual ceiling (2.0) rejection and the standalone-MoveAxis →
  Dynamic selection are preserved.
- `motors_continuous_set_base` **re-saturates** the already-applied manual against the new base on
  TRACKING updates, never restoring an earlier unsaturated value; a base exceeding the active ceiling
  is still rejected (promotion is CP4).
- **Saturation to zero** (D-MA09-02): a nonzero request whose direction has no remaining capacity
  cancels that axis's manual component and invalidates its authorization, behaving as an explicit zero
  (no guide cancellation, no automatic restoration).

### 21.2 Authorization, TRACKING and PulseGuide

- Saturated movement establishes the renewable authorization with the originating id; renewal extends
  the deadline without re-applying the unsaturated velocity; base updates preserve the original
  deadline; saturation-to-zero invalidates the authorization.
- A valid nonzero MoveAxis (saturated or not) still cancels active guides; a rejected manual (above the
  independent ceiling) preserves the guides; saturation-to-zero preserves other-axis guides. PulseGuide
  is never saturated and never promotes.
- MOUNT v5 and the static `max_manual_dps` Dynamic manual-only capability are unchanged; STATE reports
  the admitted (saturated) effective velocity.

### 21.3 Test migrations and additions

- `test_move_axis_guide_interaction.py` — two CP2 rejection tests migrated to saturation
  (`test_moveaxis_saturated_when_base_plus_manual_exceeds_ceiling`, `test_moveaxis_saturated_to_fine_ceiling`).
- `test_tracking_start.py` — `test_rejects_individually_valid_base_over_combined_limit` migrated to
  `test_base_update_saturates_existing_manual`.
- `test_trk_preserve.py` (CDC) — `test_manual_above_fine_ceiling_saturated` (migrated) + new
  `test_manual_above_independent_ceiling_rejected_preserves_guide` (rejection preserved).
- **New `test_saturation.py`** — 26 cases across the six §12 categories (admission/saturation,
  saturation-to-zero, renewal, tracking updates, PulseGuide interaction, safety).

### 21.4 Validation results

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_saturation test_move_axis_guide_interaction test_tracking_start test_config_selection test_pulse_guide_fine` | **103 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **411 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

CDC tests remain owner-executed. `mount_panel` was not modified.

---

## 22. MA09-CP3-R — admission atomicity and numerical corrections

No production architecture change; three ordering/numerical corrections.

### 22.1 R01 — rejected-operation preservation ordering (fixed)

`motors_continuous_set_base` now calls `motors_continuous_apply` **before** any authorization change,
and invalidates a saturated-to-zero authorization only after a successful admission. A TRACKING
update that saturates one axis to zero but is rejected on the other axis (promotion, timed
correction, etc.) now preserves every authorization id and its original deadline, plus the admitted
base, manual and timed components.

### 22.2 R02 — floating-point saturation boundary (fixed)

`manual_saturate` computes its interval bounds in **double** and walks the outward-rounded float
result back into the admissible interval with `nextafterf`, so the returned manual stays inside the
ceiling when the double-precision `continuous_combinations_fit` re-evaluates `base + manual`. No
ceiling increase, no admission epsilon, no validator relaxation.

### 22.3 R03 — guide cancellation guarded by validation (fixed)

`motors_move_axis_authorize` re-validates the complete post-cancellation saturated candidate with
`continuous_combinations_fit` **before** `gen_hw_guide_cancel_all()`, so an inadmissible candidate
never cancels an active timed correction.

### 22.4 R05 — gateway renewal compatibility (verified read-only)

A nonzero MoveAxis that saturates to zero returns OK and creates no renewable authorization. The
gateway stores the returned id, the next `MOVE_AXIS_RENEW` answers `INVALID_AUTHORIZATION` (13), and
`applyRenewalOutcome` (`mount/motion_intent.go:61-74`) clears only the matching stored id via
compare-and-apply — never re-creating movement, never terminating maintained tracking, never
disconnecting. `renew` (`mount/renewal.go:96-117`) skips when both ids are 0 and only invalidates the
session on `handshake_required`. **No incompatibility** with the approved cancellation semantics.

### 22.5 Regression additions

`test_saturation.py` extended (+8): R01 ordering (RA/DEC saturation-to-zero with a rejected other
axis, timed-correction rejection, renewal-after-rejection) and R02 numerical boundaries (base
0.004178/0.05/0.1 ±, both directions, Fine/Dynamic, exact/adjacent boundaries, TRACKING re-saturation).

### 22.6 Validation results

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_saturation test_move_axis_guide_interaction test_tracking_start` | **75 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **419 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

(The full H300 host-suite re-run count is recorded below.)

---

## 23. MA09-CP4 — safe Fine-to-Dynamic promotion

CP3 and CP3-R are owner-accepted; the owner confirms the complete Host regressions
(H300/BFT/Monturita), the complete PROTO regression and the three ESP-IDF builds passed.

### 23.1 Implementation

- **`motors_continuous_promote(base_ra, base_dec)`** (static): validates the complete Dynamic
  candidate before any side effect, rejects if a timed correction is active (D-MA09-03), re-saturates
  the applied manual against Dynamic (never restoring a saturated magnitude), quiesces the generator
  **only when the MRES changes** (Monturita promotes logically without electrical reconfiguration),
  applies the Dynamic MRES via the existing driver path, marks the session Dynamic under an atomic
  validity re-check, and resumes through `motors_continuous_apply`. StealthChop is preserved; the
  executed canonical position is preserved (`gen_axis_stop` re-adopts `origin = executed`); the
  sub-quantum fractional residual is dropped (the documented transition interruption).
- **`motors_tracking_start`** triggers promotion only when the base no longer fits Fine (and fits
  Dynamic, already guaranteed by `tracking_params_valid`); manual composition pressure alone never
  promotes; MoveAxis/PulseGuide never promote; Dynamic never downgrades.

### 23.2 Test migrations and additions

- `test_config_selection.py` — the two interim CP2/CP3 rejection tests migrated to
  `test_fine_to_dynamic_promotion` / `test_promotion_applies_admitted_base_velocity`.
- `test_saturation.py` — `test_promotion_requiring_update_still_rejected` renamed to
  `test_set_base_rejects_base_exceeding_ceiling` (the low-level setter still rejects base > ceiling;
  promotion is a TRACKING-level concern).
- **New `test_promotion.py`** — 19 cases across eligibility, configuration application, canonical
  position, authorization lifecycle, and PulseGuide rejection.

### 23.3 Validation results

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_promotion test_config_selection test_saturation` | **76 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **438 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

CDC promotion scenarios are prepared but owner-executed (CP7); no internal configuration field is
exposed on MOUNT v5. `mount_panel` was not modified.

---

## 24. MA09-CP4-R — promotion safety and regression completion

Owner clarification (final): the primary use case is continuous satellite tracking through successive
TRACKING updates; the transition must stay simple and minimally disruptive. KISS/YAGNI applies — no
new deadlines/timers, no promotion duration limits, no catch-up or error compensation, no deferred or
retry mechanisms.

### 24.1 R01 — authorization expiration during promotion (one targeted production change)

`motors_continuous_promote` re-validates absolute authorization deadlines at the transition boundary:
before resuming, it removes (and invalidates the authorization of) any manual component that either
re-saturated to zero or whose renewable authorization expired during the transition. This reuses the
existing `esp_timer_get_time()` source and the existing `s_auth` architecture — no new timer,
deadline, or authorization mechanism. A valid authorization (deadline still in the future) is
preserved unchanged, so legitimate renewals are never discarded.

### 24.2 R02 — exact canonical pulse accounting

`test_promotion.py` adds `test_no_position_rescaling_on_promotion` and
`test_position_not_aligned_to_dynamic_boundary_preserved`: the canonical executed position is neither
reset nor rescaled, and a position not aligned to a Dynamic microstep boundary stays on its residue
class (advances only by whole Dynamic quanta). The increment table (Fine 2; Dynamic H300 16, BFT 32,
Monturita 2) is verified through `canonical_microsteps() // dynamic_mres()`.

### 24.3 R03 — transition safety

The promotion's post-transition validity re-check (`motors_status_is_error` / `s_continuous_active`
before publishing `DYNAMIC`) and the existing fault architecture prevent resuming motion over a
terminated session. `test_fault_blocks_promotion` verifies a latched fault blocks promotion
(`HARDWARE_ERROR`, no session). Specific in-flight STOP/LIMIT/driver-failure interleavings are not
deterministically injectable in the Host harness (the promotion runs atomically under the control
mutex); this is a documented limitation, not deferred to CP7 — the source-level guarantee is the
atomic re-check under `motors_state_lock`.

### 24.4 R04 — CDC promotion scenarios

`test/proto/test_promotion.py` (new, 10 scenarios) verifies externally observable promotion through
the public MOUNT v5 operations only: promotion sets the admitted Dynamic velocity, subsequent Dynamic
updates, exceeding-Dynamic rejection, saturated-manual preservation, renewal and expiration after
promotion, RA/DEC guide-blocked rejection, no deferred promotion, explicit re-request promotion, and
STOP. Owner-executed in CP7.

### 24.5 R05 — strengthened assertions

`test_promotion.py` strengthened: `test_promotion_preserves_exact_saturated_manual` asserts the exact
preserved applied manual magnitude; `test_guide_blocked_promotion_preserves_base_velocity` asserts the
effective (base+guide) velocity, the preserved guide and unchanged MRES;
`test_no_automatic_promotion_after_guide_expiry` asserts no automatic promotion.

### 24.6 Validation results

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_promotion` | **29 OK** each |
| `NRM_TEST_PROFILE={bft,monturita} python3 -m unittest test_promotion test_saturation test_config_selection test_tracking_start test_move_axis_guide_interaction` | **127 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **448 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

`mount_panel` was not modified.

---

## 25. MA09-CP4-R2 — minimal transition corrections

Narrowly scoped corrections on top of CP4-R.

### 25.1 Preserve pending LIMIT termination

`motors_continuous_promote` now uses `gen_hw_stop_check_limit()` instead of `gen_hw_stop()` for the
MRES-changing path, so a pending `GEN_FINISH_LIMIT` recorded by the generator ISR is never erased by
the reconfiguration; when a limit is pending the promotion defers (BUSY) to the coordinator's limit
branch. On same-MRES Monturita the promotion does not stop, and the existing per-axis
`gen_axis_load_velocity` limit guard keeps the limited axis a no-op. A new deterministic host hook
`host_force_limit_and_promote` (atomic under the control mutex) drives the regression for both axes.

### 25.2 Regression assertion corrections

- `test/proto/test_promotion.py`: `test_promotion_blocked_by_ra_guide` now asserts the effective
  velocity during the guide is base + guide (0.104 deg/s), the guide is preserved, and the base
  velocity is restored after guide expiry; `test_saturated_manual_preserved_across_promotion` asserts
  the exact preserved saturated manual magnitude (`0.26 - 0.004178`).
- `test/host/test_promotion.py`: the expiration tests are renamed
  `test_authorization_expired_before_promotion_removed` (accurate: the deterministic deadline
  injection marks the authorization expired before the promotion; the same transition-boundary check
  covers expiration during the transition).

### 25.3 Validation results

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE={H300,bft,monturita}` | clean |
| `NRM_TEST_PROFILE={H300,bft,monturita} python3 -m unittest test_promotion` | **31 OK** each |
| `NRM_TEST_PROFILE={bft,monturita} python3 -m unittest test_promotion test_saturation test_config_selection test_tracking_start test_move_axis_guide_interaction` | **129 OK** each |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **450 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

`mount_panel` was not modified.

---

## 26. MA09-CP5 — fixed Slew configuration and Fine final positioning

CP4 and its corrective checkpoints are owner-accepted; the owner confirms the CP4 acceptance
regression passed.

### 26.1 Implementation

- **`slew_body`**: the fixed Slew configuration is applied directly — `mount_profile.slew_mres` and
  SpreadCycle — independent of displacement or trajectory peak. The legacy peak-velocity-based MRES
  selection, its retry loop and the `gentle_distance_deg` chopper threshold are removed. Trajectory
  planning (acceleration/deceleration, peak, quantization, budget check) is unchanged.
- **`fine_correction_publish`**: uses `mount_profile.fine_mres` (StealthChop) and caps the correction
  velocity at `mount_profile.fine_max_dps`; the final correction now explicitly applies StealthChop
  (the Fine mode).

### 26.2 Preserved behavior

Canonical executed position, exact HOME, REF02 representability, PARK, SLEW_AND_TRACK continuation
(reusing the CP2 initial Fine/Dynamic selection), STOP/PARK/LIMIT/FAULT precedence, pending-LIMIT
preservation, and the MOUNT v5 surface are unchanged. Monturita (Slew MRES == Fine MRES) performs no
unnecessary MRES reconfiguration; the required SpreadCycle→StealthChop transition still applies.

### 26.3 Test migrations and additions

- `test_home_exact.py::test_home_short_distance_uses_stealth_and_lands_exact` migrated to
  `test_home_short_distance_uses_slew_chopper_and_lands_exact` (Slew is always SpreadCycle).
- **New `test_fixed_slew.py`** (2 cases): the Slew phase uses the fixed Slew MRES with SpreadCycle;
  the final correction uses the Fine MRES with StealthChop (skipped on Monturita where Slew MRES ==
  Fine MRES).

### 26.4 Legacy mechanisms identified for CP6 removal

`motors_microsteps_select` (the non-parameterized selector, no longer called in production),
`mount_profile.slew.gentle_distance_deg` (no longer read), and the peak-based-slew-selection /
selector test expectations (`test_peak_selection.py` `PeakSelectionTests`,
`test_microsteps_select.py`, `test_profile_contract.py::test_continuous_dimensioning_selects_declared_mres`).
`curve_peak_velocity` remains (the planner still uses it); `motors_microsteps_select_for` remains (the
effective-manual capability still uses it, to be migrated to `dynamic_mres` in CP6).

### 26.5 Validation results

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE={H300,bft,monturita}` | clean |
| `NRM_TEST_PROFILE={H300,bft} python3 -m unittest test_fixed_slew` | **2 OK**; Monturita **1 OK + 1 skip** |
| `NRM_TEST_PROFILE={bft,monturita} python3 -m unittest test_fixed_slew test_home_exact test_slew_completion test_fine_positioning test_slew_and_track test_finite_positioning` | **74 OK** each (1/4 legitimate skips) |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **452 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

`mount_panel` was not modified.

---

## 27. MA09-CP5-R — final positioning regression completion

No production change; regression coverage and audit completion.

### 27.1 Fixed Slew and Fine coverage added

`test_fixed_slew.py` extended to 7 cases: short (0.5 deg) and long (20 deg) moves both use the fixed
Slew MRES with SpreadCycle (peak velocity does not reselect); negative and both-axis positioning use
the fixed Slew MRES with SpreadCycle; the final Fine correction is exercised for a negative residual
and for both-axis residuals (Fine MRES + StealthChop). Monturita skips the three fine-correction
cases (Slew MRES == Fine MRES) — the justified inapplicable-path skip.

### 27.2 Existing coverage mapped to CP5 requirements

`test_fine_positioning.py` (signed/direction, both-axis, off-grid residual, no-correction-when-exact,
failed-correction fault), `test_slew_completion.py` (grid-reachable destination, both axes of
different length, negative, short, limit), `test_home_exact.py` (exact HOME, SpreadCycle for short and
long), `test_finite_positioning.py` (admission/termination, pending-LIMIT D18) and
`test_slew_and_track.py` (composite + Fine/Dynamic continuation) already demonstrate signed/both-axis
positioning, exact representable destinations, no unnecessary correction, pending LIMIT, STOP, fault
and non-destructive rejection — no duplication added.

### 27.3 CDC audit

`test_actions.py` (SLEW_TO/SLEW_AND_TRACK), `test_ref.py` (HOME/SET_HOME), `test_prk.py`
(PARK/UNPARK) and `test_stp.py` (STOP) assert observable behavior only (completion, destination
accuracy, continuation, termination). The fixed Slew/Fine configuration is internal (not on the wire),
so no CDC assertion is affected; no CDC change is required. PROTO unit tests remain unchanged.

### 27.4 Validation results

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE={H300,bft,monturita}` | clean |
| `NRM_TEST_PROFILE={H300,bft} python3 -m unittest test_fixed_slew` | **7 OK**; Monturita **4 OK + 3 skip** |
| `NRM_TEST_PROFILE=bft python3 -m unittest test_fixed_slew test_home_exact test_slew_completion test_fine_positioning test_slew_and_track test_finite_positioning` | **79 OK, 1 skip** |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **457 OK** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

`mount_panel` was not modified.

---

## 28. MA09-CP5-R2 — permanent profile dimensioning documentation

No production change; documentation and final coverage confirmation.

### 28.1 Permanent documentation

New normative reference **`docs/reference/PROFILE_DIMENSIONING.md`** — the single authoritative
procedure for dimensioning a new mount profile: the seven fixed-configuration values, the mandatory
formulas (STEP frequency, max velocity, max admissible MRES, angular resolution in deg and arcsec,
canonical increment, budget utilization, manual composition capacity, headroom policies), the
supported-resolutions/REF02 constraints, the complete configuration-selection methodology (Fine
128 + base/guide ceiling, Dynamic, Slew, manual), the three worked examples (H300/BFT/Monturita) with
driver mode, the Fine-ceiling rationale (0.26 vs 0.25 guide + sidereal), the Monturita-vs-H300/BFT
explanation, and a new-mount checklist (mechanical, motor, velocities, Fine/Dynamic/Slew, REF02,
pulse budget, manual, validator, Host/PROTO regression, ESP-IDF build, physical validation).
Cross-referenced from `MA09_SPECIFICATION.md §19` and `docs/README.md`.

### 28.2 Fine correction velocity ceiling (code-level guarantee)

`fine_correction_publish` caps the correction velocity at `mount_profile.fine_max_dps`
(`if (fine_v > fine_max_dps) fine_v = fine_max_dps`) after the 10 % pulse-budget headroom sizing, so
the applied correction velocity is `min(0.9 × budget-velocity, fine_max_dps)` and never exceeds the
configured Fine ceiling. This is a direct code statement; it is verified by code inspection rather
than a host test (observing the correction velocity would require exposing internal trajectory
state). The fixed configuration values are independently validated by
`test_profile_contract.py::test_fixed_configurations_match_declared` (independent `EXPECTED` literals)
and `test_fixed_config.py` (pulse budget, MRES support, consistency, boundaries).

### 28.3 Validation

The CP5-R test runs remain the relevant regression (no code changed in CP5-R2): H300 full host
**457 OK**, BFT positioning **79 OK/1 skip**, Monturita fixed-slew **4 OK/3 skip**, PROTO unit
`test_proto` 124 / `test_dispatch` 141 / client 17. `mount_panel` was not modified.

---

## 29. MA09-CP6 — definitive legacy removal and architectural consolidation

CP5 and its corrective checkpoints are owner-accepted; the owner confirms the CP5 acceptance
regression passed and authorizes CP6. CP6 removes every superseded mechanical-configuration
selection mechanism and consolidates Fine/Dynamic/Slew as the sole current mechanical
configuration architecture. No new functionality; no change to the approved configuration values;
`mount_panel` untouched.

### 29.1 Legacy inventory (complete) and disposition

| Item | Callers/dependencies found | Disposition |
|---|---|---|
| `motors_microsteps_select()` | none in production (only host binding + `test_microsteps_select.py`) | **removed** |
| `motors_microsteps_select_for()` | `motors_effective_manual.c` (only caller) | **removed** (caller migrated first) |
| `mount_profile.continuous_mres_dps` | profiles ×3, `motors_effective_manual.c`, `profiles.h` | **removed** |
| `mount_profile.slew.gentle_distance_deg` | profiles ×3, `profiles.h`, proto_unit `stubs.c`, host snapshot | **removed** |
| Peak-dependent MRES selection (`curve_peak_velocity` → resolution in `slew_body`) | already removed in CP5 | already gone |
| Distance-dependent chopper selection (`gentle_distance_deg`) | already removed in CP5 | already gone |
| Legacy resolution-selection fallback loops | removed with the selector | gone |
| Obsolete configuration-selection constants | `MOTORS_MIN/MAX_MICROSTEPS` retained (fixed-config validation + TMC) | retained |
| Host-only bindings for removed functions | `host_microsteps_select`, `host_continuous_mres_dps`, `host_slew_gentle_distance_deg` | removed |
| Tests dedicated exclusively to superseded selection | `test_microsteps_select.py`, `PeakSelectionTests` | removed |
| Comments describing the previous runtime architecture | production + host + test comments | updated |

### 29.2 Retained shared helpers

- `motors_microsteps_fits_for` / `motors_microsteps_fits` — pulse-budget predicate (admission +
  validation).
- `motors_pulse_budget_dps` — pulse-budget ceiling.
- `motors_steps_per_dps` / `motors_steps_per_pulse` — mechanical scale and canonical increment.
- `motors_microsteps_apply` / `motors_chop_apply` — verified MRES / chopper application.
- `curve_peak_velocity` — retained because it remains part of finite trajectory planning
  (`curve_plan_finite` calls it for the trapezoid/triangle decision), not for resolution selection.
- `motors_fixed_config_validate(_for)` — fixed-configuration validation (MRES support, budget,
  consistency).

### 29.3 Effective manual capability migration

`motors_effective_manual_dps_for` now takes `uint16_t dynamic_mres` instead of
`float continuous_mres_dps`, and derives

```
effective_manual_dps = min(max_manual_dps, max_continuous_dps, pulse_budget_dps(dynamic_mres))
```

reusing `motors_pulse_budget_dps` (no formula duplication). The published static value remains
**2.0 deg/s** for H300, BFT and Monturita (the nominal manual ceiling is still the binding
constraint), preserving CAPS `max_manual_dps` exactly. Regression coverage
(`test_effective_manual.py`) now verifies the Dynamic-derived calculation, including the three
individually-limiting cases (manual ceiling, continuous ceiling, pulse budget) and per-profile
Dynamic-MRES derivation.

### 29.4 Test removal and migration inventory

- **Removed:** `test_microsteps_select.py` (7 cases — exclusively the deleted selector); the
  `PeakSelectionTests` class in `test_peak_selection.py` (1 case — peak-based slew-MRES selection).
  Pulse-budget feasibility remains covered by `test_fixed_config.py`
  (`test_each_configuration_fits_pulse_budget`, `test_budget_boundary`) and
  `test_effective_manual.py`; trajectory-peak math remains covered by the retained
  `PeakVelocityTests`.
- **Migrated:** `test_effective_manual.py` (Dynamic-MRES signature + derived-calculation coverage);
  `test_profile_contract.py` (removed `continuous_mres_dps`/`continuous_mres`; kept the fixed
  `fine/dynamic/slew` literals); `test_profile_validate.py` (dropped `slew_gentle_distance_deg`);
  `test_fine_positioning.py` / `test_slew_completion.py` / `test_slew_and_track.py` /
  `test_tracking_start.py` (fixed `slew_mres` / `dynamic_mres` replace the selector and
  `continuous_mres`).
- **Unchanged (preserved behavior):** `test_config_selection.py`, `test_promotion.py`,
  `test_saturation.py`, `test_pulse_guide_fine.py`, `test_move_axis_authorization.py`,
  `test_move_axis_guide_interaction.py`, `test_fixed_config.py`, `test_fixed_slew.py`,
  `test_home_exact.py`, `test_unified_tracking.py`.

### 29.5 Permanent documentation corrections (`PROFILE_DIMENSIONING.md`)

Applied the seven owner-required corrections: (1) the maximum-MRES formula now states it requires
a nonzero required velocity; (2) manual requests above the independent ceiling are rejected before
saturation; (3) the validation checklist is generalized to all supported profiles; (4) 0.26 deg/s
is described as the approved Fine engineering choice with margin above the current minimum, not a
mathematical minimum; (5) the deleted selector reference is replaced by the retained pulse-budget
predicate; (6) adding a profile requires updating `test_profile_contract.py` and the other
per-profile contract fixtures; (7) the CP1-era "runtime selection unchanged" comment was removed
from `motors_fixed_config.c`. All formulas remain correct after the removal.

### 29.6 Requirements-to-tests matrix (CP6 delta)

- **D-MA09-05 (CAPS static manual-only):** `test_effective_manual.py` now proves the value is
  Dynamic-derived and preserved at 2.0 for all three profiles.
- **Fixed-configuration-only runtime:** `test_fixed_config.py` + `test_config_selection.py` +
  `test_fixed_slew.py` + `test_promotion.py` remain the configuration coverage; no test references
  a runtime selector.
- **Superseded selector:** no coverage (mechanism removed); pulse-budget feasibility retained in
  `test_fixed_config.py` / `test_effective_manual.py`.

### 29.7 Validation results (CP6)

| Command | Result |
|---|---|
| `make -C test/host build NRM_TEST_PROFILE={H300,bft,monturita}` | clean |
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **449 OK** |
| `NRM_TEST_PROFILE=bft python3 -m unittest discover -s .` (full host) | **449 OK, 1 skip** |
| `NRM_TEST_PROFILE=monturita python3 -m unittest discover -s .` (full host) | **449 OK, 6 skips** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

The three full-host counts are 449 (was 457): the 8 removed cases are exclusively the deleted
selector (7) and peak-based slew-MRES selection (1); no preserved behavioral coverage was reduced.
The skips are the pre-existing legitimate inapplicable-path skips (fine correction when Slew MRES
equals Fine MRES, and the transition-switch skip when Dynamic MRES equals Slew MRES). The owner runs
the complete three-profile Host regression, the complete PROTO regression and the three ESP-IDF
builds at acceptance; CDC hardware validation is CP7.

### 29.8 Remaining obligations

- **CP7:** complete regression + protocol compatibility validation, owner-executed (including the
  CDC suite).
- **CP8:** physical experimental validation + owner acceptance (MA09 is not marked accepted until
  physical validation).

---

## 30. MA09-CP7 — comprehensive regression and compatibility validation

CP6 and its corrective checkpoints are owner-accepted; the owner confirms all CP6 acceptance commands
passed and authorizes CP7. CP7 is the final software regression and architectural consistency audit —
no new functionality, no production design changes. It completed three genuine coverage gaps
identified by the CP6 matrix, re-ran the complete software regression, and performed the read-only
gateway compatibility assessment. `mount_panel` was not modified.

### 30.1 Final architecture audit

The complete runtime call path uses only fixed-configuration selection:

- `fine_correction_publish` → `mount_profile.fine_mres` + StealthChop.
- `motors_continuous_begin` → `continuous_config_mres(config)` (`fine_mres`/`dynamic_mres`) +
  StealthChop.
- `slew_body` → `mount_profile.slew_mres` + SpreadCycle (independent of displacement/peak).
- `motors_continuous_promote` → `mount_profile.dynamic_mres` + StealthChop.
- `motors_motion_guide` → the active session MRES (`motors_microsteps_active`) + StealthChop.

No velocity-dependent or distance-dependent MRES/chopper selection remains; `curve_peak_velocity`
survives only inside `curve_plan_finite` (trajectory planning, not resolution selection). The motion
coordinator and STEP generator remain authoritative; the canonical executed position remains the sole
position authority; the firmware remains astronomy-agnostic.

### 30.2 Independent profile contract verification

All three profiles re-verified against independent expected-value fixtures (`test_profile_contract.py`,
`test_fixed_config.py`, `test_effective_manual.py`): Fine MRES 128 / 0.26 deg/s, Dynamic MRES
(H300 16, BFT 8, Monturita 128) / 2.5 deg/s, Slew MRES (H300 8, BFT 8, Monturita 128) / max-slew
(6/4/10 deg/s), StealthChop for Fine/Dynamic and SpreadCycle for Slew, independent manual ceiling
2.0 deg/s, supported resolutions, pulse-budget feasibility, canonical increments, REF02
representability and the static effective manual capability (2.0 deg/s, Dynamic-derived).

### 30.3 Coverage completions (CP7 additions)

Three genuine gaps identified by the CP6 matrix were closed with existing infrastructure:

- `test_saturation.py::test_saturation_boundary_dec_bases_and_directions` — the R02 floating-point
  saturation boundary now covers DEC (previously RA-only), completing the axis-independent admissible
  interval.
- `test_saturation.py::test_saturated_manual_limit_terminates_session` — the previously-missing
  saturated-manual safety case: a saturated Fine manual component hit by a limit terminates with
  TERM_LIMIT and invalidates its authorization (no resurrection, no fault).
- `test_promotion.py::test_successive_two_axis_tracking_sequence` — the primary satellite-tracking
  use case: a successive two-axis TRACKING sequence starting Fine, crossing to Dynamic, continuing
  with signed direction changes, returning to Fine-compatible rates without an automatic downgrade,
  and terminating normally through STOP.

### 30.4 Test inventory reconciliation

| Milestone | Count | Delta | Explanation |
|---|---:|---:|---|
| CP5-R2 baseline | 457 | — | full host suite |
| CP6 | 449 | −8 | removed `test_microsteps_select.py` (7) + `PeakSelectionTests` (1) |
| CP7 | 452 | +3 | the three additions in §30.3 |

Per-profile CP7 counts (executed vs skipped): H300 **452 OK / 0 skip**, BFT **452 OK / 1 skip**
(the legitimate transition-switch skip when Dynamic MRES == Slew MRES), Monturita **452 OK / 6 skips**
(the legitimate fine-correction skips when Slew MRES == Fine MRES). PROTO unit: `test_proto` 124,
`test_dispatch` 141, client 17.

### 30.5 PROTO audit

Seventeen active MOUNT v5 commands (HANDSHAKE, CAPS, STATE, CONFIG_GET, CONFIG_LIMITS, SLEW_TO,
TRACKING, TRACKING_STOP, SLEW_AND_TRACK, MOVE_AXIS, MOVE_AXIS_RENEW, PULSE_GUIDE, STOP, SET_HOME,
PARK, UNPARK, RESET; id 7 retired), sixteen CAPS fields, eighteen STATE fields, protocol version 5,
grammar, result codes, handshake, dispatch and parser are unchanged — pinned by `test_dispatch.c`
`test_wire_contract` and the CDC modules. CAPS reports the static Dynamic-derived manual-only
capability (`min(max_manual_dps, max_continuous_dps, pulse_budget(dynamic_mres))` = 2.0); STATE
reports the actual admitted applied velocities (including saturation). Protocol-unit coverage is
distinguished from firmware integration coverage; the mocked dispatch tests do not demonstrate
mechanical behavior.

### 30.6 CDC readiness

The active mechanical CDC suite was audited; no expectation remains from the superseded configuration
architecture. Fine is exercised with Fine-compatible tracking/guide/manual values (guide 0.2, manual
0.2); the Dynamic range is exercised through legitimate public commands (a fast base TRACKING or
standalone MoveAxis → Dynamic); the CP4 promotion CDC scenarios are in `test/proto/test_promotion.py`.
CDC is owner-executed (CP7), not run here.

### 30.7 Gateway compatibility (read-only)

Verified against the current `mount_panel` source on disk (accounting for the owner's concurrent
AST01 gateway work, which was not touched):

- **Confirmed compatible:** handshake; CAPS (16 fields; `max_manual_dps` 2.0 ≤ `max_continuous_dps`
  2.5 — the `parseCaps` consistency bound holds, and `test/cdc/client_test.go` pins 2.0); STATE
  (18 fields); error mapping (`OUT_OF_RANGE`→Alpaca 1025); MoveAxis over-ceiling rejection
  (`2.01/-2.01/3.0`→1025 — `test/alpaca/man_test.go` magnitudes all exceed 2.0, so they remain
  rejected and green); renewable authorization + `INVALID_AUTHORIZATION` self-correcting clear
  (`motion_intent.go` `applyRenewalOutcome`); PulseGuide; SLEW_AND_TRACK; STOP.
- **Expected intentional behavioral difference (saturation, not Fine-only):** a valid MoveAxis
  request within the independent ceiling may be *saturated* by the firmware against the active
  configuration ceiling and the admitted base velocity — this applies to **both Fine and Dynamic**
  (`M_applied = clamp(M_requested, -L - B, L - B)` with `L = fine_max_dps` or `max_continuous_dps`).
  For the gateway's normal MoveAxis rates (≤ 2.0) during ordinary sidereal tracking the Dynamic
  ceiling (2.5) leaves enough headroom that saturation is *not triggered* in Dynamic, so the
  gateway-observable saturation is effectively Fine-only — but the mechanism is not Fine-only (e.g.
  base 2.0 + manual 1.0 in Dynamic saturates to 0.5; covered by `test_dynamic_saturation`). The
  applied rate is reported through STATE, not echoed by MoveAxis; no gateway code change is required.
- **Maintained-tracking MoveAxis tests reviewed (read-only, current source):**
  - `test/cdc/renewal_test.go::TestMoveAxisDuringMaintainedTracking` uses `M = 0.25` deg/s with a
    sidereal base → `B + M ≈ 0.254 < 0.26`, so the manual is Fine-compatible and **not saturated**;
    its velocity/displacement bounds (`0.5..1.5 × (B+M)`) hold exactly. **Confirmed compatible.**
  - `test/alpaca/man_test.go::TestMoveAxisDuringMaintainedTracking` and
    `TestMoveTwoAxesDuringMaintainedTracking` request `1.0` deg/s on one/both axes during maintained
    (Fine) tracking → the manual is **saturated to ≈ 0.256 deg/s** (Fine ceiling − sidereal base).
    These tests assert *drift occurrence* (0.01°/0.1° threshold within a 10 s observation deadline),
    tracking preservation and the `Slewing` flag — not an exact rate — so the assertions are
    satisfied by the saturated rate. **Source-level compatible** (assertions hold at the saturated
    rate); **pending owner end-to-end execution** to confirm on hardware, since the applied rate
    (not the assertion) differs from the requested 1.0 deg/s. This is the documented intentional
    saturation difference, not an identified incompatibility.
- **Pending owner-executed integration validation:** end-to-end Alpaca/CDC behavior on a real mount
  (including the above maintained-tracking MoveAxis scenarios at the saturated rate).
- **Uncertainty:** the `mount_panel` working tree carries the owner's uncommitted AST01 changes, so
  the assessment reflects the files as on disk and must be re-confirmed against the owner's final
  gateway state before integration.

Owner-run gateway/alpaca regression (in `mount_panel`, executed by the owner, not here):
`go build ./...`, `go vet ./...`, `go test ./...`, `go test -race ./...` (plus `node --test` for
frontend changes).

### 30.8 CP7 validation results

| Command | Result |
|---|---|
| `NRM_TEST_PROFILE=H300 python3 -m unittest discover -s .` (full host) | **452 OK** |
| `NRM_TEST_PROFILE=bft python3 -m unittest discover -s .` (full host) | **452 OK, 1 skip** |
| `NRM_TEST_PROFILE=monturita python3 -m unittest discover -s .` (full host) | **452 OK, 6 skips** |
| `make -C test test-proto` | `test_proto` 124, `test_dispatch` 141, client 17 — **OK** |

No failures, no warnings, no intermittent failures, no weakened assertions, no new skips (the skips
are the pre-existing inapplicable-path skips). The ESP-IDF builds are owner-run (see §30.9); no
hardware-dependent CDC test was executed.

### 30.9 Owner-run commands (prepared, not executed here)

- **ESP-IDF builds** (`docs/DEVELOPMENT.md`):
  `source ~/.espressif/v6.0.1/esp-idf/export.sh` then
  `idf.py -B build/H300 -D MOUNT_PROFILE=H300 build` (and `build/bft`, `build/monturita`).
- **CDC campaign** (`docs/DEVELOPMENT.md` + `test/README.md`):
  `make -C test test-cdc NRM_TEST_PROFILE=H300` (and `bft`, `monturita`); hardware prerequisites:
  one connected mount per profile, 12 V motor rail on, valid HOME (`position_uncertain == false`).
- **Gateway regression** (in `mount_panel`): `go build ./...`, `go vet ./...`, `go test ./...`,
  `go test -race ./...`.

### 30.10 CP8 physical validation obligations

Fine tracking smoothness; PHD2 guiding RMS/effectiveness; Dynamic tracking behavior; Fine-to-Dynamic
transition disturbance (lost tracking/guiding displacement + rotor displacement); physical
positioning and HOME repeatability; Slew performance; thermal and resonance observations. No
arbitrary acceptance tolerances; the approved values are not declared physically optimal.

---

## 31. MA09-CP7-R — final regression assertion completion

Independent review accepted the CP7 architecture audit and confirmed the cumulative patch introduces
no additional production changes. CP7-R strengthens the satellite-tracking sequence test, corrects
the gateway-saturation statement, and reports the modified-test validation with explicit
count columns. No production change; `mount_panel` untouched.

### 31.1 Strengthened satellite-tracking sequence

`test_promotion.py::test_successive_two_axis_tracking_sequence` now verifies executed movement, not
only admission and configuration identity. Using the existing STATE-velocity observability
(`host_ra/dec_velocity_dps`) and deterministic canonical-position observability
(`host_ra/dec_steps`) with the `wait_until` polling helper, it additionally asserts, after every
TRACKING update:

- the actual applied RA and DEC velocities (equal to the requested signed base);
- executed canonical displacement in the expected signed direction on both axes;
- continued movement after Fine→Dynamic promotion;
- continued movement after each subsequent Dynamic velocity update;
- the signed direction changes (RA reverses +2.0 → −1.5, DEC continues);
- continued movement when velocities return to Fine-compatible values without a downgrade;
- normal termination through STOP.

No promotion-duration requirement, performance threshold, new timer, deadline or compensation
mechanism was introduced (KISS; the test is the same framework, strengthened with existing
observability).

### 31.2 Gateway compatibility correction (saturation is not Fine-only)

The CP7 statement "saturated (Fine only)" was corrected: manual saturation applies to **both Fine
and Dynamic** according to the active configuration ceiling and the admitted base
(`M_applied = clamp(M_requested, -L - B, L - B)`, `L = fine_max_dps` / `max_continuous_dps`). For the
gateway's normal rates (≤ 2.0) during sidereal tracking the Dynamic ceiling leaves enough headroom
that saturation is effectively not triggered in Dynamic, so the observable is Fine-only for typical
gateway usage — but the mechanism is not. The two maintained-tracking MoveAxis tests were reviewed
read-only (see §30.7): the CDC variant (`M = 0.25`, Fine-compatible) is confirmed compatible; the
Alpaca variants (`1.0` deg/s, saturated in Fine) are source-level compatible (their drift/tracking/
Slewing assertions hold at the saturated rate) with the applied rate differing, pending owner
end-to-end execution — not an identified incompatibility.

### 31.3 Validation (modified test only, per the scope correction)

Executed only the modified `test_successive_two_axis_tracking_sequence` on the three profiles (the
complete CP7 regression already passed for all three; PROTO unchanged).

| Profile | Command | Total | Passed | Skipped | Failed |
|---|---|---:|---:|---:|---:|
| H300 | `NRM_TEST_PROFILE=H300 python3 -m unittest test_promotion.PromotionTests.test_successive_two_axis_tracking_sequence` | 1 | 1 | 0 | 0 |
| BFT | `NRM_TEST_PROFILE=bft …` (same test) | 1 | 1 | 0 | 0 |
| Monturita | `NRM_TEST_PROFILE=monturita …` (same test) | 1 | 1 | 0 | 0 |

The whole `test_promotion` module also re-passed on all three profiles (32/32 each). The owner
performs the complete final acceptance regression.

---

## 32. MA09-CP7 — CDC legacy test correction

The owner executed the CDC hardware regression (142 passed, 1 failed, 7 skipped). The failing test
was `test/proto/test_session.py::test_prolonged_mixed_session`, whose `GUIDE_DPS = 0.5` deg/s
requested a PulseGuide that composes above the Fine ceiling (0.26); the firmware correctly returned
`OUT_OF_RANGE`.

**Correction (test-only):** `GUIDE_DPS` 0.5 → **0.2** deg/s (Fine-compatible: DEC base 0.0 + guide
0.2 = 0.2 < 0.26). The test asserts only `state == "tracking"` and `tracking_maintained` around the
correction — it has no guide-displacement expectation, so no displacement value changes. `TRACK_DPS
= 0.004` (Fine-compatible base) and the slew/park/home operations carry no legacy velocity
assumptions.

**Static audit of the active CDC suite** (excluding `collect_ignore` deferred astronomy modules and
the `smoke.py` helper): the only obsolete guide velocity was `test_session.py`. `test_prk.py`
(`pulse_guide(…, 0.5, 500)`) and `test_val.py` (`pulse_guide(…, 0.5, 0/30001)`) use 0.5 only as an
incidental magnitude in *state/duration rejection* tests — the PARKED and duration checks
(`proto_action.c:140`) precede the Fine-ceiling admission, so the magnitude is never admitted and is
not an obsolete velocity assumption. `test_gui.py`/`test_guide_effect.py`/`test_phd_calibration.py`/
`test_trk_preserve.py` already use 0.2; `test_gui.py` additionally pins the above-ceiling (0.3) and
above-manual-ceiling (3.0) rejections. `test_promotion.py` uses 0.1. No other correction is required.

**Owner-run command (modified test only):**
`cd test/proto && python3 -m pytest -v test_session.py::test_prolonged_mixed_session`
(with `NRM_TEST_PROFILE=H300` etc. for a specific profile; port/profile otherwise auto-detected).

---

## 33. Owner-authorized profile adjustments — Monturita Slew (MRES 128→16, max 10→20 deg/s)

After CP7, the owner authorized two experimental fixed-configuration value changes for Monturita
(independently adjustable per MA09 §3.1). This is not an architectural change — the fixed
Fine/Dynamic/Slew mechanism is unchanged.

- **Profile** (`main/profiles/profile_monturita.c`): `.slew_mres` 128 → **16**; `.max_slew_dps`
  10.0 → **20.0**.
- **Independent expected values** updated: `test/host/test_profile_contract.py`,
  `test/host/test_fixed_config.py`.
- **Normative documentation** updated: `MA09_SPECIFICATION.md` §3.1 (Slew MRES 16, 20 deg/s) and
  §3.2 (Slew pulses/s 2 844 → 711); `PROFILE_DIMENSIONING.md` §4 Monturita worked example (Slew row:
  MRES 16, 20.0 deg/s, 711 Hz, 3.6 %, 2.813e-02 deg/µstep, Δcanonical 16) and §6 (no longer "128
  everywhere").

**Consequences.** Monturita's Slew phase now lands on a coarser grid (quantum 256/16 = 16 canonical
steps) and the final Fine correction (MRES 128) removes the residual — the same two-phase pattern
H300/BFT already use. Pulse budget at the new Slew configuration is 20.0 × (4/1.8) × 16 ≈ 711 Hz
(≈ 3.6 % of `f_BUDGET`), so `motors_fixed_config_validate` still passes (16 is a supported
power-of-two that divides 256). Fine/Dynamic stay at 128. The Host fine-correction tests that
previously skipped on Monturita (Slew MRES == Fine MRES) now run.

The historical CP0–CP7 sections above record Monturita Slew MRES 128 / max 10 deg/s as they were
during those checkpoints and are preserved as history.

---

_CP0 and CP0-R are owner-accepted; CP1 (fixed profiles + validation), CP1-R, CP1-T, CP2 (initial
Fine/Dynamic selection), CP2-R, CP2-R2, CP3 (manual saturation), CP3-R (admission atomicity +
numerical corrections), CP4 (safe Fine-to-Dynamic promotion), CP4-R (promotion safety + regression
completion), CP4-R2 (minimal transition corrections), CP5 (fixed Slew + Fine final positioning),
CP5-R (final positioning regression completion), CP5-R2 (permanent profile dimensioning
documentation), CP6 (definitive legacy removal and architectural consolidation), CP7
(comprehensive software regression and compatibility validation) and CP7-R (final regression
assertion completion) are implemented and validated, pending independent review and owner
validation. MA09 is not marked accepted until physical validation (CP8). CDC hardware validation and
gateway integration acceptance remain owner-executed._
