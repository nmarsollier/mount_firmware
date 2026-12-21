# Fine/High — Hybrid Chopper Removal Analysis

**Status:** active investigation (MA10).
**Scope:** firmware (`motors`, `tmc`, `profiles`, host tests). No protocol surface change is required.

## 1. `hybrid_threshold_rpm` has two independent roles

The single profile field `hybrid_threshold_rpm` (currently `150.0` in all three profiles) drives
two mechanisms that are only accidentally coupled through that one value:

### Role A — hardware chopper transition (TPWMTHRS)

The value is converted into the TMC2209 `TPWMTHRS` register, which makes the driver autonomously
switch from StealthChop (below the threshold) to SpreadCycle (above it). The chain is:

- `motors_hybrid_tpwmthrs()` (`motors_capabilities.c`) → `TPWMTHRS = round(fCLK / (N · R_threshold · 256 / 60))`.
- `tmc2209_set_hybrid_threshold()` (`tmc_set_hybrid_threshold.c`) → writes `TPWMTHRS` on both axes.
- `motors_chop_apply(TMC_CHOP_HYBRID)` (`motors_microsteps.c`) → programs `TPWMTHRS`, then `tmc2209_set_chop_mode`.
- `TMC_CHOP_HYBRID` (`tmc.h`) → `en_SpreadCycle = 0` (StealthChop enabled, threshold armed).

`apply_motion_configuration()` (`motors_motion_task.c`) selects `TMC_CHOP_STEALTH` for the **Fine**
configuration and `TMC_CHOP_HYBRID` for **High**.

### Role B — firmware motion "rapid regime" boundary

The same value is converted into an axis velocity (`6 · hybrid_threshold_rpm / gear_ratio`) and used by the
motion layer to separate two control strategies, independent of the chopper:

- `continuous_rapid_threshold_dps()` (`motors_motion_task.c`).
- `publish_axis_velocity()` — `|v| ≤ threshold` → direct velocity update; `|v| > threshold` → planned
  velocity-transition curve (accel/decel/reversal/controlled stop).
- `motors_rapid_motion_active()` — whether STOP must cancel with a controlled stop rather than an
  immediate barrier.
- `motors_controlled_stop()` — deceleration curve vs direct zero.
- `continuous_braking_check()` — preventive braking only for rapid (open-ended or transition) motion.

This distinction is a **motion-control** concern (smooth, safe accel/decel), not a chopper concern. It
survives even if the chopper is always StealthChop.

## 2. Findings

1. **`TMC_CHOP_SPREAD` is already dead code.** Nothing ever selects it; the only callers of
   `motors_chop_apply` pass `TMC_CHOP_STEALTH` or `TMC_CHOP_HYBRID`. Removing the hybrid mode removes
   the *only* remaining use of runtime chopper switching — the `TmcChopMode` concept collapses entirely.

2. **The boot init already forces pure StealthChop.** `tmc_configure_drivers()` (`tmc_driver.c`) sets
   `GCONF.en_SpreadCycle` (accounting for the SPREAD pin inversion) and `TPWMTHRS = 0` at boot. So
   "always StealthChop" requires **no change** to the boot path — only the runtime switching is removed.

3. **The chopper is not exposed over the protocol.** `CAPS` (`proto_capabilities.c`) deliberately omits
   chopper/threshold; `STATE` reports `active_config` (Fine/High) but not the chopper mode. The panel
   consumes only derived velocity/resolution/accel. So removing the hybrid mode has **zero protocol
   impact** — the panel is unaffected.

4. **The rapid/fine motion boundary (Role B) must be re-homed.** It cannot simply be deleted: it is what
   turns fast motion into planned accel/decel curves and enables preventive braking and controlled stop.
   Removing `hybrid_threshold_rpm` requires deciding what drives this boundary next (see §5).

## 3. Scenario A — remove the hybrid chopper, always StealthChop

Behavioral result: both Fine and High run StealthChop; the driver never switches to SpreadCycle.

### 3.1 Code to delete

| File | Reason |
|---|---|
| `main/tmc/tmc_set_hybrid_threshold.c` | only writes `TPWMTHRS` |
| `main/tmc/tmc_set_chop_mode.c` | runtime chopper switching (only hybrid used) |
| `main/tmc/tmc_get_chop_mode.c` | only returns the cached mode |

### 3.2 Code to edit (simplify)

| File | Change |
|---|---|
| `main/tmc/tmc.h` | remove `TmcChopMode` enum, `tmc2209_{set,get}_chop_mode`, `tmc2209_{set,get}_hybrid_threshold`, `TMC2209_NOMINAL_CLK_HZ` |
| `main/tmc/tmc_internal.h` | remove `tmc_chop_mode`, `tmc_hybrid_threshold` externs (keep `tmc_read_spread_pin`) |
| `main/tmc/tmc_driver.c` | remove chop-mode/hybrid-threshold state; keep boot StealthChop forcing |
| `main/motors/motors_microsteps.c` | remove `motors_chop_apply()` |
| `main/motors/motors_motion_task.c` | `apply_motion_configuration()` sets MRES only (no chop apply) |
| `main/motors/motors_capabilities.c` | remove `motors_hybrid_tpwmthrs()`; drop `hybrid_threshold_rpm` from validation |
| `main/motors/motors_internal.h` | remove the two declarations |
| `main/profiles/profiles.h` | remove the `hybrid_threshold_rpm` field |
| `main/profiles/profile_{H300,bft,monturita}.c` | remove the field initializer |
| `main/CMakeLists.txt` | drop the three deleted `tmc/*.c` sources |

### 3.3 Test surface

| File | Change |
|---|---|
| `test/host/host_main.c` | remove `host_chop_mode`, `host_hybrid_threshold`, `host_hybrid_tpwmthrs`, `host_hybrid_threshold_rpm` |
| `test/host/harness.py` | remove the corresponding bindings and methods |
| `test/host/tmc_stubs.c` | remove chop-mode/hybrid-threshold stubs |
| `test/host/test_profile_contract.py` | remove the `hybrid_threshold_rpm` assertion |
| `test/host/test_capabilities.py` | drop the `hybrid_threshold_rpm` argument from validation calls |
| `test/host/test_fixed_config.py` | remove `test_hybrid_threshold_representable`; drop the argument |
| `test/host/test_fixed_slew.py` | remove the `host_hybrid_threshold() > 0` assertion |
| `test/host/test_transition.py` | `threshold_dps()` must be re-homed (see §5) |

### 3.4 Impact

- **Mechanical/safety:** motors stay in StealthChop at every speed. StealthChop loses torque at high
  motor RPM, so running the current `high_max_rpm` (350 for H300/BFT) in StealthChop may stall under load.
  This is the physical motivation behind §4.
- **Protocol:** none (chopper is internal).
- **Docs:** `FINE_HIGH_DESIGN_SPECIFICATION.md` §12 (TMC2209 control) and §4.1/§5.1 tables must be updated;
  `docs/reference/PROFILE_DIMENSIONING.md` is restricted and would need a separate owner decision.

## 4. Scenario B — 150 RPM as a maximum movement limit

The `hybrid_threshold_rpm` value (150) is *not* currently a limit — `high_max_rpm` is (350 for H300/BFT,
40/3 for Monturita). Two distinct interpretations of "keep a max movement limit at 150 RPM":

- **B1 — re-home the rapid boundary at 150 RPM (no new speed cap).** Rename the field to something like
  `rapid_threshold_rpm` and keep it driving only Role B (the fine/rapid motion boundary). Max speed stays
  `high_max_rpm` = 350. This is the smallest change: the chopper is removed, but the 150 RPM boundary
  still decides direct-update vs transition-curve motion.

- **B2 — cap the motor at 150 RPM (new max speed).** Set `high_max_rpm` to 150 (and remove the threshold
  field). Because StealthChop is unreliable above ~150 RPM, this keeps the whole envelope inside
  StealthChop's reliable range. Consequences: max slew/`MoveAxis` velocity drops (H300 high velocity
  6.93 → ~2.97 °/s; BFT 4.16 → ~1.78 °/s), `CAPS` and derived acceleration change, and the fine/rapid
  boundary must be derived from the remaining config data (e.g. "rapid = any High motion above the Fine
  ceiling", or a new field).

B1 and B2 are not mutually exclusive; B2 still needs a decision for the Role B boundary.

## 5. Open decision (owner)

1. Interpret "150 RPM limit" as **B1** (keep 150 as the fine/rapid motion boundary) or **B2** (cap max
   motor RPM at 150), or both?
2. For Role B after removal: keep a renamed `rapid_threshold_rpm` field, derive the boundary from
   `fine_max_rpm`/`high_max_rpm`, or remove the fine/rapid distinction entirely (always transition curves)?

These change the profile schema and the motion semantics; they are not covered by a generic "remove the
hybrid mode" instruction and need an explicit decision before implementation.

## 6. Resolution (implemented)

**Owner decision — "Ambas" (B1 + B2), with the boundary derived from the nominal Fine ceiling:**

1. **Chopper:** always StealthChop. The hybrid chopper, `TPWMTHRS` writes and the `TmcChopMode`
   runtime-switching machinery are removed; the boot init already forced StealthChop (`TPWMTHRS = 0`).
2. **Speed ceiling:** `high_max_rpm` 350 → 150 in H300/BFT (Monturita unchanged at 40/3), chosen at the
   StealthChop torque limit.
3. **Fine/rapid boundary (Role B):** derived from the profile's nominal `fine_max_rpm`
   (`6·fine_max_rpm/gear_ratio`), not from the (STEP-limited) effective Fine velocity and not from a new
   field.  The `hybrid_threshold_rpm` field is removed.

The MRES selection dynamics, Fine/High promotion/restoration and the motion policy are unchanged.
Implemented in the firmware, the host harness and the affected host tests; the normative
`FINE_HIGH_DESIGN_SPECIFICATION.md` §2/§4/§5/§9/§12/§15/§16 were updated accordingly.

