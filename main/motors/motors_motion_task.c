/* Motors - motors_motion_task.c
 *
 * Motion entry points + the coordinator that closes each operation.
 *
 * The producer requests — go-to / home, tracking, MoveAxis and PulseGuide — land
 * here as direct functions that validate the request and publish the motion to
 * the GPTimer generator, which executes it autonomously.  A single coordinator
 * task owns the transitions back to a stable state: it finishes finite moves,
 * restores tracking, parks expired standalone guides and surfaces generator
 * faults.
 */

#include "motors_internal.h"

#include <math.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "MOTORS_MOTION_TASK";

#define MOTION_TASK_STACK_WORDS 4096
#define MOTION_TASK_PRIORITY    23

/* Coordinator cadence when no notification arrives (guide expiry, rest). */
#define MOTION_COORDINATOR_POLL_MS 50

/* Bounded window to confirm rest before publishing READY/PARKED/STOP. */
#define MOTION_REST_TIMEOUT_MS 200

TaskHandle_t motors_motion_task_handle = NULL;

/* TEMPORARY: wall-clock (µs) when the generator was last seen running; 0 while at
 * rest.  Used only by the stuck diagnostic. */
static int64_t s_running_since_us = 0;

/* =========================================================================
 * Common helpers
 * ========================================================================= */

/* True when both axes are mathematically and electrically stopped. */
static bool generator_at_rest(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshot(AXIS_RA, &ra);
    gen_hw_axis_snapshot(AXIS_DEC, &dec);
    return !ra.running && !dec.running && !ra.pulse_high && !dec.pulse_high;
}

/* Wait (bounded) until the generator confirms both axes are at rest. */
bool motors_wait_generator_rest(void) {
    for (int i = 0; i < MOTION_REST_TIMEOUT_MS; i++) {
        if (generator_at_rest()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return false;
}

/* True when the mount is already in ERROR, so a rejection caused by a concurrent
 * fault is not escalated into a hardware fault. */
static bool motors_error_latched(void) {
    bool error;
    portENTER_CRITICAL(&motors_state_lock);
    error = motors_status_is_error(motors_state.status);
    portEXIT_CRITICAL(&motors_state_lock);
    return error;
}

/* Load the configured axis limits into the generator. */
static void apply_generator_limits(void) {
    gen_hw_set_limits(AXIS_RA,
                      motors_deg_to_steps(motors_state.limits.ra_min),
                      motors_deg_to_steps(motors_state.limits.ra_max));
    gen_hw_set_limits(AXIS_DEC,
                      motors_deg_to_steps(motors_state.limits.dec_min),
                      motors_deg_to_steps(motors_state.limits.dec_max));
}

static int64_t round_to_multiple(int64_t v, int64_t m) {
    if (m <= 1) {
        return v;
    }
    int64_t mag = (v < 0) ? -v : v;
    int64_t q = mag / m;
    if ((mag % m) * 2 >= m) {
        q++;
    }
    int64_t res = q * m;
    return (v < 0) ? -res : res;
}

/* Snap a requested distance onto the active step grid, keeping the destination
 * inside the axis limits. */
static int64_t reachable_distance(int64_t distance, int64_t quantum,
                                  int64_t lo, int64_t hi, int64_t start) {
    if (quantum <= 1) {
        return distance;
    }
    int64_t snapped = round_to_multiple(distance, quantum);
    int64_t dest = start + snapped;
    if (dest > hi) {
        snapped = ((hi - start) / quantum) * quantum;
    } else if (dest < lo) {
        snapped = -(((start - lo) / quantum) * quantum);
    }
    return snapped;
}

/* Arm a PulseGuide correction on one axis, converting deg/s and ms into
 * generator ticks. */
static bool arm_guide(int axis, float offset_dps, uint32_t duration_ms) {
    double h = gen_hw_tick_period();
    int64_t guide_d1;
    if (!curve_q_from_double(motors_dps_to_steps_per_s((double) offset_dps) * h,
                             &guide_d1)) {
        return false;
    }
    int64_t duration_ticks = (int64_t) llround((double) duration_ms / 1000.0 / h);
    return gen_hw_guide(axis, guide_d1, duration_ticks);
}

/* Plan a finite slew trajectory for one axis (no load, no budget check).  Zero
 * distance yields an empty trajectory (count == 0). */
static bool plan_finite_axis(int64_t distance, float v_max_dps,
                             curve_trajectory_t *traj) {
    traj->count = 0;
    if (distance == 0) {
        return true;
    }
    if (v_max_dps <= 0.0f || !isfinite(v_max_dps)) {
        return false;
    }
    double h = gen_hw_tick_period();
    return curve_plan_finite(distance,
                             motors_dps_to_steps_per_s(v_max_dps),
                             motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2),
                             motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2),
                             h, traj);
}

/* Peak pulse rate (Hz) of a planned trajectory at `quantum`; 0 for an empty one. */
static double traj_peak_hz(const curve_trajectory_t *traj, uint32_t quantum) {
    if (traj->count == 0) {
        return 0.0;
    }
    return curve_q_to_double(traj->v_peak_d1) / (gen_hw_tick_period() * (double) quantum);
}

/* ── Generalized fine positioning ──────────────────────────────────────────
 *
 * A finite move has two phases: a primary displacement at the speed-policy
 * resolution, then a fine correction at the finest resolution (MRES 128,
 * quantum 2) that removes the residual between the primary's landing point and
 * the definitive destination.  The definitive destination is fixed at admission
 * — the closest representable position to the clamped target, on the
 * finest-resolution grid anchored at the actual executed start — and stays
 * invariant for the whole operation.  The correction is internal to the finite
 * move: no separate command and no exact-position flag.  HOME (target 0,0)
 * reaches the exact canonical origin through the same mechanism.
 */
typedef enum {
    FINE_NONE,      /* the primary already reached the definitive destination */
    FINE_PUBLISHED, /* the fine correction was published */
    FINE_FAILED,    /* the correction could not be planned/configured/published */
} FineResult;

static int64_t s_fine_def_ra;   /* definitive destination (fixed at admission) */
static int64_t s_fine_def_dec;
static bool    s_fine_armed;    /* primary published; fine correction pending */

/* Publish the fine correction at the finest resolution, moving the residual
 * between the executed (primary) position and the definitive destination.  The
 * destination is the invariant admitted at admission; it is never re-derived
 * from the executed position here. */
static FineResult fine_correction_publish(void) {
    motors_refresh_position();
    int64_t ra_res = s_fine_def_ra - motors_state.ra_steps;
    int64_t dec_res = s_fine_def_dec - motors_state.dec_steps;
    if (ra_res == 0 && dec_res == 0) {
        return FINE_NONE;
    }

    const uint16_t fine_m = MOTORS_MAX_MICROSTEPS;                 /* 128 */
    const int64_t  fine_q = (int64_t)(AXIS_CANONICAL_MICROSTEPS / fine_m);  /* 2 */

    /* Size the correction velocity from the normal pulse budget with the same
     * ~10% headroom the refined HOME used, then cap it at the profile's mechanical
     * slew ceiling: the finest resolution has the highest pulse rate per deg/s, so
     * the correction never runs at the absolute budget nor above max_slew_dps. */
    float fine_v = (float)(0.9 * (double) GEN_NORMAL_PULSE_HZ
                           * (double) mount_profile.full_step_deg
                           / ((double) mount_profile.gear_ratio * (double) fine_m));
    if (fine_v > mount_profile.max_slew_dps) {
        fine_v = mount_profile.max_slew_dps;
    }

    curve_trajectory_t ra_traj, dec_traj;
    bool planned = false;
    int attempts = 0;
    while (attempts++ < 4) {
        if (!plan_finite_axis(ra_res, fine_v, &ra_traj)
            || !plan_finite_axis(dec_res, fine_v, &dec_traj)) {
            return FINE_FAILED;
        }
        if (traj_peak_hz(&ra_traj, (uint32_t) fine_q)
                <= 0.9 * (double) GEN_NORMAL_PULSE_HZ
            && traj_peak_hz(&dec_traj, (uint32_t) fine_q)
                <= 0.9 * (double) GEN_NORMAL_PULSE_HZ) {
            planned = true;
            break;
        }
        fine_v *= 0.98f;   /* absorb planner tick quantization only */
    }
    if (!planned) {
        return FINE_FAILED;
    }
    if (!motors_microsteps_apply(fine_m)) {
        return FINE_FAILED;
    }
    if ((ra_res != 0 && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, (uint32_t) fine_q))
        || (dec_res != 0 && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, (uint32_t) fine_q))) {
        motors_enter_hardware_fault("fine correction trajectory load failed");
        return FINE_FAILED;
    }
    return FINE_PUBLISHED;
}

/* Select and apply the tracking resolution from the tracking rate plus the
 * configured per-axis guide rates (the worst speed each axis reaches during a
 * guide), with StealthChop.  Returns false on an infeasible resolution or a
 * failed driver switch. */
static bool tracking_begin(TrackingMode mode) {
    float rate = motors_get_tracking_speed(mode);
    MotorsGuideRates guides = motors_get_guide_rates();
    float need = fmaxf(rate + guides.ra, guides.dec);
    uint16_t m = motors_microsteps_select(need);
    if (m == 0) {
        ESP_LOGE(TAG, "tracking resolution infeasible for mode %d", (int) mode);
        return false;
    }
    return motors_microsteps_apply(m) && motors_chop_apply(TMC_CHOP_STEALTH);
}

/* Start the tracking velocity on RA and mark the mount as tracking. */
static bool tracking_publish(TrackingMode mode) {
    double h = gen_hw_tick_period();
    float rate = motors_get_tracking_speed(mode);
    uint32_t quantum = motors_steps_per_pulse();
    if (!gen_hw_load_velocity(AXIS_RA, motors_dps_to_steps_per_s(rate), h, quantum)
        || !gen_hw_load_velocity(AXIS_DEC, 0.0, h, quantum)) {
        return false;
    }
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        /* A concurrent ERROR must not be overwritten. */
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    motors_state.ra_speed = rate;
    motors_state.dec_speed = 0.0f;
    motors_state.status = MOTORS_STATUS_TRACKING;
    motors_state.tracking = mode;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

/* =========================================================================
 * Direct motion functions
 * ========================================================================= */

/* Restore the state after a rejected slew admission (an infeasible request or a
 * planning failure, NOT a hardware fault): clear the active-operation marker and
 * resume the paused tracking (or return to READY).  The driver resolution was not
 * yet touched, so the tracking resolution is still the active one. */
static void slew_reject_restore(TrackingMode resume) {
    portENTER_CRITICAL(&motors_admission_lock);
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_admission_lock);

    if (resume != TRACKING_NONE) {
        if (!tracking_begin(resume) || !tracking_publish(resume)) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("tracking restore failed");
            }
        }
    } else {
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }
}

/* Move both axes to an absolute or relative target — the go-to, axis-move and
 * home path.  Tracking is paused for the move and restored afterwards. */
MotorResultCode motors_motion_slew(float ra_target_deg, float dec_target_deg,
                                   float ra_speed, float dec_speed,
                                   bool relative, float ra_delta, float dec_delta) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* A go-to is exclusive and requires an open admission gate. */
    if (!motors_motion_admit(true, true)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    /* Pause tracking, remembering the mode to restore once the move completes.
     * A concurrent ERROR must not be overwritten. */
    TrackingMode resume = TRACKING_NONE;
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_state.status == MOTORS_STATUS_TRACKING
        && motors_state.tracking != TRACKING_NONE) {
        resume = motors_state.tracking;
    }
    motors_state.status = MOTORS_STATUS_SLEWING;
    motors_state.tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_state_lock);
    portENTER_CRITICAL(&motors_admission_lock);
    motors_resume_tracking = resume;
    portEXIT_CRITICAL(&motors_admission_lock);

    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("slew rest timeout");
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    motors_refresh_position();

    int64_t ra_target, dec_target;
    if (relative) {
        ra_target = motors_state.ra_steps + motors_deg_to_steps(ra_delta);
        dec_target = motors_state.dec_steps + motors_deg_to_steps(dec_delta);
    } else {
        ra_target = motors_deg_to_steps(ra_target_deg);
        dec_target = motors_deg_to_steps(dec_target_deg);
    }
    int64_t ra_lo = motors_deg_to_steps(motors_state.limits.ra_min);
    int64_t ra_hi = motors_deg_to_steps(motors_state.limits.ra_max);
    int64_t dec_lo = motors_deg_to_steps(motors_state.limits.dec_min);
    int64_t dec_hi = motors_deg_to_steps(motors_state.limits.dec_max);
    if (ra_target < ra_lo) ra_target = ra_lo;
    if (ra_target > ra_hi) ra_target = ra_hi;
    if (dec_target < dec_lo) dec_target = dec_lo;
    if (dec_target > dec_hi) dec_target = dec_hi;

    int64_t ra_start = motors_state.ra_steps;
    int64_t dec_start = motors_state.dec_steps;
    int64_t ra_dist_raw = ra_target - ra_start;
    int64_t dec_dist_raw = dec_target - dec_start;

    /* Exact HOME: the canonical origin (0,0) must be reachable exactly.  An odd
     * displacement (an odd starting position) cannot reach zero with the
     * supported pulse quanta (finest quantum 2), so it is rejected rather than
     * approximated. */
    if (ra_target == 0 && dec_target == 0
        && ((ra_dist_raw & 1) != 0 || (dec_dist_raw & 1) != 0)) {
        ESP_LOGE(TAG, "HOME origin not representable at the finest resolution");
        slew_reject_restore(resume);
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    int64_t ra_abs = (ra_dist_raw < 0) ? -ra_dist_raw : ra_dist_raw;
    int64_t dec_abs = (dec_dist_raw < 0) ? -dec_dist_raw : dec_dist_raw;

    /* Chopper mode follows the mechanical policy (SpreadCycle for large slews,
     * StealthChop otherwise), independently of the resolution.  HOME shares this
     * policy with every other Slew move. */
    bool spread = (fmaxf(motors_steps_to_deg(ra_abs),
                         motors_steps_to_deg(dec_abs))
                   > mount_profile.slew.gentle_distance_deg);

    /* The resolution is selected from the peak velocity each axis actually
     * reaches, common to both axes: a short triangular move peaks below the
     * cruise ceiling, so it can use a finer resolution.  Exact positioning is
     * completed afterwards by the internal fine correction, not by refining the
     * primary move's resolution. */
    float speed_cap = mount_profile.max_slew_dps;
    float ra_v = fminf(ra_speed, speed_cap);
    float dec_v = fminf(dec_speed, speed_cap);

    const double steps_per_deg = (double) AXIS_CANONICAL_MICROSTEPS
                                 * (double) mount_profile.gear_ratio
                                 / (double) mount_profile.full_step_deg;
    const double accel = motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2);
    const double decel = motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2);
    const double ra_peak = curve_peak_velocity(ra_dist_raw,
                                               motors_dps_to_steps_per_s(ra_v),
                                               accel, decel);
    const double dec_peak = curve_peak_velocity(dec_dist_raw,
                                                motors_dps_to_steps_per_s(dec_v),
                                                accel, decel);
    uint16_t m = motors_microsteps_select((float) (fmax(ra_peak, dec_peak) / steps_per_deg));
    if (m == 0) {
        ESP_LOGE(TAG, "slew resolution infeasible at minimum microsteps");
        slew_reject_restore(resume);
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Plan both definitive trajectories (after destination quantization) and
     * verify the peak pulse rate fits the budget before publishing either.  A
     * coarser resolution is retried when the definitive peak exceeds the budget. */
    curve_trajectory_t ra_traj, dec_traj;
    uint32_t quantum = 0;
    int64_t ra_dist = 0, dec_dist = 0;
    bool planned = false;
    int attempts = 0;
    while (m >= MOTORS_MIN_MICROSTEPS && attempts++ < 8) {
        quantum = (uint32_t) AXIS_CANONICAL_MICROSTEPS / (uint32_t) m;
        ra_dist = reachable_distance(ra_dist_raw, (int64_t) quantum,
                                     ra_lo, ra_hi, ra_start);
        dec_dist = reachable_distance(dec_dist_raw, (int64_t) quantum,
                                      dec_lo, dec_hi, dec_start);
        if (!plan_finite_axis(ra_dist, ra_v, &ra_traj)
            || !plan_finite_axis(dec_dist, dec_v, &dec_traj)) {
            break;
        }
        if (traj_peak_hz(&ra_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ
            && traj_peak_hz(&dec_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ) {
            planned = true;
            break;
        }
        if (m > MOTORS_MIN_MICROSTEPS) {
            m /= 2;          /* coarser resolution to fit the definitive peak */
        } else {
            break;
        }
    }
    if (!planned) {
        /* A mathematical impossibility detected before touching the drivers or
         * publishing any trajectory is a rejected request, not a hardware fault. */
        ESP_LOGE(TAG, "slew plan/verification failed at minimum microsteps");
        slew_reject_restore(resume);
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    if (!motors_microsteps_apply(m)
        || !motors_chop_apply(spread ? TMC_CHOP_SPREAD : TMC_CHOP_STEALTH)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    /* Definitive destination (fixed at admission): the closest representable
     * position to the clamped target on the finest-resolution grid anchored at the
     * actual executed start, clamped to the operational limits.  It stays
     * invariant for the whole operation: the fine correction targets it and the
     * final verification compares the executed position against it. */
    const int64_t fine_q = (int64_t)(AXIS_CANONICAL_MICROSTEPS / MOTORS_MAX_MICROSTEPS);
    s_fine_def_ra = ra_start + reachable_distance(ra_dist_raw, fine_q,
                                                  ra_lo, ra_hi, ra_start);
    s_fine_def_dec = dec_start + reachable_distance(dec_dist_raw, fine_q,
                                                    dec_lo, dec_hi, dec_start);
    s_fine_armed = true;

    if ((ra_dist != 0 && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, quantum))
        || (dec_dist != 0 && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, quantum))) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("slew trajectory load failed");
        }
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_speed = ra_speed;
    motors_state.dec_speed = dec_speed;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    return MOTOR_OK;
}

/* Start or stop continuous tracking. */
MotorResultCode motors_motion_tracking(TrackingMode mode) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("tracking rest timeout");
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!tracking_begin(mode)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    if (!tracking_publish(mode)) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("tracking publish failed");
        }
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_control_unlock();
    return MOTOR_OK;
}

/* Apply a MoveAxis setpoint: open a manual session (pausing tracking) and
 * publish the velocity to the generator. */
static MotorResultCode move_axis_apply(float ra_speed, float dec_speed, bool new_session) {
    if (new_session) {
        TrackingMode saved = TRACKING_NONE;
        portENTER_CRITICAL(&motors_state_lock);
        if (motors_status_is_error(motors_state.status)) {
            /* A concurrent ERROR must not be overwritten. */
            portEXIT_CRITICAL(&motors_state_lock);
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        if (motors_state.status == MOTORS_STATUS_TRACKING
            && motors_state.tracking != TRACKING_NONE) {
            saved = motors_state.tracking;
        }
        motors_state.status = MOTORS_STATUS_SLEWING;
        motors_state.tracking = TRACKING_NONE;
        portEXIT_CRITICAL(&motors_state_lock);
        if (saved != TRACKING_NONE) {
            portENTER_CRITICAL(&motors_admission_lock);
            if (motors_manual_move) {
                motors_saved_tracking = saved;
            }
            portEXIT_CRITICAL(&motors_admission_lock);
        }
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("move axis rest timeout");
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        /* The manual session's resolution is selected from the MoveAxis MRES-sizing
         * speed (3 deg/s, experimental), so any admissible setpoint (up to the
         * 2 deg/s functional limit) never needs a mid-session reconfiguration. */
        uint16_t m = motors_microsteps_select(MOTORS_MOVE_AXIS_MRES_DPS);
        if (m == 0 || !motors_microsteps_apply(m)
            || !motors_chop_apply(TMC_CHOP_STEALTH)) {
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        apply_generator_limits();
    }

    double h = gen_hw_tick_period();
    uint32_t quantum = motors_steps_per_pulse();
    if (!gen_hw_load_velocity(AXIS_RA, motors_dps_to_steps_per_s(ra_speed), h, quantum)
        || !gen_hw_load_velocity(AXIS_DEC, motors_dps_to_steps_per_s(dec_speed), h, quantum)) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("move axis velocity load failed");
        }
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_speed = fabsf(ra_speed);
    motors_state.dec_speed = fabsf(dec_speed);
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Drive both axes continuously at manual rates (MoveAxis / joystick). */
MotorResultCode motors_motion_move_axis(float ra_speed, float dec_speed) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    bool new_session;
    portENTER_CRITICAL(&motors_admission_lock);
    new_session = !motors_manual_move;
    motors_manual_setpoint_under_lock(ra_speed, dec_speed);
    portEXIT_CRITICAL(&motors_admission_lock);

    MotorResultCode rc = move_axis_apply(ra_speed, dec_speed, new_session);
    motors_control_unlock();
    return rc;
}

/* Drive a single axis continuously, preserving the other axis's rate. */
MotorResultCode motors_motion_move_axis_rate(int axis, float rate) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    /* Read the other axis, modify this one and decide (finish / update / open)
     * as one atomic step. */
    bool new_session = false;
    bool finalize = false;
    TrackingMode restore = TRACKING_NONE;
    float ra_new, dec_new;
    portENTER_CRITICAL(&motors_admission_lock);
    {
        float other = motors_manual_move
                      ? ((axis == 0) ? motors_move_axis_dec_dps : motors_move_axis_ra_dps)
                      : 0.0f;
        ra_new = (axis == 0) ? rate : other;
        dec_new = (axis == 1) ? rate : other;

        if (ra_new == 0.0f && dec_new == 0.0f) {
            if (motors_manual_move) {
                finalize = true;
                motors_manual_invalidate_locked(&restore);
            }
            /* else: redundant zero with no session — a no-op. */
        } else {
            new_session = !motors_manual_move;
            motors_manual_setpoint_under_lock(ra_new, dec_new);
        }
    }
    portEXIT_CRITICAL(&motors_admission_lock);

    if (finalize) {
        /* Both axes stopped — finish the manual session. */
        MotorResultCode rc = motors_manual_finish(restore);
        motors_control_unlock();
        return rc;
    }

    if (ra_new == 0.0f && dec_new == 0.0f) {
        /* Redundant zero with no session: do not cancel tracking or guiding. */
        motors_control_unlock();
        return MOTOR_OK;
    }

    MotorResultCode rc = move_axis_apply(ra_new, dec_new, new_session);
    motors_control_unlock();
    return rc;
}

/* Apply a short PulseGuide correction on one axis. */
MotorResultCode motors_motion_guide(int axis, float offset_dps, uint32_t duration_ms) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* A guide is refused while another operation is active, so the microstep
     * resolution is never switched mid-operation. */
    if (!motors_guide_admit()) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    double h = gen_hw_tick_period();

    /* The resolution that will carry this guide: a freshly selected one when both
     * axes are idle, otherwise the one already active (an in-flight correction on
     * the other axis is never interrupted by a reconfiguration). */
    gen_axis_snapshot_t snap;
    gen_hw_axis_snapshot(axis, &snap);
    uint16_t guide_mres;
    if (!snap.running) {
        gen_axis_snapshot_t other;
        gen_hw_axis_snapshot(axis ^ 1, &other);
        if (!other.running) {
            MotorsGuideRates guides = motors_get_guide_rates();
            guide_mres = motors_microsteps_select(fmaxf(guides.ra, guides.dec));
        } else {
            guide_mres = motors_microsteps_active();
        }
    } else {
        guide_mres = motors_microsteps_active();
    }

    /* Budget check BEFORE publishing anything: the guide's composed speed must
     * fit the resolution that will carry it.  The config path already rejects
     * incompatible rates; this closes any remaining race and never silently
     * limits the requested speed. */
    {
        MotorsStatus status;
        TrackingMode tracking;
        portENTER_CRITICAL(&motors_state_lock);
        status = motors_state.status;
        tracking = motors_state.tracking;
        portEXIT_CRITICAL(&motors_state_lock);

        float need = fabsf(offset_dps);
        if (status == MOTORS_STATUS_TRACKING && axis == AXIS_RA) {
            need += motors_get_tracking_speed(tracking);
        }
        if (guide_mres == 0 || motors_microsteps_select(need) < guide_mres) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    }

    /* Publish only after the viability checks pass: select the resolution (a
     * no-op when already active) and start an idle axis at zero velocity to
     * carry the pulse.  A rejected guide never touches the generator. */
    if (!snap.running) {
        if (!motors_microsteps_apply(guide_mres)
            || !motors_chop_apply(TMC_CHOP_STEALTH)) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        if (!gen_hw_load_velocity(axis, 0.0, h, motors_steps_per_pulse())) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
    }

    if (!arm_guide(axis, offset_dps, duration_ms)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.guide_truncated = false;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    if (motors_motion_task_handle) {
        xTaskNotifyGive(motors_motion_task_handle);   /* park the guide once it expires */
    }
    return MOTOR_OK;
}

/* =========================================================================
 * Coordinator
 * ========================================================================= */

/* Return a finished operation to READY and restore tracking — the coordinator
 * owns these transitions for both discrete operations and the MoveAxis session. */
static void coordinator_finalize(void) {
    if (!motors_control_lock()) {
        return;
    }

    /* Park idle axes whose standalone guide has expired. */
    if (motors_state.status == MOTORS_STATUS_READY) {
        for (int axis = 0; axis < 2; axis++) {
            gen_axis_snapshot_t snap;
            gen_hw_axis_snapshot(axis, &snap);
            if (snap.running && !snap.finite && !snap.guide_active
                && snap.pending_q < CURVE_Q_ONE) {
                gen_hw_stop_axis(axis);
            }
        }
    }

    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshot(AXIS_RA, &ra);
    gen_hw_axis_snapshot(AXIS_DEC, &dec);

    /* A non-finite axis (MoveAxis or tracking) stopped at the limit: stop both
     * axes and return the mount to READY, restoring any saved tracking. */
    if ((!ra.finite && ra.finish == GEN_FINISH_LIMIT)
        || (!dec.finite && dec.finish == GEN_FINISH_LIMIT)) {
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            /* The generator did not confirm rest after the limit stop: latch a
             * fault rather than publishing READY over a still-moving axis. */
            motors_enter_hardware_fault("limit stop: rest timeout");
            motors_control_unlock();
            return;
        }

        TrackingMode restore = TRACKING_NONE;
        portENTER_CRITICAL(&motors_admission_lock);
        if (motors_manual_move) {
            motors_manual_invalidate_locked(&restore);
        }
        portEXIT_CRITICAL(&motors_admission_lock);

        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);

        if (restore != TRACKING_NONE) {
            if (!tracking_begin(restore) || !tracking_publish(restore)) {
                if (!motors_error_latched()) {
                    motors_enter_hardware_fault("tracking restore failed");
                }
            }
        }

        motors_control_unlock();
        return;
    }

    /* An unexpected limit termination during a finite move cancels the whole
     * operation immediately (D18): stop the other axis too rather than waiting for
     * it to finish independently, drop the pending fine correction, and return to
     * READY with no tracking restore.  A normal completion at an admitted
     * representable boundary destination finishes with GEN_FINISH_DESTINATION and
     * is unaffected. */
    if ((ra.finite && ra.finish == GEN_FINISH_LIMIT)
        || (dec.finite && dec.finish == GEN_FINISH_LIMIT)) {
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("limit termination: rest timeout");
            motors_control_unlock();
            return;
        }
        s_fine_armed = false;
        portENTER_CRITICAL(&motors_admission_lock);
        motors_active_op = false;
        motors_resume_tracking = TRACKING_NONE;
        portEXIT_CRITICAL(&motors_admission_lock);
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    if (ra.running || dec.running) {
        /* TEMPORARY stuck detection: a finite trajectory should never stay running
         * this long.  Log the generator state once per minute of continuous
         * running so a stuck axis can be diagnosed on hardware.  Remove after the
         * root cause is fixed. */
        if (s_running_since_us == 0) {
            s_running_since_us = (int64_t) esp_timer_get_time();
        } else if ((int64_t) esp_timer_get_time() - s_running_since_us
                   > 60LL * 1000000LL) {
            ESP_LOGW(TAG,
                     "generator stuck: ra(run=%d fin=%d pulse=%d finish=%d "
                     "exec=%lld pend=%lld seg=%d/%d t=%lld/%lld q=%u "
                     "orig=%lld dest=%lld) "
                     "dec(run=%d fin=%d pulse=%d finish=%d "
                     "exec=%lld pend=%lld seg=%d/%d t=%lld/%lld q=%u "
                     "orig=%lld dest=%lld)",
                     (int) ra.running, (int) ra.finite, (int) ra.pulse_high,
                     (int) ra.finish, (long long) ra.executed,
                     (long long) (ra.pending_q / CURVE_Q_ONE),
                     (int) ra.seg, (int) ra.count, (long long) ra.t,
                     (long long) ra.n_total, (unsigned) ra.quantum,
                     (long long) (ra.origin_q / CURVE_Q_ONE),
                     (long long) (ra.dest_q / CURVE_Q_ONE),
                     (int) dec.running, (int) dec.finite, (int) dec.pulse_high,
                     (int) dec.finish, (long long) dec.executed,
                     (long long) (dec.pending_q / CURVE_Q_ONE),
                     (int) dec.seg, (int) dec.count, (long long) dec.t,
                     (long long) dec.n_total, (unsigned) dec.quantum,
                     (long long) (dec.origin_q / CURVE_Q_ONE),
                     (long long) (dec.dest_q / CURVE_Q_ONE));
            s_running_since_us = (int64_t) esp_timer_get_time();
        }
        motors_control_unlock();
        return;   /* still in flight */
    }

    /* Both axes at rest: the continuous-running window closes. */
    s_running_since_us = 0;

    bool active;
    TrackingMode resume;
    portENTER_CRITICAL(&motors_admission_lock);
    active = motors_active_op;
    resume = motors_resume_tracking;
    portEXIT_CRITICAL(&motors_admission_lock);

    /* Finite-operation completion only: publish the fine correction and verify the
     * executed position against the definitive destination.  A STOP, fault or limit
     * termination already cleared `active` (the executed position may legitimately
     * differ from the destination), and a MoveAxis session completion never sets it,
     * so neither runs a fine correction nor a position verification. */
    if (active) {
        if (s_fine_armed) {
            s_fine_armed = false;
            FineResult fr = fine_correction_publish();
            if (fr == FINE_PUBLISHED) {
                motors_control_unlock();
                return;   /* fine correction now running; the coordinator is re-notified */
            }
            if (fr == FINE_FAILED) {
                /* Failed fine correction is failed positioning, never success.  A
                 * hardware step that failed has already latched the fault; a planning
                 * or configuration failure latches it here.  No tracking restore. */
                if (!motors_error_latched()) {
                    motors_enter_hardware_fault("fine correction failed");
                }
                motors_control_unlock();
                return;
            }
            /* FINE_NONE: the primary already reached the definitive destination. */
        }

        /* Final verification against the definitive destination, only after a normal
         * completion.  A mismatch is a fault, never a silent success. */
        motors_refresh_position();
        if (motors_state.ra_steps != s_fine_def_ra
            || motors_state.dec_steps != s_fine_def_dec) {
            motors_enter_hardware_fault("final position verification failed");
            motors_control_unlock();
            return;
        }
    } else {
        /* A cancelled finite move or a MoveAxis session: drop any stale
         * fine-correction state; the tracking restore below still runs. */
        s_fine_armed = false;
    }

    portENTER_CRITICAL(&motors_admission_lock);
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_admission_lock);

    if (resume != TRACKING_NONE) {
        /* Restore tracking after the operation (finite or MoveAxis).  A failure here
         * is a fault, never a silent success. */
        if (!tracking_begin(resume) || !tracking_publish(resume)) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("tracking restore failed");
            }
        }
    } else if (active) {
        /* Finite operation with no tracking to restore → READY. */
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }

    motors_control_unlock();
}

/* The coordinator loop: surface generator faults and finish operations as the
 * generator notifies or the poll elapses. */
static void motors_motion_task_run(void *arg) {
    (void) arg;

    gen_hw_set_notify_task(xTaskGetCurrentTaskHandle());

    while (true) {
        if (gen_hw_fault()) {
            gen_hw_log_fault();
            motors_enter_hardware_fault("generator fault");
        }

        /* Finish operations and park expired guides; may block briefly against a
         * concurrent request. */
        coordinator_finalize();

        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MOTION_COORDINATOR_POLL_MS));
    }
}

/* Stop the generator immediately (the STOP/PARK abort) and wake the coordinator. */
void motors_motion_stop(void) {
    gen_hw_stop();
    if (motors_motion_task_handle) {
        xTaskNotifyGive(motors_motion_task_handle);
    }
}

/* Create the coordinator task. */
esp_err_t motors_motion_task_init(void) {
    if (xTaskCreatePinnedToCore(
        motors_motion_task_run,
        "motors_motion",
        MOTION_TASK_STACK_WORDS,
        NULL,
        MOTION_TASK_PRIORITY,
        &motors_motion_task_handle,
        1) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create motion task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
