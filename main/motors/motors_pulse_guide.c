/* Motors - motors_pulse_guide.c — arm a PulseGuide correction on one axis. */
#include "motors.h"
#include "motors_internal.h"

/* Arm a PulseGuide correction on RA (0) or DEC (1); refused while parked, in
 * ERROR, or without an active TRACKING session (D28). */
MotorResultCode motors_pulse_guide_start(int axis, float offset_dps, uint32_t duration_ms) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }
    /* PULSE_GUIDE requires an active TRACKING session (D28); a standalone guide is not a
     * MOUNT v3 operation. */
    if (motors_state.status != MOTORS_STATUS_TRACKING) {
        return MOTOR_ERR_NOT_READY;
    }
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    return motors_motion_guide(axis, offset_dps, duration_ms);
}
