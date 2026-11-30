/* Mount - mount_home.c
 *
 * Drive the mount back to its home reference origin.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Start the return to home; the motion completes asynchronously. */
MountResult mount_home(void) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    MotorResultCode rc = motors_home();
    return motors_result_code_error_result(rc);
}
