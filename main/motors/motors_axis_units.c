/* Motion — axis_units.c
 *
 * The one degrees <-> canonical-microstep scale of a mount.  Geometry and
 * motors both convert through it, so they agree on quantization near the
 * mechanical limits.
 */
#include "motors_internal.h"

#include <math.h>
#include <stddef.h>

#include "profiles.h"

/* Degrees of axis travel per canonical microstep, from the profile's mechanical
 * scale. */
double motors_axis_deg_per_step(void) {
    return (double) mount_profile.full_step_deg
           / ((double) MOTORS_AXIS_CANONICAL_MICROSTEPS * (double) mount_profile.gear_ratio);
}

/* Convert an angle to the nearest canonical microstep count. */
bool motors_axis_deg_to_steps(double degrees, int64_t *out_steps) {
    if (out_steps == NULL) {
        return false;
    }
    /* Non-finite input has no representable step count. */
    if (!isfinite(degrees)) {
        return false;
    }
    double step = motors_axis_deg_per_step();
    double steps = degrees / step + (degrees >= 0.0 ? 0.5 : -0.5);
    /* Reject an out-of-range result rather than saturate it: a caller must be
     * able to tell an invalid conversion from a real position. */
    if (steps >= 9223372036854775808.0 || steps < -9223372036854775808.0) {
        return false;   /* overflow */
    }
    *out_steps = (int64_t) steps;
    return true;
}

/* Angle in degrees for a canonical microstep count. */
double motors_axis_steps_to_deg(int64_t steps) {
    return (double) steps * motors_axis_deg_per_step();
}
