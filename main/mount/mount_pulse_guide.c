/* Mount - mount_pulse_guide.c
 *
 * PulseGuide: translate astronomical directions (North/South/East/West) into
 * signed corrections on the physical axes, superimposed on tracking. Also owns
 * the per-axis guide rates.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"
#include "mount_profile.h"

#include <math.h>

#include "esp_log.h"

static const char *TAG = "MOUNT_PULSE_GUIDE";

/* Nudge the sky position one step in `direction`, for `duration_ms`, without
 * disturbing tracking. Refused when the axis's guide rate is zero. */
MountResult mount_pulse_guide(GuideDirection direction, uint32_t duration_ms) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    /* PulseGuide is only valid in READY (calibration) or TRACKING (guiding). */
    MotorsState state = motors_current_state();
    if (state.status != MOTORS_STATUS_READY &&
        state.status != MOTORS_STATUS_TRACKING) {
        ESP_LOGW(TAG, "Rejected: mount status=%s",
                 motors_status_to_string(state.status));
        return mount_result_error("Mount not ready for PulseGuide");
    }

    if (duration_ms == 0 || duration_ms > 30000) {
        return mount_result_error("Duration out of range (1-30000 ms)");
    }

    MotorsGuideRates rates = mount_get_guide_rates();
    float ra_rate = rates.ra;
    float dec_rate = rates.dec;

    MotorResultCode rc;
    switch (direction) {
    case GUIDE_DIRECTION_EAST:
        /* +mechanical RA reduces celestial RA (RA = LST - HA, HA grows with
         * RA axis), i.e. it moves west.  So east is -mechanical RA.
         * See axis_to_equatorial(). */
        if (ra_rate <= 0.0f) {
            ESP_LOGW(TAG, "Rejected: RA guide rate is zero (guiding disabled)");
            return mount_result_error("RA guide rate is zero — guiding disabled");
        }
        rc = motors_pulse_guide_start(0, -ra_rate, duration_ms);
        break;
    case GUIDE_DIRECTION_WEST:
        if (ra_rate <= 0.0f) {
            ESP_LOGW(TAG, "Rejected: RA guide rate is zero (guiding disabled)");
            return mount_result_error("RA guide rate is zero — guiding disabled");
        }
        rc = motors_pulse_guide_start(0,  ra_rate, duration_ms);
        break;
    case GUIDE_DIRECTION_NORTH:
    case GUIDE_DIRECTION_SOUTH: {
        if (dec_rate <= 0.0f) {
            ESP_LOGW(TAG, "Rejected: DEC guide rate is zero (guiding disabled)");
            return mount_result_error("DEC guide rate is zero — guiding disabled");
        }

        float dec_axis_deg = motors_get_dec_deg();
        float north_sign;
        if (mount_profile.geometry == GEOMETRY_FORK) {
            /* Fork: the mechanical DEC sign is the derivative dδ/dD at the
             * current position = -p·sign(sin D), p = +1 north / -1 south. */
            float p = (mount_internal_state.lat > 0.0f) ? 1.0f : -1.0f;
            float sD = sinf(dec_axis_deg * (float) M_PI / 180.0f);
            north_sign = (sD >= 0.0f ? 1.0f : -1.0f) * (-p);
        } else {
            /* German: North (increasing celestial DEC) maps to +mechanical DEC
             * on the east side of the pier (dec_axis >= 0) and to -mechanical
             * DEC on the west side (dec_axis < 0). */
            north_sign = (dec_axis_deg >= 0.0f) ? 1.0f : -1.0f;
        }
        float offset = (direction == GUIDE_DIRECTION_NORTH)
                       ?  dec_rate * north_sign
                       : -dec_rate * north_sign;

        if (mount_profile.geometry == GEOMETRY_FORK) {
            /* Reject a pulse whose signed DEC excursion reaches or crosses a
             * celestial pole (D = 180°·n), or would exceed the mechanical
             * limit — a truncated move must be a clear rejection. */
            float arc_deg = offset * (duration_ms / 1000.0f);
            float pole_eps = motors_steps_to_deg(1);   /* one microstep */
            float d_start = dec_axis_deg;
            float d_end = dec_axis_deg + arc_deg;
            float a = fminf(d_start, d_end) - pole_eps;
            float b = fmaxf(d_start, d_end) + pole_eps;
            int n_lo = (int) ceilf(a / 180.0f);
            int n_hi = (int) floorf(b / 180.0f);
            if (n_lo <= n_hi) {
                ESP_LOGW(TAG, "Rejected: DEC pulse crosses the celestial pole");
                return mount_result_error("Guide would cross the pole");
            }
            if (d_end > state.limits.dec_max || d_end < state.limits.dec_min) {
                ESP_LOGW(TAG, "Rejected: DEC guide would exceed the limit");
                return mount_result_error("Guide would exceed the DEC limit");
            }
        }

        rc = motors_pulse_guide_start(1, offset, duration_ms);
        break;
    }
    default:
        return mount_result_error("Invalid guide direction");
    }

    return motors_result_code_error_result(rc);
}

/* ── Guide rate storage (deg/s) — per axis ──
 *
 * The physical guide speeds are stored in the motors layer (the resolution
 * selection needs them); this module owns the public validation and delegates.
 */

/* True when `rate_dps` is a finite guide rate within the accepted range. */
bool mount_guide_rate_is_valid(float rate_dps) {
    return isfinite(rate_dps)
           && rate_dps >= 0.0f
           && rate_dps <= MOUNT_MAX_GUIDE_RATE_DPS;
}

/* Store both guide rates together; rejects (and keeps both old values) when
 * either is invalid or the pair is incompatible with the active resolution. */
bool mount_set_guide_rates(float ra_rate, float dec_rate) {
    if (!mount_guide_rate_is_valid(ra_rate)
        || !mount_guide_rate_is_valid(dec_rate)) {
        return false;
    }
    return motors_set_guide_rates(ra_rate, dec_rate);
}

/* Coherent snapshot of both guide rates. */
MotorsGuideRates mount_get_guide_rates(void) {
    return motors_get_guide_rates();
}
