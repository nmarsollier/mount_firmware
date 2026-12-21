/* Motors - motors_microsteps.c
 *
 * Physical microstep resolution application.  The resolution is fixed per mechanical
 * configuration (Fine/High).  The chopper is always StealthChop: the TMC2209 drivers are
 * configured to force StealthChop (TPWMTHRS = 0) at init and never switch at runtime.
 *
 * The step counters stay in canonical units (MOTORS_AXIS_CANONICAL_MICROSTEPS); the
 * generator emits physical pulses through motors_steps_per_pulse().  The active
 * resolution is owned by the TMC layer, which only records a value after
 * verifying it on the driver — so it is always the real one.
 */
#include "motors_internal.h"

#include <math.h>

#include "tmc.h"

/* Active microstep resolution on both drivers. */
uint16_t motors_microsteps_active(void) {
    return tmc2209_get_microsteps();
}

/* Canonical steps represented by one emitted pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void) {
    /* Precondition: the active resolution is verified (non-zero).  The caller
     * (motors_config_apply) refuses motion before this is ever reached. */
    return (uint32_t) MOTORS_AXIS_CANONICAL_MICROSTEPS
           / (uint32_t) tmc2209_get_microsteps();
}

/* Steps per degree-per-second for an explicit mechanical scale. */
double motors_steps_per_dps(double gear_ratio, double full_step_deg) {
    return gear_ratio / full_step_deg;
}

/*
 * Pulse-budget admission check for an explicit scale.  Double-precision: the admission
 * boundary comparison must not shift because a composed velocity was rounded through a
 * float.  This is the single source of truth for the pulse-budget formula
 * (f_STEP = |v| × R × MRES / θ), shared by the admission check and the capability query.
 */
bool motors_microsteps_fits_for(double max_speed_dps, double steps_per_dps,
                                uint16_t microsteps) {
    if (!(max_speed_dps >= 0.0) || !isfinite(max_speed_dps) || microsteps == 0) {
        return false;   /* negative / non-finite / unset resolution never fits */
    }
    return max_speed_dps * steps_per_dps * (double) microsteps
           <= (double) GEN_NORMAL_PULSE_HZ;
}

/*
 * True when the physical STEP rate for `max_speed_dps` at `microsteps` stays within the
 * generator's normal pulse budget (see motors_microsteps_fits_for).
 */
bool motors_microsteps_fits(double max_speed_dps, uint16_t microsteps) {
    return motors_microsteps_fits_for(
        max_speed_dps,
        motors_steps_per_dps((double) mount_profile.gear_ratio,
                             (double) mount_profile.full_step_deg),
        microsteps);
}

