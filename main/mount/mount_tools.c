/* Mount - mount_tools.c
 *
 * Uniform success/error results for every mount command, and translation of
 * motor result codes into client-facing messages.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"

/* Build a failed result carrying a client-facing message. */
MountResult mount_result_error(const char *message) {
    MountResult result = {
        .ok = false,
        .message = message
    };

    return result;
}

/* Build a successful result. */
MountResult mount_result_ok() {
    return (MountResult){.ok = true, .message = "OK"};
}

/* Translate a motor result code into a mount result with a readable message. */
MountResult motors_result_code_error_result(MotorResultCode rc) {
    switch (rc) {
        case MOTOR_OK:
            return mount_result_ok();
        case MOTOR_ERR_INVALID_AXIS:
            return mount_result_error("Invalid axis");
        case MOTOR_ERR_OUT_OF_RANGE:
            return mount_result_error("Target out of range");
        case MOTOR_ERR_NOT_READY:
            return mount_result_error("Motors not ready");
        case MOTOR_ERR_HARDWARE_ERROR:
            return mount_result_error_state();
        case MOTOR_ERR_PARKED:
            return mount_result_error("Mount is parked");
        case MOTOR_ERR_BUSY:
            return mount_result_error("Command queue full — try again");
        default:
            return mount_result_error("Motor error");
    }
}
