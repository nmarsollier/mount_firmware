/* Mount - mount_unpark.c
 *
 * Leave the parked state so pointing, tracking and sync are accepted again.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Reopen normal operation after a park. */
MountResult mount_unpark(void) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    MotorResultCode rc = motors_unpark();
    return motors_result_code_error_result(rc);
}
