/* Host GPTimer mock — drives the production step-generator ISR from a background
 * pthread and advances the virtual clock (host_time.c) by the configured GPTimer
 * alarm period per ISR.
 *
 * The mock now honors the configuration passed to gptimer_new_timer
 * (resolution_hz) and gptimer_set_alarm_action (alarm_count), instead of ignoring it.
 * Each ISR advances the virtual clock by alarm_count timer ticks, so the production
 * gen_timer_isr derives a deterministic emission cadence from the configured period
 * rather than from the real monotonic clock.  A slow host scheduler therefore only
 * slows the simulated motion — it no longer raises GEN_FAULT_EMISSION_DELAY.
 */
#include "driver/gptimer.h"

#include "esp_timer.h"

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

/* Yield between ISR calls.  The virtual clock advances alarm_count ticks per call
 * regardless, so this only paces the real wall-clock rate of the simulation.  A small
 * sleep keeps the simulated motion near 1x real time without a 100%-CPU busy loop. */
#define GPTIMER_HOST_SLEEP_US 5u

struct gptimer_t {
    gptimer_event_callbacks_t cbs;
    void *user_data;
    volatile bool running;
    uint32_t resolution_hz;
    uint32_t alarm_count;
    pthread_t thread;
};

static void *gptimer_thread(void *arg) {
    gptimer_handle_t timer = (gptimer_handle_t) arg;
    gptimer_alarm_event_data_t edata = {0};
    while (timer->running) {
        usleep(GPTIMER_HOST_SLEEP_US);
        /* Advance the virtual clock by the configured alarm period before each ISR,
         * so gen_timer_isr sees a deterministic emission cadence. */
        if (timer->alarm_count > 0) {
            host_time_advance_ticks(timer->alarm_count);
        }
        if (timer->cbs.on_alarm != NULL) {
            timer->cbs.on_alarm(timer, &edata, timer->user_data);
        }
    }
    return NULL;
}

esp_err_t gptimer_new_timer(const gptimer_config_t *config, gptimer_handle_t *ret_timer) {
    if (ret_timer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    gptimer_handle_t timer = calloc(1, sizeof(struct gptimer_t));
    if (timer == NULL) {
        return ESP_ERR_NO_MEM;
    }
    timer->resolution_hz = (config != NULL) ? config->resolution_hz : 0;
    host_time_set_resolution(timer->resolution_hz);
    *ret_timer = timer;
    return ESP_OK;
}

esp_err_t gptimer_set_alarm_action(gptimer_handle_t timer,
                                   const gptimer_alarm_config_t *config) {
    if (timer == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    timer->alarm_count = config->alarm_count;
    return ESP_OK;
}

esp_err_t gptimer_register_event_callbacks(gptimer_handle_t timer,
                                           const gptimer_event_callbacks_t *cbs,
                                           void *user_data) {
    if (timer == NULL || cbs == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    timer->cbs = *cbs;
    timer->user_data = user_data;
    return ESP_OK;
}

esp_err_t gptimer_enable(gptimer_handle_t timer) {
    (void) timer;
    return ESP_OK;
}

esp_err_t gptimer_start(gptimer_handle_t timer) {
    if (timer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    timer->running = true;
    if (pthread_create(&timer->thread, NULL, gptimer_thread, timer) != 0) {
        timer->running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
