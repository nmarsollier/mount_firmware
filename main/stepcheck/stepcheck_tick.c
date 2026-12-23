/* Step-check - stepcheck_tick.c
 *
 * The ~1 Hz evaluation tick (driven by the runtime loop).  Every tick it extends the emitted
 * counter A (from the generator ISR) to uint64_t and, while an axis is in a valid constant-velocity
 * Fine state, accumulates the independent fractional reference C (expected) and the matching
 * emitted/detected deltas.  The detected counter B (from PCNT) is extended only when the PCNT
 * physical detection is available; its absence never disables the mathematical A−C reference.
 * A change of the motors measurement epoch (a guide or a base/manual change that started and
 * finished between two ticks) invalidates the window even when the instantaneous snapshot looks
 * unchanged.
 */

#include "stepcheck_internal.h"

#include <math.h>

#include "esp_timer.h"

/* Update one axis for the interval since the previous tick.  The caller holds
 * stepcheck_lock. */
static void stepcheck_axis_tick(int axis, uint32_t emitted_raw, int detected_val,
                                bool detected_ok, int64_t dt_us,
                                const motors_state_snapshot_t *snap) {
    stepcheck_axis_t *ax = &stepcheck_axes[axis];

    /* Counter A (emitted): extend the 32-bit generator counter to uint64_t, keeping the
     * per-tick delta for the valid-period accumulation. */
    const uint32_t d_emitted = stepcheck_u32_delta(ax->emitted_raw, emitted_raw);
    ax->emitted_total += d_emitted;
    ax->emitted_raw = emitted_raw;

    /* Counter B (detected): extend the 32-bit accumulated PCNT count to uint64_t, only when the
     * detection is present.  An unavailable/failed read contributes no delta — never a fictitious
     * increment — and never disables the mathematical reference. */
    uint32_t d_detected = 0;
    if (detected_ok) {
        const uint32_t detected_cur = (uint32_t) detected_val;
        d_detected = stepcheck_u32_delta(ax->detected_raw, detected_cur);
        ax->detected_total += d_detected;
        ax->detected_raw = detected_cur;
    }

    if (snap == NULL) {
        if (ax->valid == STEPCHECK_VALID_MEASURING) {
            ax->valid = STEPCHECK_VALID_INVALIDATED;
        }
        return;
    }

    /* A measurement-condition change between ticks (a short guide that started and finished
     * within one sample interval) is signalled by the motors epoch. */
    const bool epoch_changed = (snap->measurement_epoch != ax->epoch);
    ax->epoch = snap->measurement_epoch;

    const bool is_ra = (axis == AXIS_RA);
    const double target_dps = is_ra ? (double) snap->ra_limited_dps
                                    : (double) snap->dec_limited_dps;
    const double exec_dps   = is_ra ? (double) snap->ra_exec_dps
                                    : (double) snap->dec_exec_dps;
    const bool guide_active = is_ra ? snap->pulse_guide_ra_active
                                    : snap->pulse_guide_dec_active;
    const bool manual_active = is_ra ? snap->move_axis_ra_active
                                     : snap->move_axis_dec_active;

    const bool measuring = stepcheck_measure_condition(
        snap->status, snap->active_config, guide_active, manual_active,
        target_dps, exec_dps, STEPCHECK_VELOCITY_EPSILON_DPS);
    const int dir = (target_dps > 0.0) ? 1 : (target_dps < 0.0) ? -1 : 0;

    if (!measuring) {
        if (ax->valid == STEPCHECK_VALID_MEASURING) {
            ax->valid = STEPCHECK_VALID_INVALIDATED;
        }
        return;
    }

    if (ax->valid == STEPCHECK_VALID_MEASURING) {
        /* A constant-velocity window stays valid only while the conditions (epoch, commanded
         * velocity and direction) are unchanged — a change would mix two different rates. */
        if (epoch_changed
            || fabs(target_dps - ax->velocity_dps) > STEPCHECK_VELOCITY_EPSILON_DPS
            || dir != ax->dir) {
            ax->valid = STEPCHECK_VALID_INVALIDATED;
            return;
        }
    } else {
        /* Open a fresh measuring window; the session accumulators are kept. */
        ax->valid = STEPCHECK_VALID_MEASURING;
        ax->velocity_dps = target_dps;
        ax->dir = dir;
        return;   /* the open tick establishes the baseline, no accumulation */
    }

    /* Accumulate the valid-period references.  C (expected) uses the commanded velocity and the
     * mechanical/microstep scale, independent of the generator's internal accumulator. */
    const double hz = stepcheck_expected_hz(
        target_dps, motors_microsteps_active(),
        (double) mount_profile.gear_ratio, (double) mount_profile.full_step_deg);
    ax->expected += hz * ((double) dt_us / 1000000.0);
    ax->emitted_valid += (int64_t) d_emitted;
    if (detected_ok) {
        ax->detected_valid += (int64_t) d_detected;
    }
    ax->elapsed_us += dt_us;
}

void stepcheck_tick(void) {
    if (!stepcheck_running) {
        return;
    }

    const int64_t now_us = (int64_t) esp_timer_get_time();
    int64_t dt_us = now_us - stepcheck_last_tick_us;
    stepcheck_last_tick_us = now_us;
    if (dt_us < 0) {
        dt_us = 0;
    }

    uint32_t emitted[2];
    motors_emitted_pulses(&emitted[AXIS_RA], &emitted[AXIS_DEC]);

    int detected[2] = {0, 0};
    bool detected_ok[2] = {false, false};
    if (stepcheck_pcnt_available) {
        detected_ok[AXIS_RA] = (stepcheck_pcnt_read(AXIS_RA, &detected[AXIS_RA]) == ESP_OK);
        detected_ok[AXIS_DEC] = (stepcheck_pcnt_read(AXIS_DEC, &detected[AXIS_DEC]) == ESP_OK);
    }

    motors_state_snapshot_t snap;
    const bool have_snap = motors_state_snapshot(&snap);

    portENTER_CRITICAL(&stepcheck_lock);
    stepcheck_axis_tick(AXIS_RA, emitted[AXIS_RA], detected[AXIS_RA], detected_ok[AXIS_RA],
                        dt_us, have_snap ? &snap : NULL);
    stepcheck_axis_tick(AXIS_DEC, emitted[AXIS_DEC], detected[AXIS_DEC], detected_ok[AXIS_DEC],
                        dt_us, have_snap ? &snap : NULL);
    portEXIT_CRITICAL(&stepcheck_lock);
}
