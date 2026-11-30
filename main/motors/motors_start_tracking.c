/* Motors - motors_start_tracking.c — start continuous tracking. */
#include "motors.h"
#include "motors_internal.h"

/* Start continuous tracking in the chosen mode; TRACKING_NONE stops the mount. */
MotorResultCode motors_start_tracking(TrackingMode mode) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (mode == TRACKING_NONE) {
        return motors_stop();
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }
    return motors_motion_tracking(mode);
}
