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

#include <stdatomic.h>

#include "esp_log.h"

static const char *TAG = "MOTORS";

/* Latched hardware fault — set on GPIO/timer init failure, never cleared.
 * Atomic so an unlocked reader (motors_has_hardware_fault) sees a torn-free
 * value, but it may still observe the flag before the compound ERROR transition
 * (status + admission + generator inhibit) completes; those transitions and the
 * recovery stay protected by motors_state_lock. */
static atomic_bool s_hardware_fault = false;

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

void motors_enter_hardware_fault(const char *reason) {
    bool first;

    /* Latch the flag and publish ERROR under one lock: a reader that holds
     * motors_state_lock never observes the flag without the ERROR status (or vice
     * versa).  An unlocked reader of the atomic flag (motors_has_hardware_fault)
     * may see it before the compound transition completes. */
    portENTER_CRITICAL(&motors_state_lock);
    first = !atomic_load_explicit(&s_hardware_fault, memory_order_relaxed);
    atomic_store_explicit(&s_hardware_fault, true, memory_order_relaxed);
    enter_error_locked();
    gen_hw_enter_error();
    portEXIT_CRITICAL(&motors_state_lock);

    /* A fault terminates the principal operation (D33/E375). */
    motors_mark_termination_reason(MOTORS_TERM_FAULT);

    /* Log outside the spinlock and only on the first latch, so a caller that
     * re-asserts an already-latched fault (the coordinator loop polls
     * gen_hw_fault) does not spam the console. */
    if (first) {
        ESP_LOGE(TAG, "hardware fault: %s", reason);
    }
}

/* True while a hardware fault is latched. */
bool motors_has_hardware_fault(void) {
    return atomic_load_explicit(&s_hardware_fault, memory_order_relaxed);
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
    if (!atomic_load_explicit(&s_hardware_fault, memory_order_relaxed)) {
        gen_hw_clear_error();   /* release the inhibit first */
        motors_state.status = MOTORS_STATUS_READY;
        motors_state.tracking = TRACKING_NONE;
        motors_admission_open_locked();
    }
    portEXIT_CRITICAL(&motors_state_lock);
    /* The power loss aborted any continuous session; a stale admitted base/manual must not
     * leak into a later guide admission or velocity update.  The caller holds the control
     * mutex, which is the lock contract of the continuous components. */
    motors_continuous_reset();
}

/*
 * Clear the latched hardware fault.  In production a hardware fault is only
 * cleared by a full reboot; this reset exists for the host test harness, which
 * reuses one process across many tests and must start each from a clean latch.
 */
void motors_reset_hardware_fault(void) {
    atomic_store_explicit(&s_hardware_fault, false, memory_order_relaxed);
}
