/* Motors - motors_guide_rate.c
 *
 * Per-axis PulseGuide correction speeds (deg/s) and the compatibility predicate
 * that lets the protocol layer reject a guide-rate change that would exceed the
 * pulse budget of the resolution already selected for an active session.
 *
 * The rates live here (not in the mount layer) because the resolution selection
 * in motors_motion_task.c needs them, and the mount layer cannot be a dependency
 * of the motors layer.  The mount layer still owns the public 0..ceiling
 * validation and delegates the storage.
 *
 * The pair is read as a coherent snapshot (motors_get_guide_rates) and written
 * atomically against the active resolution (motors_set_guide_rates), so the
 * resolution selection never observes a half-updated pair and a config change is
 * never admitted between the compatibility check and the write.
 */
#include "motors.h"
#include "motors_internal.h"

#include <math.h>

/* Default guide rate: 0.5 x sidereal (the mount's out-of-the-box value). */
static float s_guide_rate_ra  = TRACKING_SPEED_SIDEREAL_DPS * 0.5f;
static float s_guide_rate_dec = TRACKING_SPEED_SIDEREAL_DPS * 0.5f;

MotorsGuideRates motors_get_guide_rates(void) {
    MotorsGuideRates r;
    portENTER_CRITICAL(&motors_state_lock);
    r.ra  = s_guide_rate_ra;
    r.dec = s_guide_rate_dec;
    portEXIT_CRITICAL(&motors_state_lock);
    return r;
}

bool motors_guide_rates_fit(float ra_rate, float dec_rate) {
    MotorsState st = motors_current_state();

    if (st.status == MOTORS_STATUS_TRACKING) {
        /* RA carries the tracking rate plus its guide offset; DEC only its
         * offset.  The common resolution must fit the larger of the two. */
        float need = fmaxf(motors_get_tracking_speed(st.tracking) + ra_rate,
                           dec_rate);
        return motors_microsteps_select(need) >= motors_microsteps_active();
    }

    if (st.guiding) {
        /* An independent PulseGuide correction is in flight: the resolution was
         * selected from the configured guide rates and must not be reconfigured
         * mid-correction. */
        float need = fmaxf(ra_rate, dec_rate);
        return motors_microsteps_select(need) >= motors_microsteps_active();
    }

    /* Idle or MoveAxis: the resolution is re-selected later (per-guide, or from
     * the manual ceiling), so every admissible rate fits. */
    return true;
}

bool motors_set_guide_rates(float ra_rate, float dec_rate) {
    if (!motors_control_lock()) {
        return false;
    }

    bool ok = motors_guide_rates_fit(ra_rate, dec_rate);
    if (ok) {
        portENTER_CRITICAL(&motors_state_lock);
        s_guide_rate_ra  = ra_rate;
        s_guide_rate_dec = dec_rate;
        portEXIT_CRITICAL(&motors_state_lock);
    }

    motors_control_unlock();
    return ok;
}
