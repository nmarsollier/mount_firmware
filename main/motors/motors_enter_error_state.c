/* Motors - motors_enter_error_state.c
 *
 * Single entry point that puts the motors subsystem into ERROR, and the fault
 * classification that decides whether a power-loss recovery may clear it.
 *
 * An ERROR transition publishes the error, closes admission and inhibits the
 * generator together, so no in-flight or already-admitted motion survives it.
 * Once in ERROR the module rejects all movement: a hardware fault is latched and
 * only a full reboot clears it, while a power-loss fault is recoverable when the
 * 12 V rail returns.
 */
#include "motors_internal.h"

/* Latched hardware fault — set on GPIO/timer init failure, never cleared. */
static bool s_hardware_fault = false;

/* Publish ERROR and close admission. */
static void enter_error_locked(void) {
    motors_state.status = MOTORS_STATUS_ERROR;
    motors_state.tracking = TRACKING_NONE;
    motors_admission_close();
}

void motors_enter_error_state(void) {
    /* Publish ERROR, close admission and inhibit the generator together, so no
     * producer can admit work or load motion after the fault is latched. */
    portENTER_CRITICAL(&motors_state_lock);
    enter_error_locked();
    gen_hw_enter_error();
    portEXIT_CRITICAL(&motors_state_lock);
}

void motors_enter_hardware_fault(void) {
    /* Latch the fault and publish ERROR together, so a concurrent reader never
     * observes the fault flag without the ERROR status (or vice versa). */
    portENTER_CRITICAL(&motors_state_lock);
    s_hardware_fault = true;
    enter_error_locked();
    gen_hw_enter_error();
    portEXIT_CRITICAL(&motors_state_lock);
}

/* True while a hardware fault is latched. */
bool motors_has_hardware_fault(void) {
    bool fault;
    portENTER_CRITICAL(&motors_state_lock);
    fault = s_hardware_fault;
    portEXIT_CRITICAL(&motors_state_lock);
    return fault;
}

/*
 * Recover from a recoverable (power-loss) ERROR to READY and reopen admission,
 * but only when no hardware fault is latched.  Releasing the inhibition,
 * publishing READY and reopening admission happen together, so a later ERROR can
 * never have its inhibition released by this recovery.  The caller serialises
 * this against STOP/PARK so a stop cannot begin mid-recovery.
 */
void motors_recover_to_ready(void) {
    portENTER_CRITICAL(&motors_state_lock);
    if (!s_hardware_fault) {
        gen_hw_clear_error();   /* release the inhibit first */
        motors_state.status = MOTORS_STATUS_READY;
        motors_state.tracking = TRACKING_NONE;
        motors_admission_open_locked();
    }
    portEXIT_CRITICAL(&motors_state_lock);
}

/*
 * Clear the latched hardware fault.  In production a hardware fault is only
 * cleared by a full reboot; this reset exists for the host test harness, which
 * reuses one process across many tests and must start each from a clean latch.
 */
void motors_reset_hardware_fault(void) {
    s_hardware_fault = false;
}
