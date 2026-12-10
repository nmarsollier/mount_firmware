/* Motors - motors_effective_manual.c
 *
 * Static effective manual (MoveAxis) capability: the largest absolute manual velocity
 * component admissible for an otherwise-idle manual-only continuous session under the
 * static mechanical constraints only.  Bounded by the nominal manual ceiling (E522), the
 * continuous mechanical ceiling (E488 with base and timed components zero), and the STEP
 * pulse budget at the initial continuous MRES (selected from continuous_mres_dps).
 *
 * This is a derived static capability, independent of the current axis state, tracking
 * composition, session authorization, fault state, position uncertainty and operational-limit
 * proximity, and it does not touch hardware.  It is purely mechanical and transport-agnostic:
 * the protocol layer is responsible for representing it on the wire without exceeding it.
 * Dynamic admission remains authoritative in firmware (motors_move_axis_authorize /
 * motors_continuous_apply); this value describes the static mechanical envelope, not a
 * movement guarantee.  Returns 0 when no positive manual capability can be established.
 */
#include "motors_internal.h"

#include <math.h>

float motors_effective_manual_dps(void) {
    return motors_effective_manual_dps_for(
        mount_profile.max_manual_dps,
        mount_profile.max_continuous_dps,
        mount_profile.continuous_mres_dps,
        (double) mount_profile.gear_ratio,
        (double) mount_profile.full_step_deg);
}

float motors_effective_manual_dps_for(float max_manual_dps, float max_continuous_dps,
                                      float continuous_mres_dps,
                                      double gear_ratio, double full_step_deg) {
    /* Invalid or non-finite mechanical parameters yield no positive capability. */
    if (!(max_manual_dps > 0.0f) || !isfinite(max_manual_dps)
        || !(max_continuous_dps > 0.0f) || !isfinite(max_continuous_dps)
        || !(continuous_mres_dps > 0.0f) || !isfinite(continuous_mres_dps)
        || !(gear_ratio > 0.0) || !isfinite(gear_ratio)
        || !(full_step_deg > 0.0) || !isfinite(full_step_deg)) {
        return 0.0f;
    }

    const double steps_per_dps = motors_steps_per_dps(gear_ratio, full_step_deg);
    uint16_t mres = motors_microsteps_select_for(steps_per_dps, continuous_mres_dps);
    if (mres == 0) {
        return 0.0f;   /* infeasible initial continuous resolution */
    }

    /* The effective manual-only capability is the smallest of the three static
     * constraints: the nominal manual ceiling, the continuous ceiling (base=timed=0),
     * and the pulse-budget ceiling at the continuous resolution. */
    double limit = fmin((double) max_manual_dps, (double) max_continuous_dps);
    const double pulse = motors_pulse_budget_dps(steps_per_dps, mres);
    if (pulse < limit) {
        limit = pulse;
    }
    if (!(limit > 0.0)) {
        return 0.0f;
    }

    /* The float return may round up one ULP above the admissible double boundary; walk
     * down to the previous representable float until the advertised value is admissible
     * under every static admission check.  This is a bounded walk: `limit` is already
     * within one float ULP of the boundary. */
    float result = (float) limit;
    while (result > 0.0f
           && !((double) result <= (double) max_manual_dps
                && (double) result <= (double) max_continuous_dps
                && motors_microsteps_fits_for((double) result, steps_per_dps, mres))) {
        result = nextafterf(result, 0.0f);
    }
    return result;
}
