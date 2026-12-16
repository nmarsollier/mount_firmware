/* Motors - motors_reference.c
 *
 * Mechanical reference establishment (SET_HOME).  Re-references the current
 * physical position as the origin and clears position uncertainty.  Reference
 * management is distinct from operational-limit management (motors_limits.c) and
 * from finite positioning toward HOME (motors_motion_task.c SLEW_TO(0,0)).
 */
#include "motors.h"
#include "motors_internal.h"

/* Re-establish HOME at the current position and clear position uncertainty.  Requires REST
 * (D28/C.6): never implicitly stop an active operation to establish a new reference, and
 * never unpark or re-reference from PARKED. */
MotorResultCode motors_set_current_as_home(void) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* SET_HOME requires REST.  A latched ERROR (active hardware fault) is rejected and
     * preserved; SLEWING, TRACKING or PARKED is refused without side effects (D28/C.6). */
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_state.status != MOTORS_STATUS_READY) {
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;
    }
    MotorResultCode rc = motors_stop_and_wait();
    if (rc != MOTOR_OK) {
        /* Never re-zero the counters if the stop did not confirm rest — the
         * motion task may still be running and would clobber the reference.
         * Preserve the failure class (invalid state vs internal failure). */
        motors_control_unlock();
        return rc;
    }
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status == MOTORS_STATUS_ERROR) {
        /* A concurrent ERROR invalidates the reference — never re-reference after a fault. */
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_state.ra_steps  = 0;
    motors_state.dec_steps = 0;
    motors_state.position_uncertain = false;
    portEXIT_CRITICAL(&motors_state_lock);
    /* The generator is the authority over position: re-reference it too. */
    gen_hw_set_executed(AXIS_RA, 0);
    gen_hw_set_executed(AXIS_DEC, 0);
    motors_limits_save();
    /* A fault latched after the earlier check (e.g., during the persist) must not be
     * reported as a clean success. */
    portENTER_CRITICAL(&motors_state_lock);
    bool error = motors_status_is_error(motors_state.status);
    portEXIT_CRITICAL(&motors_state_lock);
    if (error) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_control_unlock();
    return MOTOR_OK;
}
