/* Step-check - stepcheck_expect.c
 *
 * Pure diagnostic math (no ESP-IDF, no hardware): the independent expected-pulse
 * reference, the wrap-correct unsigned delta used to extend the 32-bit raw
 * counters to uint64_t, and the constant-velocity Fine measuring predicate.  Kept
 * pure so the host unit tests can exercise the arithmetic and the invalidation
 * decision without hardware.
 */

#include "stepcheck_internal.h"

#include <math.h>

uint32_t stepcheck_u32_delta(uint32_t prev, uint32_t cur) {
    /* Unsigned subtraction wraps modulo 2^32, so cur - prev is the correct pulse
     * count even when `cur` wrapped below `prev` (as long as fewer than 2^32
     * pulses elapsed between the two reads). */
    return cur - prev;
}

double stepcheck_expected_hz(double velocity_dps, uint16_t mres,
                             double gear_ratio, double full_step_deg) {
    /* f_step = |v| · gear_ratio · mres / full_step_deg — the same identity the
     * pulse-budget admission uses, computed independently of the generator. */
    if (!isfinite(velocity_dps) || mres == 0 || !(gear_ratio > 0.0)
        || !(full_step_deg > 0.0)) {
        return 0.0;
    }
    return fabs(velocity_dps) * (double) mres * gear_ratio / full_step_deg;
}

bool stepcheck_measure_condition(MotorsStatus status, int active_config,
                                 bool guide_active, bool move_axis_active,
                                 double target_dps, double exec_dps,
                                 double velocity_epsilon) {
    /* A valid measurement window is an established Fine continuous session with a
     * nonzero, settled, constant velocity and no timed/manual correction.  Any
     * other mode (slew, High, guide, manual, acceleration) invalidates it. */
    if (status != MOTORS_STATUS_TRACKING) {
        return false;
    }
    if (active_config != 0) {   /* 0 = Fine (motors_state_snapshot_t encoding) */
        return false;
    }
    if (guide_active || move_axis_active) {
        return false;
    }
    if (!isfinite(target_dps) || fabs(target_dps) <= velocity_epsilon) {
        return false;   /* no commanded motion to verify */
    }
    if (!isfinite(exec_dps) || fabs(exec_dps - target_dps) > velocity_epsilon) {
        return false;   /* still transitioning / not settled */
    }
    return true;
}
