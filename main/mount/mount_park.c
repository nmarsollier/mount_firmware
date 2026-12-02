/* Mount - mount_park.c
 *
 * Park the mount: settle it into a safe rest position with tracking disabled.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Park the mount. Idempotent when already PARKED. */
MountResult mount_park(void) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    if (motors_current_state().status == MOTORS_STATUS_PARKED) {
        return mount_result_ok();
    }

    MotorResultCode rc = motors_park();
    return motors_result_code_error_result(rc);
}
