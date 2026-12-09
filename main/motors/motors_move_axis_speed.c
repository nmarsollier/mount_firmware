/* Motors - motors_move_axis_speed.c
 *
 * Continuous MoveAxis motion (MoveAxis / joystick).  The setpoint is
 * authoritative: the newest value wins, and it is published directly to the step
 * generator as the manual session opens or updates.
 */

#include "motors.h"
#include "motors_internal.h"

#include <math.h>

volatile float motors_move_axis_ra_dps = 0.0f;
volatile float motors_move_axis_dec_dps = 0.0f;

volatile bool motors_manual_move = false;
TrackingMode motors_saved_tracking = TRACKING_NONE;

/* Validate and clamp a both-axis MoveAxis setpoint, then publish it.  All-zero
 * is a MoveAxis stop. */
MotorResultCode motors_set_move_axis_speed(float ra_speed, float dec_speed) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!isfinite(ra_speed) || !isfinite(dec_speed)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (ra_speed == 0.0f && dec_speed == 0.0f) {
        return motors_move_axis_stop();
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }

    /* Reject any setpoint outside the global MoveAxis limit; never clamp it. */
    if (ra_speed > mount_profile.max_manual_dps || ra_speed < -mount_profile.max_manual_dps
        || dec_speed > mount_profile.max_manual_dps || dec_speed < -mount_profile.max_manual_dps) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    return motors_motion_move_axis(ra_speed, dec_speed);
}

/* Stop the MoveAxis session and restore the tracking it paused; a no-op when no
 * session is active. */
MotorResultCode motors_move_axis_stop(void) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    TrackingMode restore = TRACKING_NONE;
    bool manual;
    portENTER_CRITICAL(&motors_admission_lock);
    manual = motors_manual_move;
    if (manual) {
        motors_manual_invalidate_locked(&restore);
    }
    portEXIT_CRITICAL(&motors_admission_lock);

    if (!manual) {
        motors_control_unlock();
        return MOTOR_OK;
    }

    MotorResultCode rc = motors_manual_finish(restore);
    motors_control_unlock();
    return rc;
}

/* Validate and clamp a single-axis rate and publish it. */
MotorResultCode motors_set_move_axis_rate(int axis, float rate) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (axis != 0 && axis != 1) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (!isfinite(rate)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }

    /* Reject a rate outside the global MoveAxis limit; never clamp it. */
    if (rate > mount_profile.max_manual_dps || rate < -mount_profile.max_manual_dps) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Zero and non-zero rates are unified into one atomic decision: finalize,
     * stop one axis, or open/update the session. */
    return motors_motion_move_axis_rate(axis, rate);
}
