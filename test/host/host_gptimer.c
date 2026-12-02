/* Host GPTimer mock — runs the production step-generator ISR in a background
 * pthread.  The real GPTimer fires at 80 kHz; the host thread sleeps ~20 us per
 * fire, which keeps the generator's emission-opportunity timing under its
 * recovery ceiling (5 ms) while bounding host CPU. */
#include "driver/gptimer.h"

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

struct gptimer_t {
    gptimer_event_callbacks_t cbs;
    void *user_data;
    volatile bool running;
    pthread_t thread;
};

static void *gptimer_thread(void *arg) {
    gptimer_handle_t timer = (gptimer_handle_t) arg;
    gptimer_alarm_event_data_t edata = {0};
    /* Drive the ISR on a modest real-time cadence.  The generator paces emission
     * off esp_timer_get_time(), so a slower ISR only slows the slew, it does not
     * change the pulse accounting. */
    while (timer->running) {
        usleep(20);
        if (timer->cbs.on_alarm != NULL) {
            timer->cbs.on_alarm(timer, &edata, timer->user_data);
        }
    }
    return NULL;
}

esp_err_t gptimer_new_timer(const gptimer_config_t *config, gptimer_handle_t *ret_timer) {
    (void) config;
    if (ret_timer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    gptimer_handle_t timer = calloc(1, sizeof(struct gptimer_t));
    if (timer == NULL) {
        return ESP_ERR_NO_MEM;
    }
    *ret_timer = timer;
    return ESP_OK;
}

esp_err_t gptimer_set_alarm_action(gptimer_handle_t timer,
                                   const gptimer_alarm_config_t *config) {
    (void) timer;
    (void) config;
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
