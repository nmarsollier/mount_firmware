/* Motors - motors_home.c — move the mount to the home position (0, 0). */
#include "motors.h"
#include "motors_internal.h"

/* Slew to HOME after stopping any current motion; refused while parked. */
MotorResultCode motors_home(void) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }

    MotorResultCode rc = motors_stop();
    if (rc != MOTOR_OK) {
        return rc;
    }

    float speed = motors_get_slewing_speed(0);
    return motors_motion_slew(0.0f, 0.0f, speed, speed, false, 0.0f, 0.0f, true);
}
