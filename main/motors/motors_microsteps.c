/* Motors - motors_microsteps.c
 *
 * Select the TMC2209 microstep resolution and chopper mode per motion — coarse
 * (the profile's slew microsteps, SpreadCycle) for large ramped slews, fine (the
 * profile's canonical microsteps, StealthChop) for everything else.
 *
 * The chopper mode follows the resolution so the StealthChop→SpreadCycle switch
 * happens once, at standstill, before motion starts — never mid-ramp (which is
 * what an automatic TPWMTHRS threshold would cause).
 *
 * The step counters stay in canonical fine units; the generator emits coarse
 * pulses through motors_steps_per_pulse().  The active resolution is owned by the
 * TMC layer, which only records a value after verifying it on the driver — so it
 * is always the real one.
 */
#include "motors_internal.h"

#include "tmc.h"

#include <math.h>

#include "esp_log.h"

static const char *TAG = "MOTORS_MICROSTEPS";

/* Active microstep resolution on both drivers. */
uint16_t motors_microsteps_active(void) {
    return tmc2209_get_microsteps();
}

/* Canonical steps represented by one emitted pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void) {
    /* Precondition: the active resolution is verified (non-zero).  The caller
     * (motors_microsteps_prepare) refuses motion before this is ever reached. */
    return (uint32_t) mount_profile.canonical_microsteps
           / (uint32_t) tmc2209_get_microsteps();
}

/*
 * Apply `target` to both drivers.  A no-op when the drivers are already at the
 * target — the TMC layer's cached value is authoritative (it is only set after a
 * verified read-back), so this never skips a needed switch.  A failed switch
 * latches a hardware fault.
 */
static bool apply_microsteps(uint16_t target) {
    if (target == tmc2209_get_microsteps()) {
        return true;
    }

    if (tmc2209_set_microsteps(target) != ESP_OK) {
        ESP_LOGE(TAG, "microstep switch to %u failed — hardware fault", (unsigned) target);
        motors_enter_hardware_fault("microstep switch failed");
        return false;
    }

    return true;
}

/*
 * Apply `mode` to both drivers.  Same contract as apply_microsteps(): a no-op
 * when the drivers are already in the mode, and a hardware fault on a failed
 * switch.
 */
static bool apply_chop_mode(TmcChopMode mode) {
    if (mode == tmc2209_get_chop_mode()) {
        return true;
    }

    if (tmc2209_set_chop_mode(mode) != ESP_OK) {
        ESP_LOGE(TAG, "chop mode switch to %s failed — hardware fault",
                 mode == TMC_CHOP_SPREAD ? "SpreadCycle" : "StealthChop");
        motors_enter_hardware_fault("chop mode switch failed");
        return false;
    }

    return true;
}

/* Select the microstep resolution and chopper mode for the upcoming motion;
 * refuse motion when no verified resolution is available. */
bool motors_microsteps_prepare(bool coarse) {
    /* A driver that never confirmed a resolution (tmc2209_hw_init/reinit failed)
     * cannot emit steps: refuse motion rather than assume steps-per-pulse. */
    if (tmc2209_get_microsteps() == 0) {
        ESP_LOGE(TAG, "TMC resolution unverified — refusing motion");
        motors_enter_hardware_fault("TMC resolution unverified");
        return false;
    }

    uint16_t target = coarse ? mount_profile.slew_microsteps
                             : mount_profile.canonical_microsteps;
    TmcChopMode chop = coarse ? TMC_CHOP_SPREAD : TMC_CHOP_STEALTH;

    return apply_microsteps(target) && apply_chop_mode(chop);
}
