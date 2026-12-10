/* Motors - motors_unpark.c
 *
 * Leave the parked state and return to READY.  PARKED restricts all movement;
 * this is the only transition out of it.  STOP deliberately preserves PARKED, so
 * a stray stop cannot unpark.
 */
#include "motors.h"
#include "motors_internal.h"

/* Leave PARKED and return to READY; rejected from every other state without side
 * effects.  STOP deliberately preserves PARKED, so a stray stop cannot unpark. */
MotorResultCode motors_unpark(void) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* UNPARK admits only from PARKED (D28/C.6).  It must not initiate movement, restore
     * tracking, change the mechanical reference or recreate previous authorizations, so it
     * only flips the state; every other state is rejected without side effects. */
    bool unparked = false;
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status == MOTORS_STATUS_PARKED) {
        motors_state.status = MOTORS_STATUS_READY;
        unparked = true;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return unparked ? MOTOR_OK : MOTOR_ERR_NOT_READY;
}
