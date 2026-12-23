/* Host — GPIO mock: records the DIR levels and STEP rising edges written by the
 * generator's STEP/DIR emission. */
#include <pthread.h>

#include "driver/gpio.h"
#include "host_internal.h"
#include "profiles.h"
#include "esp_timer.h"

int host_dir_level[2] = {0, 0};

static pthread_mutex_t s_mtx = PTHREAD_MUTEX_INITIALIZER;

#define HOST_STEP_MAX 200000
static host_step_t s_steps[HOST_STEP_MAX];
static int s_step_count = 0;
static int s_axis_step_count[2] = {0, 0};   /* per-axis rising-edge count */

esp_err_t gpio_config(const gpio_config_t *cfg) {
    (void) cfg;
    return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t gpio, uint32_t level) {
    pthread_mutex_lock(&s_mtx);
    for (int axis = 0; axis < 2; axis++) {
        if (gpio == mount_profile.hardware.axes[axis].dir_gpio) {
            host_dir_level[axis] = level ? 1 : 0;
        } else if (gpio == mount_profile.hardware.axes[axis].step_gpio) {
            if (level != 0 && s_step_count < HOST_STEP_MAX) {
                host_step_t *rec = &s_steps[s_step_count++];
                rec->axis = axis;
                rec->t_us = esp_timer_get_time();
                rec->dir_gpio = host_dir_level[axis];
                s_axis_step_count[axis]++;
            }
        }
    }
    pthread_mutex_unlock(&s_mtx);
    return ESP_OK;
}

/* Current DIR GPIO level for an axis (0/1), read under the mutex. */
int host_dir_level_read(int axis) {
    if (axis != 0 && axis != 1) return -1;
    pthread_mutex_lock(&s_mtx);
    int v = host_dir_level[axis];
    pthread_mutex_unlock(&s_mtx);
    return v;
}

/* Test-only: force the DIR level for an axis. */
void host_dir_level_set(int axis, int level) {
    if (axis != 0 && axis != 1) return;
    pthread_mutex_lock(&s_mtx);
    host_dir_level[axis] = level ? 1 : 0;
    pthread_mutex_unlock(&s_mtx);
}

/* STEP pulse records (read under the mutex, copied out). */
int host_step_count(void) {
    pthread_mutex_lock(&s_mtx);
    int n = s_step_count;
    pthread_mutex_unlock(&s_mtx);
    return n;
}

void host_step_get(int index, host_step_t *out) {
    if (out == NULL) return;
    pthread_mutex_lock(&s_mtx);
    if (index >= 0 && index < s_step_count) {
        *out = s_steps[index];
    } else {
        out->axis = -1;
        out->t_us = 0;
        out->dir_gpio = 0;
    }
    pthread_mutex_unlock(&s_mtx);
}

void host_step_clear(void) {
    pthread_mutex_lock(&s_mtx);
    s_step_count = 0;
    s_axis_step_count[0] = 0;
    s_axis_step_count[1] = 0;
    pthread_mutex_unlock(&s_mtx);
}

/* Per-axis STEP rising-edge count (the PCNT mock's counter B source). */
int host_step_count_axis(int axis) {
    if (axis != 0 && axis != 1) return 0;
    pthread_mutex_lock(&s_mtx);
    int n = s_axis_step_count[axis];
    pthread_mutex_unlock(&s_mtx);
    return n;
}
