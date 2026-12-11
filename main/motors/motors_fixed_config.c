/* Motors - motors_fixed_config.c
 *
 * Validation of the fixed mechanical configurations (MA09).  Each configuration
 * pins a physical microstep resolution and a maximum effective angular velocity
 * for the whole session; the Dynamic and Slew velocity ceilings reuse
 * mount_profile.max_continuous_dps and mount_profile.max_slew_dps respectively,
 * so only the Fine ceiling and the three resolutions live on the profile.
 *
 * This is a pure feasibility check of the compiled profile — it selects nothing
 * and moves nothing.  It reuses the pulse-budget source of truth
 * (motors_microsteps_fits_for), so the f_STEP predicate is never duplicated.  An
 * invalid profile fails loudly at initialization (motors_init) instead of becoming
 * silently operational.
 */
#include "motors_internal.h"

#include <math.h>

/* A supported physical resolution is a power of two within the motors range that
 * divides the canonical unit, so every emitted pulse advances an integer number
 * of canonical steps. */
static bool mres_supported(uint16_t mres) {
    return mres >= MOTORS_MIN_MICROSTEPS && mres <= MOTORS_MAX_MICROSTEPS
           && (mres & (mres - 1)) == 0
           && (MOTORS_AXIS_CANONICAL_MICROSTEPS % mres) == 0;
}

bool motors_fixed_config_validate_for(uint16_t fine_mres, float fine_max_dps,
                                      uint16_t dynamic_mres, uint16_t slew_mres,
                                      float dynamic_max_dps, float slew_max_dps,
                                      float max_manual_dps,
                                      double gear_ratio, double full_step_deg) {
    if (!mres_supported(fine_mres) || !mres_supported(dynamic_mres)
        || !mres_supported(slew_mres)) {
        return false;
    }
    if (!(fine_max_dps > 0.0f) || !isfinite(fine_max_dps)) {
        return false;
    }
    /* REF02/D-MA09-07: the Fine resolution is the finest one, so the final
     * correction preserves destination representability and exact HOME. */
    if (fine_mres != MOTORS_MAX_MICROSTEPS) {
        return false;
    }
    if (!(dynamic_max_dps > 0.0f) || !isfinite(dynamic_max_dps)
        || !(slew_max_dps > 0.0f) || !isfinite(slew_max_dps)
        || !(max_manual_dps > 0.0f) || !isfinite(max_manual_dps)) {
        return false;
    }

    /* The mechanical scale inputs must be individually positive and finite — a
     * negative/negative pair would otherwise produce a positive quotient and pass
     * a combined check on the computed scale alone. */
    if (!(gear_ratio > 0.0) || !isfinite(gear_ratio)
        || !(full_step_deg > 0.0) || !isfinite(full_step_deg)) {
        return false;
    }
    const double steps_per_dps = motors_steps_per_dps(gear_ratio, full_step_deg);
    if (!(steps_per_dps > 0.0) || !isfinite(steps_per_dps)) {
        return false;
    }
    /* Pulse budget: each configuration's maximum velocity must fit the normal
     * per-axis STEP budget at its fixed resolution. */
    if (!motors_microsteps_fits_for((double) fine_max_dps, steps_per_dps, fine_mres)
        || !motors_microsteps_fits_for((double) dynamic_max_dps, steps_per_dps, dynamic_mres)
        || !motors_microsteps_fits_for((double) slew_max_dps, steps_per_dps, slew_mres)) {
        return false;
    }

    /* Consistency: Dynamic capacity is never below Fine capacity, and the
     * independent manual ceiling never exceeds the continuous (Dynamic) ceiling.
     * Resolution ordering needs no explicit check — Fine is the finest (128) and
     * every resolution is already bounded by MOTORS_MAX_MICROSTEPS. */
    if (dynamic_max_dps < fine_max_dps
        || max_manual_dps > dynamic_max_dps) {
        return false;
    }
    return true;
}

bool motors_fixed_config_validate(void) {
    return motors_fixed_config_validate_for(
        mount_profile.fine_mres, mount_profile.fine_max_dps,
        mount_profile.dynamic_mres, mount_profile.slew_mres,
        mount_profile.max_continuous_dps, mount_profile.max_slew_dps,
        mount_profile.max_manual_dps,
        (double) mount_profile.gear_ratio, (double) mount_profile.full_step_deg);
}
