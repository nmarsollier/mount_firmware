/* Motors - motors_park.c
 *
 * Park both axes immediately.  Stops the motion and publishes PARKED only after
 * the generator confirms rest.
 */
#include "motors.h"
#include "motors_internal.h"

/* Park both axes: stop and confirm rest, then publish PARKED.  A concurrent
 * fault is reported, never masked by a successful park. */
MotorResultCode motors_park(void) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* PARK is admitted from REST, TRACKING and SLEWING.  ERROR is rejected and the fault
     * preserved (PARK never hides an ERROR); an already-parked mount is an idempotent no-op. */
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_OK;
    }

    MotorResultCode rc = motors_stop_and_wait();
    if (rc != MOTOR_OK) {
        motors_control_unlock();
        return rc;
    }

    motors_continuous_reset();

    /* Publish PARKED and read the final status together, so a fault that lands
     * after the drain result is reported as an error, never as a successful
     * park.  Never overwrite a latched ERROR. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status != MOTORS_STATUS_ERROR) {
        motors_state.status = MOTORS_STATUS_PARKED;
    }
    motors_state.tracking = TRACKING_NONE;
    rc = motors_status_is_error(motors_state.status)
         ? MOTOR_ERR_HARDWARE_ERROR : MOTOR_OK;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Reopen admission only when no ERROR is latched; a fault that landed after
     * the status check keeps admission closed and is reported. */
    if (!motors_admission_open()) {
        rc = MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_control_unlock();
    return rc;
}
