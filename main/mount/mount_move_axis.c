/* Mount - mount_move_axis.c
 *
 * Relative single-axis moves, so operators can nudge one axis without knowing
 * its absolute position.
 */
#include "mount.h"
#include "mount_internal.h"
#include "motors.h"

/* Move the RA axis by `degrees` (relative), not crossing the axis limits. */
MountResult mount_move_axis_ra(float degrees, int speed_rate) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    if (degrees == 0.0f) {
        return mount_result_error("Degrees cannot be zero");
    }

    MotorResultCode rc = motors_slew_axis_ra(degrees, speed_rate);

    if (rc != MOTOR_OK) {
        return motors_result_code_error_result(rc);
    }

    return mount_result_ok();
}

/* Move the DEC axis by `degrees` (relative), not crossing the axis limits. */
MountResult mount_move_axis_dec(float degrees, int speed_rate) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    if (degrees == 0.0f) {
        return mount_result_error("Degrees cannot be zero");
    }

    MotorResultCode rc = motors_slew_axis_dec(degrees, speed_rate);

    if (rc != MOTOR_OK) {
        return motors_result_code_error_result(rc);
    }

    return mount_result_ok();
}
