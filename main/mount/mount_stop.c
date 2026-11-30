/* Mount - mount_stop.c
 *
 * Abort any active motion and return the mount to a READY state, ready for the
 * next command.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Stop all motion immediately (the STOP request). */
MountResult mount_stop(void) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    MotorResultCode rc = motors_stop();
    if (rc != MOTOR_OK) {
        return motors_result_code_error_result(rc);
    }

    return mount_result_ok();
}
