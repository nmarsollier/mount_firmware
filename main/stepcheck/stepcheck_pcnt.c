/* Step-check - stepcheck_pcnt.c
 *
 * PCNT hardware for the diagnostic: one unit per axis, counting the rising edges
 * fed back from the STEP outputs (GPIO41 RA / GPIO42 DEC).  The hardware counter
 * resets to zero when it reaches its high/low limit (it does not wrap), so the unit
 * uses the driver's native overflow accumulation: `accum_count` plus watch points on
 * the limits, which extends pcnt_unit_get_count to a 32-bit accumulated count.  The
 * limits are the largest the 16-bit signed counter supports, so the driver ISR fires
 * as rarely as possible.  This file is the sole touchpoint of pulse_cnt.h.
 */

#include "stepcheck_internal.h"

#include <limits.h>

#include "driver/pulse_cnt.h"
#include "esp_log.h"

static const char *TAG = "STEPCHECK_PCNT";

/* Largest 16-bit signed limits (PCNT_LL_MAX_LIM / PCNT_LL_MIN_LIM). */
#define STEPCHECK_PCNT_HIGH_LIMIT  SHRT_MAX
#define STEPCHECK_PCNT_LOW_LIMIT   SHRT_MIN

static pcnt_unit_handle_t s_unit[2];

esp_err_t stepcheck_pcnt_init(void) {
    for (int axis = 0; axis < 2; axis++) {
        const int gpio = mount_profile.hardware.axes[axis].stepcheck_gpio;
        if (gpio < 0) {
            ESP_LOGW(TAG, "axis %d has no feedback GPIO", axis);
            return ESP_ERR_INVALID_ARG;
        }

        pcnt_unit_config_t unit_cfg = {
            .low_limit = STEPCHECK_PCNT_LOW_LIMIT,
            .high_limit = STEPCHECK_PCNT_HIGH_LIMIT,
            .flags = {
                .accum_count = true,   /* native overflow accumulation */
            },
        };
        pcnt_unit_handle_t unit = NULL;
        esp_err_t err = pcnt_new_unit(&unit_cfg, &unit);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_new_unit(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }

        pcnt_chan_config_t chan_cfg = {
            .edge_gpio_num = gpio,
            .level_gpio_num = -1,   /* no DIR/control signal */
        };
        pcnt_channel_handle_t chan = NULL;
        if ((err = pcnt_new_channel(unit, &chan_cfg, &chan)) != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_new_channel(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }
        /* Count rising edges only; the (virtual) level keeps the edge mode so the
         * edge action applies regardless of the absent control signal. */
        pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                     PCNT_CHANNEL_EDGE_ACTION_HOLD);
        pcnt_channel_set_level_action(chan, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                      PCNT_CHANNEL_LEVEL_ACTION_KEEP);

        /* Watch points on the limits enable the overflow events that drive the
         * accum_count ISR (the counter resets to zero at the limit, so the driver
         * must add the limit value back on each overflow). */
        if ((err = pcnt_unit_add_watch_point(unit, STEPCHECK_PCNT_HIGH_LIMIT)) != ESP_OK
            || (err = pcnt_unit_add_watch_point(unit, STEPCHECK_PCNT_LOW_LIMIT)) != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_unit_add_watch_point(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }
        /* Clear the count so the newly added watch points take effect immediately
         * (documented requirement of pcnt_unit_add_watch_point). */
        if ((err = pcnt_unit_clear_count(unit)) != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_unit_clear_count(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }

        if ((err = pcnt_unit_enable(unit)) != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_unit_enable(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }
        if ((err = pcnt_unit_start(unit)) != ESP_OK) {
            ESP_LOGW(TAG, "pcnt_unit_start(%d) failed: %s", axis, esp_err_to_name(err));
            return err;
        }
        s_unit[axis] = unit;
    }
    return ESP_OK;
}

esp_err_t stepcheck_pcnt_read(int axis, int *out) {
    if (axis < 0 || axis > 1 || out == NULL || s_unit[axis] == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return pcnt_unit_get_count(s_unit[axis], out);
}
