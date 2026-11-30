#pragma once

#include "mount_profile.h"   /* SlewProfile */

/*
 * Slew duration — the closed-form time a finite slew takes under the time-based
 * trapezoidal/triangular profile (constant acceleration, zero start and end
 * velocity).
 *
 * Geometry uses it to estimate when a goto arrives, so the sky motion during
 * the slew can be compensated.
 */

/* Estimated duration (seconds) of a single-axis finite slew of `distance_deg`
 * at `speed_dps`.  Returns NaN for invalid inputs (non-finite, negative distance
 * or speed) and 0 for a zero-length move.  The speed is capped to the fine
 * resolution's safe ceiling when the move is short enough to run fine. */
float slew_ramp_duration(const SlewProfile *p, float distance_deg,
                         float target_speed_dps);
