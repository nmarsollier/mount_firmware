/* Motors - motors_power.c
 *
 * Gate motor motion on the TMC2209 drivers being alive, sensed through the UART
 * probe (the drivers are fed by VM, so they are silent when the 12 V rail is
 * absent).  Both drivers must answer for the mount to move.  When power is lost
 * the motors enter ERROR and stay there until power returns, at which point the
 * TMC2209s are re-initialised (their registers were lost while unpowered).
 */
#include "motors.h"
#include "motors_internal.h"
#include "tmc.h"

#include <stdatomic.h>

#include "esp_log.h"

static const char *TAG = "MOTORS_POWER";

/* Cached power state, from the last TMC probe.  Written by the runtime probe task and read by
 * other tasks (e.g. the STATE snapshot), so it is atomic for a defined memory order. */
static atomic_bool s_power_ok = true;

/* True when the current ERROR was caused by a power loss (recoverable),
 * as opposed to a hardware fault (unrecoverable). */
static bool s_power_fault = false;

/* Mark the current ERROR as a recoverable power fault. */
void motors_mark_power_fault(void) {
    s_power_fault = true;
}

/* True when both drivers answered the last probe. */
bool motors_has_power(void) {
    return atomic_load_explicit(&s_power_ok, memory_order_relaxed);
}

/* Update the cached power state from a probe: enter ERROR on loss, and recover
 * to READY when power returns.
 */
void motors_update_power(bool power_ok) {
    atomic_store_explicit(&s_power_ok, power_ok, memory_order_relaxed);

    if (!power_ok) {
        if (!s_power_fault) {
            ESP_LOGW(TAG, "TMC driver power lost — motors in ERROR");
        }
        motors_enter_error_state();
        s_power_fault = true;
        /* Emitted-but-unmoved pulses make the counters untrustworthy until the
         * position is re-referenced. */
        portENTER_CRITICAL(&motors_state_lock);
        motors_state.position_uncertain = true;
        portEXIT_CRITICAL(&motors_state_lock);
        return;
    }

    if (!s_power_fault) {
        return;  /* power was already on — nothing to do */
    }

    /* Power returned — re-initialise the TMC2209s, whose registers were lost
     * while the drivers were unpowered. */
    s_power_fault = false;

    if (motors_has_hardware_fault()) {
        ESP_LOGI(TAG, "TMC power restored — hardware fault persists");
        return;
    }

    /* The power loss entered ERROR, closed admission and stopped the generator.
     * A fast power return must still not re-initialise the drivers (or reopen
     * admission) before the generator confirms electrical rest, so confirm it
     * directly. */
    if (!motors_wait_generator_rest()) {
        ESP_LOGE(TAG, "TMC power restored but generator did not confirm rest");
        motors_enter_hardware_fault("power restore: rest timeout");
        return;
    }

    if (tmc2209_reinit(mount_profile.fine_mres) == ESP_OK) {
        ESP_LOGI(TAG, "TMC power restored — motors back to READY");
        /* tmc2209_reinit() re-configured both drivers at the profile's Fine
         * resolution and recorded it, so the microstep state is already in sync. */
        /* Serialize the final READY + reopen transition with STOP/PARK: once
         * READY is published a STOP could legitimately begin, and this recovery
         * must not then reopen admission behind it.  motors_recover_to_ready()
         * publishes READY and reopens admission together, only when no fault is
         * latched. */
        if (!motors_control_lock()) {
            motors_enter_hardware_fault("power restore: re-init failed");
            return;
        }
        motors_recover_to_ready();
        motors_control_unlock();
    } else {
        ESP_LOGE(TAG, "TMC power restored but re-init failed — hardware fault");
        motors_enter_hardware_fault("power restore: recovery failed");
    }
}
