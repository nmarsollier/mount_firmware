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

/* Plan and publish a finite slew trajectory for one axis.  Zero distance is a
 * no-op. */
static bool load_finite_axis(int axis, int64_t distance, uint32_t quantum,
                             float v_max_dps) {
    if (distance == 0) {
        return true;
    }
    if (v_max_dps <= 0.0f || !isfinite(v_max_dps)) {
        return false;
    }
    double h = gen_hw_tick_period();
    curve_trajectory_t traj;
    if (!curve_plan_finite(distance,
                           motors_dps_to_steps_per_s(v_max_dps),
                           motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2),
                           motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2),
                           h, &traj)) {
        return false;
    }
    return gen_hw_load_trajectory(axis, &traj, quantum);
}

/* Start the tracking velocity on RA and mark the mount as tracking. */
static bool tracking_publish(TrackingMode mode) {
    double h = gen_hw_tick_period();
    float rate = motors_get_tracking_speed(mode);
    if (!gen_hw_load_velocity(AXIS_RA, motors_dps_to_steps_per_s(rate), h, 1)
        || !gen_hw_load_velocity(AXIS_DEC, 0.0, h, 1)) {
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

/* Move both axes to an absolute or relative target — the go-to, axis-move and
 * home path.  Tracking is paused for the move and restored afterwards. */
MotorResultCode motors_motion_slew(float ra_target_deg, float dec_target_deg,
                                   float ra_speed, float dec_speed,
                                   bool relative, float ra_delta, float dec_delta,
                                   bool home) {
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
    int64_t ra_abs = (ra_dist_raw < 0) ? -ra_dist_raw : ra_dist_raw;
    int64_t dec_abs = (dec_dist_raw < 0) ? -dec_dist_raw : dec_dist_raw;

    /* Large moves use the coarse resolution; small moves (and home) stay fine. */
    bool coarse = !home
                  && (fmaxf(motors_steps_to_deg(ra_abs),
                            motors_steps_to_deg(dec_abs))
                      > mount_profile.slew.gentle_distance_deg);
    if (!motors_microsteps_prepare(coarse)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    uint32_t quantum = motors_steps_per_pulse();

    int64_t ra_dist = reachable_distance(ra_dist_raw, (int64_t) quantum,
                                         ra_lo, ra_hi, ra_start);
    int64_t dec_dist = reachable_distance(dec_dist_raw, (int64_t) quantum,
                                          dec_lo, dec_hi, dec_start);

    float v_cap = coarse ? mount_profile.max_slew_dps : mount_profile.max_manual_dps;
    float ra_v = fminf(ra_speed, v_cap);
    float dec_v = fminf(dec_speed, v_cap);

    apply_generator_limits();

    if (!load_finite_axis(AXIS_RA, ra_dist, quantum, ra_v)
        || !load_finite_axis(AXIS_DEC, dec_dist, quantum, dec_v)) {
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
    if (!motors_microsteps_prepare(false)) {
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
        if (!motors_microsteps_prepare(false)) {
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        apply_generator_limits();
    }

    double h = gen_hw_tick_period();
    if (!gen_hw_load_velocity(AXIS_RA, motors_dps_to_steps_per_s(ra_speed), h, 1)
        || !gen_hw_load_velocity(AXIS_DEC, motors_dps_to_steps_per_s(dec_speed), h, 1)) {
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

    /* A guide on an idle axis needs that axis running at fine resolution to
     * produce single-step corrections. */
    gen_axis_snapshot_t snap;
    gen_hw_axis_snapshot(axis, &snap);
    if (!snap.running) {
        if (!motors_microsteps_prepare(false)) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        if (!gen_hw_load_velocity(axis, 0.0, h, 1)) {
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
            if (!motors_microsteps_prepare(false) || !tracking_publish(restore)) {
                if (!motors_error_latched()) {
                    motors_enter_hardware_fault("tracking restore failed");
                }
            }
        }

        motors_control_unlock();
        return;
    }

    if (ra.running || dec.running) {
        motors_control_unlock();
        return;   /* still in flight */
    }

    bool active;
    TrackingMode resume;
    portENTER_CRITICAL(&motors_admission_lock);
    active = motors_active_op;
    resume = motors_resume_tracking;
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_admission_lock);

    if (resume != TRACKING_NONE) {
        /* Restore tracking after the operation.  A failure here is a fault,
         * never a silent success. */
        if (!motors_microsteps_prepare(false) || !tracking_publish(resume)) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("tracking restore failed");
            }
        }
    } else if (active) {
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
