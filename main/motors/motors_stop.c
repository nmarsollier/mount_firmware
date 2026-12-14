/* Motors - motors_stop.c
 *
 * Stop all motor movement immediately.
 *
 * The stop is a barrier: admission closes and the running motion aborts, then
 * READY is published only after the generator confirms rest.
 */
#include "motors.h"
#include "motors_internal.h"

/*
 * Full stop request shared by STOP/PARK and the limits/reset paths.
 *
 * Closes admission, aborts the running motion and waits for the generator to
 * confirm rest.  On MOTOR_OK the caller still holds admission closed and must
 * publish the final state and reopen admission.  On a timeout rest is NOT
 * confirmed and admission is left closed — never reopened without rest.
 */
MotorResultCode motors_stop_and_wait(void) {
    /* A limit termination already pending in the generator is a safety event in
     * progress: stop every still-moving axis now and preserve the limited axis's finish
     * for the coordinator's limit branch, deferring (BUSY) so the ordinary stop never
     * erases or downgrades the LIMIT outcome (D18/K.3.137/K.3.138).  Called under the
     * control mutex, so no motion can be admitted between this check and the stop below. */
    if (gen_hw_stop_preserve_limit()) {
        return MOTOR_ERR_BUSY;
    }

    /* STOP must remain capable of terminating movement even while ERROR is latched
     * (D25): always close admission and stop the generator, but never clear the fault
     * latch, restore position certainty or resume tracking here. */
    motors_stop_begin();
    motors_motion_stop();

    /* Confirm the generator's mathematical and electrical rest directly. */
    if (!motors_wait_generator_rest()) {
        return MOTOR_ERR_NOT_READY;
    }

    /* A hardware fault during the stop (or a pre-existing ERROR) must never be reported
     * as a clean stop.  Admission stays closed — a fault does not authorise new motion. */
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* Rest confirmed and clean — admission stays closed until the caller
     * publishes the final state. */
    return MOTOR_OK;
}

/* Stop both axes and return to READY (but never exit PARKED). */
MotorResultCode motors_stop(void) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* A STOP that terminates an active operation records STOPPED; an idle STOP must not
     * rewrite the preceding operation outcome (E473/D33). */
    bool had_op = (motors_state.status == MOTORS_STATUS_SLEWING
                   || motors_state.status == MOTORS_STATUS_TRACKING);

    /* Rapid motion (a finite slew or a rapid continuous velocity) is cancelled with a controlled
     * stop — a deceleration curve — that returns without waiting for physical rest; the
     * coordinator finalizes once the stopping curves complete.  A failed installation falls
     * through to the immediate barrier below.  Fine motion and idle keep the immediate barrier. */
    if (motors_rapid_motion_active() && motors_controlled_stop()) {
        if (had_op) {
            motors_mark_termination_reason(MOTORS_TERM_STOPPED);
        }
        motors_control_unlock();
        return MOTOR_OK;
    }

    MotorResultCode rc = motors_stop_and_wait();
    if (rc != MOTOR_OK) {
        /* A fault/ERROR during STOP must not be overwritten by an ordinary STOPPED outcome:
         * the fault path already records FAULT (E478). */
        motors_control_unlock();
        return rc;
    }

    motors_continuous_reset();

    if (had_op) {
        motors_mark_termination_reason(MOTORS_TERM_STOPPED);
    }

    /* Publish READY and read the final status together, so a fault that lands
     * after the drain result but before the publish is still reported as an
     * error, never as a clean stop.  STOP must not unpark: only motors_unpark()
     * exits PARKED. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status != MOTORS_STATUS_PARKED
        && motors_state.status != MOTORS_STATUS_ERROR) {
        motors_state.status = MOTORS_STATUS_READY;
    }
    rc = motors_status_is_error(motors_state.status)
         ? MOTOR_ERR_HARDWARE_ERROR : MOTOR_OK;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Reopen admission only when no ERROR is latched.  A fault that landed after
     * the status check above keeps admission closed and is reported here. */
    if (!motors_admission_open()) {
        rc = MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_control_unlock();
    return rc;
}
