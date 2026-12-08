/* Mount - mount_limits.c
 *
 * Define the mechanical axis limits and the home reference from the current
 * physical position, driven by an operator action string. Refused while the
 * motors are in ERROR.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors/motors.h"

#include <string.h>

/* Redefine an axis limit or the home reference from the current position.
 * "set_home" moves the safety origin, so it is only for explicit operator
 * requests — never an automatic correction. */
MountResult mount_limits_set(const char *action) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    if (action == NULL) {
        return mount_result_error("Missing action");
    }

    if (strcmp(action, "set_home") == 0) {
        if (motors_set_current_as_home() != MOTOR_OK) {
            return mount_result_error("Stop failed");
        }
    } else if (strcmp(action, "set_ra_left") == 0) {
        if (!motors_set_current_as_ra_left_limit()) {
            return mount_result_error("Invalid limit");
        }
    } else if (strcmp(action, "set_ra_right") == 0) {
        if (!motors_set_current_as_ra_right_limit()) {
            return mount_result_error("Invalid limit");
        }
    } else if (strcmp(action, "set_dec_left") == 0) {
        if (!motors_set_current_as_dec_left_limit()) {
            return mount_result_error("Invalid limit");
        }
    } else if (strcmp(action, "set_dec_right") == 0) {
        if (!motors_set_current_as_dec_right_limit()) {
            return mount_result_error("Invalid limit");
        }
    } else if (strcmp(action, "clear_limits") == 0) {
        if (!motors_limits_reset()) {
            return mount_result_error("Stop failed");
        }
    } else {
        return mount_result_error("Unknown action");
    }

    return mount_result_ok();
}
