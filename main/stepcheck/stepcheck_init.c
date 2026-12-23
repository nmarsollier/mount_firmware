/* Step-check - stepcheck_init.c
 *
 * Module lifecycle and global state.  The mathematical diagnostic (the emitted-pulse counter A
 * and the fractional expected reference C) runs in every profile; the PCNT physical detection
 * (counter B) is enabled only when the profile declares a feedback bridge.  A missing bridge
 * never disables the mathematical cross-check — it only marks `detected` unavailable.
 */

#include "stepcheck_internal.h"

#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "STEPCHECK";

stepcheck_axis_t stepcheck_axes[2];
bool stepcheck_running = false;
bool stepcheck_pcnt_available = false;
int64_t stepcheck_last_tick_us = 0;
portMUX_TYPE stepcheck_lock = portMUX_INITIALIZER_UNLOCKED;

bool stepcheck_available(void) {
    /* Whether the PCNT physical detection is available (the mathematical reference is always
     * present once init succeeds). */
    return stepcheck_pcnt_available;
}

esp_err_t stepcheck_init(void) {
    portENTER_CRITICAL(&stepcheck_lock);
    for (int axis = 0; axis < 2; axis++) {
        stepcheck_axes[axis] = (stepcheck_axis_t){0};
        stepcheck_axes[axis].valid = STEPCHECK_VALID_NONE;
        stepcheck_axes[axis].dir = 0;
    }
    portEXIT_CRITICAL(&stepcheck_lock);

    stepcheck_last_tick_us = (int64_t) esp_timer_get_time();
    stepcheck_running = true;

    /* PCNT physical detection is optional: only when the profile declares a feedback bridge. */
    if (!mount_profile.stepcheck_enabled) {
        stepcheck_pcnt_available = false;
        ESP_LOGI(TAG, "step diagnostic: mathematical reference only (no PCNT feedback)");
        return ESP_OK;
    }

    esp_err_t err = stepcheck_pcnt_init();
    if (err != ESP_OK) {
        stepcheck_pcnt_available = false;
        ESP_LOGW(TAG, "PCNT init failed (%s) — detected unavailable",
                 esp_err_to_name(err));
        return err;
    }

    stepcheck_pcnt_available = true;
    ESP_LOGI(TAG, "step diagnostic enabled (RA GPIO%d, DEC GPIO%d)",
             mount_profile.hardware.axes[AXIS_RA].stepcheck_gpio,
             mount_profile.hardware.axes[AXIS_DEC].stepcheck_gpio);
    return ESP_OK;
}
