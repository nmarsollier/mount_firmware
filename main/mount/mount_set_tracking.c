/* Mount - mount_set_tracking.c
 *
 * Select how the mount compensates for the sky's apparent motion during an
 * observation, subject to the current mount state.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Start tracking in the requested mode (or stop it with none). */
MountResult mount_set_tracking(TrackingMode tracking) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    MotorResultCode rc = motors_start_tracking(tracking);
    if (rc != MOTOR_OK) {
        return motors_result_code_error_result(rc);
    }

    return mount_result_ok();
}
