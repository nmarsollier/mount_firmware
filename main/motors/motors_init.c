/* Motors - motors_init.c
 *
 * Module startup: initialize state, persisted limits, the step generator, the
 * coordinator task and the TMC power classification.
 */
#include "motors.h"
#include "motors_internal.h"
#include "tmc.h"

#include "esp_log.h"
#include "esp_err.h"

/*
 * Default motors state — positions in microsteps, home = 0.
 * Axis limits are configured via .limits (see MotorsState).
 */
MotorsState motors_state = {
    .ra_steps = 0,
    .dec_steps = 0,
    .status = MOTORS_STATUS_READY,
    .ra_speed = 0.0f,
    .dec_speed = 0.0f,
};

/*
 * Spinlock guarding the int64_t position counters (ra_steps / dec_steps)
 * against torn reads from other cores.  On a 32-bit target an int64_t access is
 * two 32-bit accesses, so readers and writers must serialize.
 */
portMUX_TYPE motors_state_lock = portMUX_INITIALIZER_UNLOCKED;

/* Initialize the motors subsystem; leaves it in ERROR on any init failure. */
esp_err_t motors_init(void) {
    esp_err_t err;

    /* A Fine/High motion configuration that fails validation is a non-recoverable
     * initialization failure, not a recoverable power-loss condition: latch the
     * hardware fault (which the power-restoration path never clears) and refuse to
     * operate rather than run an infeasible profile. */
    if (!motors_validate_motion_profile()) {
        motors_enter_hardware_fault("invalid Fine/High motion configuration");
        return ESP_FAIL;
    }

    /* Create the control serializer first, before any control operation can
     * run. */
    err = motors_control_init();
    if (err != ESP_OK) {
        ESP_LOGE("MOTORS_INIT", "motors_control_init failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Load persisted axis limits (or factory defaults on first boot). */
    motors_limits_load();

    /* Initialize the GPTimer step generator (STEP/DIR GPIO + timer). */
    err = gen_hw_init();
    if (err != ESP_OK) {
        ESP_LOGE("MOTORS_INIT", "gen_hw_init: %s", esp_err_to_name(err));
        motors_enter_hardware_fault("generator init failed");
        return err;
    }

    err = motors_motion_task_init();
    if (err != ESP_OK) {
        ESP_LOGE("MOTORS_INIT", "motors_motion_task_init failed: %s", esp_err_to_name(err));
        motors_enter_hardware_fault("motion task init failed");
        return err;
    }

    /* The TMC2209s must have been configured (tmc2209_hw_init) before this
     * point.  If they did not initialise, they may be unpowered (no 12 V) or
     * faulty — treat it as a recoverable power fault: the periodic probe
     * re-initialises them once they start answering again. */
    if (!tmc2209_is_initialized()) {
        ESP_LOGW("MOTORS_INIT", "TMC2209 not initialised — will re-init when it responds");
        motors_enter_error_state();
        motors_mark_power_fault();
    }

    return ESP_OK;
}
