/* Motors - motors_stop.c
 *
 * Stop all motor movement immediately.
 *
 * The stop is a barrier: admission closes and the running motion aborts, then
 * READY is published only after the generator confirms rest.
 */
#include "motors.h"
#include "motors_internal.h"

#include "freertos/semphr.h"

/* Test hook — weak no-op overridden by the host harness to pause a stop after
 * admission is closed and the motion aborted, before the rest wait. */
void __attribute__((weak)) motors_test_hook_after_stop_begin(void) {}

/* Test hooks defined (weak) in motors_move_axis_speed.c, now shared by the
 * manual-finalization helpers below. */
void motors_test_hook_after_move_axis_stop_open(void);
void motors_test_hook_before_move_axis_tracking_restore(void);

/* Serialises complete control operations (STOP/PARK/limits) against each other,
 * so one operation cannot reopen admission while another is still finalising.
 * A FreeRTOS mutex (not a spinlock): held across the bounded rest-wait, never
 * across UART/NVS. */
static SemaphoreHandle_t s_control_mutex = NULL;

/* Create the control mutex once. */
esp_err_t motors_control_init(void) {
    if (s_control_mutex == NULL) {
        s_control_mutex = xSemaphoreCreateMutex();
        if (s_control_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

/* Acquire the control mutex. */
bool motors_control_lock(void) {
    return (s_control_mutex != NULL)
           && (xSemaphoreTake(s_control_mutex, portMAX_DELAY) == pdTRUE);
}

/* Release the control mutex. */
void motors_control_unlock(void) {
    if (s_control_mutex != NULL) {
        xSemaphoreGive(s_control_mutex);
    }
}

/*
 * Full stop request shared by STOP/PARK and the limits/reset paths.
 *
 * Closes admission, aborts the running motion and waits for the generator to
 * confirm rest.  On MOTOR_OK the caller still holds admission closed and must
 * publish the final state and reopen admission.  On a timeout rest is NOT
 * confirmed and admission is left closed — never reopened without rest.
 */
MotorResultCode motors_stop_and_wait(void) {
    /* ERROR is unrecoverable — never transition out of it. */
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* Closes admission and invalidates the manual session atomically. */
    motors_stop_begin();
    motors_motion_stop();

    /* Test hook: pause here (admission already closed, motion already aborted)
     * to exercise a concurrent admission. */
    motors_test_hook_after_stop_begin();

    /* Confirm the generator's mathematical and electrical rest directly. */
    if (!motors_wait_generator_rest()) {
        return MOTOR_ERR_NOT_READY;
    }

    /* A hardware fault during the stop must never be reported as a clean stop.
     * Admission stays closed — a fault does not authorise new motion. */
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* Rest confirmed and clean — admission stays closed until the caller
     * publishes the final state. */
    return MOTOR_OK;
}

/*
 * Manual-session finalization — stop only the MoveAxis session and reconcile its
 * committed pulses, without the global-stop side effects.  Admission is not
 * closed, so unrelated accepted motion survives and a new session may be admitted
 * while this finalization drains.
 *
 * The full-zero stop and the single-axis zero share one implementation, split in
 * two halves:
 *   - an atomic capture + invalidation step;
 *   - a drain, status interpretation and tracking-restore step.
 */

/* Capture the tracking to restore, then invalidate the session and zero both
 * setpoints. */
void motors_manual_invalidate_locked(TrackingMode *restore) {
    *restore = motors_saved_tracking;
    motors_manual_move = false;
    motors_saved_tracking = TRACKING_NONE;
    motors_move_axis_ra_dps = 0.0f;
    motors_move_axis_dec_dps = 0.0f;
}

/*
 * Finalize the invalidated manual session: stop the velocity, confirm rest,
 * publish READY and restore the saved tracking.
 */
MotorResultCode motors_manual_finish(TrackingMode restore) {
    /* Stop the MoveAxis velocity and confirm rest before publishing READY. */
    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_admission_close();
        return MOTOR_ERR_NOT_READY;
    }

    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status == MOTORS_STATUS_SLEWING) {
        motors_state.status = MOTORS_STATUS_READY;
    }
    portEXIT_CRITICAL(&motors_state_lock);

    motors_test_hook_after_move_axis_stop_open();

    if (restore != TRACKING_NONE) {
        motors_test_hook_before_move_axis_tracking_restore();
        motors_tracking_restore(restore);
    }
    return MOTOR_OK;
}

/* Stop both axes and return to READY (but never exit PARKED). */
MotorResultCode motors_stop(void) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    MotorResultCode rc = motors_stop_and_wait();
    if (rc != MOTOR_OK) {
        motors_control_unlock();
        return rc;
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
    motors_state.tracking = TRACKING_NONE;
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
