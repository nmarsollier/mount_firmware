/* Motors - motors_microsteps.c
 *
 * Physical microstep resolution selection and application, and the chopper mode
 * application — two independent concerns.  The resolution is selected from the
 * maximum speed a motion/session anticipates, never from distance; the chopper
 * mode follows the existing mechanical policy (SpreadCycle for large slews,
 * StealthChop otherwise) and is applied independently of the resolution.
 *
 * The step counters stay in canonical units (MOTORS_AXIS_CANONICAL_MICROSTEPS); the
 * generator emits physical pulses through motors_steps_per_pulse().  The active
 * resolution is owned by the TMC layer, which only records a value after
 * verifying it on the driver — so it is always the real one.
 */
#include "motors_internal.h"

#include <math.h>

#include "tmc.h"

#include "esp_log.h"

static const char *TAG = "MOTORS_MICROSTEPS";

/* Active microstep resolution on both drivers. */
uint16_t motors_microsteps_active(void) {
    return tmc2209_get_microsteps();
}

/* Canonical steps represented by one emitted pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void) {
    /* Precondition: the active resolution is verified (non-zero).  The caller
     * (motors_microsteps_apply) refuses motion before this is ever reached. */
    return (uint32_t) MOTORS_AXIS_CANONICAL_MICROSTEPS
           / (uint32_t) tmc2209_get_microsteps();
}

/* Steps per degree-per-second for an explicit mechanical scale. */
double motors_steps_per_dps(double gear_ratio, double full_step_deg) {
    return gear_ratio / full_step_deg;
}

/*
 * Pulse-budget admission check for an explicit scale.  Double-precision: the admission
 * boundary comparison must not shift because a composed velocity was rounded through a
 * float.  This is the single source of truth for the pulse-budget formula
 * (f_STEP = |v| × R × MRES / θ), shared by the admission check and the capability query.
 */
bool motors_microsteps_fits_for(double max_speed_dps, double steps_per_dps,
                                uint16_t microsteps) {
    if (!(max_speed_dps >= 0.0) || !isfinite(max_speed_dps) || microsteps == 0) {
        return false;   /* negative / non-finite / unset resolution never fits */
    }
    return max_speed_dps * steps_per_dps * (double) microsteps
           <= (double) GEN_NORMAL_PULSE_HZ;
}

/* Pulse-budget ceiling for an explicit scale, conservative and verified admissible. */
double motors_pulse_budget_dps(double steps_per_dps, uint16_t microsteps) {
    if (!(steps_per_dps > 0.0) || !isfinite(steps_per_dps) || microsteps == 0) {
        return 0.0;
    }
    double ceiling = (double) GEN_NORMAL_PULSE_HZ / (steps_per_dps * (double) microsteps);
    /* The division may land one ULP above the multiplication admission boundary; walk
     * down to the previous representable value until it is actually admissible. */
    while (ceiling > 0.0
           && !motors_microsteps_fits_for(ceiling, steps_per_dps, microsteps)) {
        ceiling = nextafter(ceiling, 0.0);
    }
    return ceiling;
}

/*
 * True when the physical STEP rate for `max_speed_dps` at `microsteps` stays within the
 * generator's normal pulse budget (see motors_microsteps_fits_for).
 */
bool motors_microsteps_fits(double max_speed_dps, uint16_t microsteps) {
    return motors_microsteps_fits_for(
        max_speed_dps,
        motors_steps_per_dps((double) mount_profile.gear_ratio,
                             (double) mount_profile.full_step_deg),
        microsteps);
}

/*
 * Select the largest physical resolution (from the allowed 2..128 range) whose
 * STEP rate for `max_speed_dps` stays within the generator's normal pulse
 * budget.  Halves the resolution until the rate fits; returns 0 when even the
 * minimum resolution is infeasible, so the caller rejects the motion or reduces
 * the speed — the budget is never exceeded silently.
 */
uint16_t motors_microsteps_select_for(double steps_per_dps, float max_speed_dps) {
    if (!(max_speed_dps > 0.0f)) {
        return MOTORS_MAX_MICROSTEPS;   /* zero / non-finite → finest resolution */
    }

    uint16_t m = MOTORS_MAX_MICROSTEPS;
    while (m > MOTORS_MIN_MICROSTEPS
           && !motors_microsteps_fits_for((double) max_speed_dps, steps_per_dps, m)) {
        m /= 2;
    }

    if (!motors_microsteps_fits_for((double) max_speed_dps, steps_per_dps, m)) {
        return 0;   /* minimum resolution still exceeds the budget */
    }
    return m;
}

uint16_t motors_microsteps_select(float max_speed_dps) {
    return motors_microsteps_select_for(
        motors_steps_per_dps((double) mount_profile.gear_ratio,
                             (double) mount_profile.full_step_deg),
        max_speed_dps);
}

/* Apply `microsteps` to both drivers; a no-op when already active.  A failed
 * switch latches a hardware fault and invalidates the cached resolution. */
bool motors_microsteps_apply(uint16_t microsteps) {
    /* A driver that never confirmed a resolution (tmc2209_hw_init/reinit failed)
     * cannot emit steps: refuse motion rather than assume steps-per-pulse. */
    if (tmc2209_get_microsteps() == 0) {
        ESP_LOGE(TAG, "TMC resolution unverified — refusing motion");
        motors_enter_hardware_fault("TMC resolution unverified");
        return false;
    }

    if (microsteps == tmc2209_get_microsteps()) {
        return true;
    }

    if (tmc2209_set_microsteps(microsteps) != ESP_OK) {
        ESP_LOGE(TAG, "microstep switch to %u failed — hardware fault",
                 (unsigned) microsteps);
        motors_enter_hardware_fault("microstep switch failed");
        return false;
    }

    return true;
}

/* Apply `mode` to both drivers; a no-op when already active. */
bool motors_chop_apply(TmcChopMode mode) {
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

