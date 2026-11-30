/* Motion — slew_ramp.c
 *
 * Estimates the duration of a finite slew from the mount's speed, acceleration
 * and deceleration profile.  It shares the trajectory math the motion generator
 * executes, so the estimate matches the real move to within one tick.
 */
#include "slew_ramp.h"

#include "mount_profile.h"
#include "motors_curve.h"

#include <math.h>

/* Nominal tick period (seconds), matching the generator's emission period.  The
 * exact value affects only the tick quantization of the result, not the
 * continuous duration. */
#define SLEW_NOMINAL_H (25e-6)

/* Estimated duration of a single-axis finite slew. */
float slew_ramp_duration(const SlewProfile *p, float distance_deg, float target_speed_dps) {
    /* Non-finite, negative-distance or negative-speed input is an error, not a
     * zero-duration move: return NaN so a caller can tell the difference. */
    if (!isfinite(distance_deg) || !isfinite(target_speed_dps)
        || distance_deg < 0.0f || target_speed_dps < 0.0f) {
        return NAN;
    }
    if (distance_deg == 0.0f || target_speed_dps == 0.0f) {
        return 0.0f;
    }

    /* The fine (canonical) resolution cannot sustain the coarse slew ceiling:
     * a short slew runs fine and is capped at the manual ceiling. */
    float v = target_speed_dps;
    if (distance_deg < p->gentle_distance_deg && v > mount_profile.max_manual_dps) {
        v = mount_profile.max_manual_dps;
    }
    if (!(p->accel_dps2 > 0.0f) || !(p->decel_dps2 > 0.0f)) {
        return NAN;
    }

    double steps_per_deg = (double) mount_profile.canonical_microsteps
                           * (double) mount_profile.gear_ratio
                           / (double) mount_profile.full_step_deg;
    int64_t distance = (int64_t) llround((double) distance_deg * steps_per_deg);

    curve_trajectory_t traj;
    if (!curve_plan_finite(distance,
                           (double) v * steps_per_deg,
                           (double) p->accel_dps2 * steps_per_deg,
                           (double) p->decel_dps2 * steps_per_deg,
                           SLEW_NOMINAL_H, &traj)) {
        return NAN;
    }
    return (float) ((double) traj.n_total * SLEW_NOMINAL_H);
}
