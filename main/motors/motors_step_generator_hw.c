/* Motors - motors_step_generator_hw.c
 *
 * GPTimer + GPIO layer of the step generator.  The timer alternates emission and
 * cleanup phases to produce emission opportunities one emission interval apart;
 * the electrical minimums (STEP HIGH/LOW and DIR setup/hold) are enforced with
 * real timestamps, never by assuming the phases fire on schedule.
 *
 * An emission delay beyond the recovery ceiling, or a pending displacement
 * beyond the recovery limit, is a bounded global fault that inhibits both axes.
 */

#include "motors_step_generator_hw.h"

#include "mount_profile.h"

#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#define GEN_TIMER_HZ            80000u   /* 12.5 us per ISR                   */
#define GEN_EMIT_US             25u      /* 25 us per emission opportunity    */
/* Driver electrical minimums (TMC2209 ~100 ns; 2 us is a conservative margin). */
#define GEN_MIN_HIGH_US         2u
#define GEN_MIN_LOW_US          2u
/* Safe emission interval: one pulse per opportunity. */
#define GEN_MIN_RISING_INTERVAL_US   GEN_EMIT_US
/* DIR setup/hold: DIR stable before the rising edge (setup) and after the last
 * rising edge (hold) — ~100 ns driver; 2 us margin each. */
#define GEN_DIR_SETUP_US        2u
#define GEN_DIR_HOLD_US         2u
/* Conservative recovery ceiling: an emission delay beyond this (in ticks of
 * GEN_EMIT_US) is a bounded fault. */
#define GEN_MAX_RECOVERY_TICKS  200u
/* Maximum recoverable pending displacement (canonical steps). */
#define GEN_MAX_PENDING_STEPS   2000
#define GEN_MAX_PENDING_Q       ((int64_t) GEN_MAX_PENDING_STEPS * CURVE_Q_ONE)

static gptimer_handle_t s_timer;

static gen_axis_t s_axis[2];
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static bool s_phase;          /* false = emission, true = cleanup          */
static bool s_fault;          /* latched generator fault (inhibit emission) */
static bool s_error;          /* motors ERROR latch: inhibit every load */
static int64_t s_last_emit_us;
static int64_t s_frac_us;
static int64_t s_last_rising_us[2];
static int64_t s_last_falling_us[2];
static int64_t s_last_dir_change_us[2];
static bool s_dir_dirty[2];     /* logical DIR changed but the GPIO not applied yet */

/* Completion notification: the ISR wakes `s_notify_task` once when a finite
 * trajectory finishes or a fault occurs, so the coordinator need not poll. */
static TaskHandle_t s_notify_task;
static bool s_finish_notified[2];   /* per-axis: finish already reported */
static bool s_fault_notified;       /* fault already reported */

/* Raise STEP only if the driver minimums AND the safe emission interval allow
 * it.  Returns false (not emitted) so the generator does not account the
 * pulse. */
static bool IRAM_ATTR gen_emit_pulse(int axis, int dir, void *ctx) {
    (void) dir;
    (void) ctx;
    const int64_t now = esp_timer_get_time();
    if (s_dir_dirty[axis]) {
        return false;   /* DIR not yet applied (hold not met) */
    }
    if (now - s_last_falling_us[axis] < GEN_MIN_LOW_US) {
        return false;
    }
    if (now - s_last_rising_us[axis] < GEN_MIN_RISING_INTERVAL_US) {
        return false;
    }
    if (now - s_last_dir_change_us[axis] < GEN_DIR_SETUP_US) {
        return false;
    }
    gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].step_gpio, 1);
    s_last_rising_us[axis] = now;
    return true;
}

/* Set the DIR level that yields `dir` (positive rotation -> dir_positive_level). */
static void set_dir_gpio(int axis, int dir) {
    const bool positive = (dir > 0);
    const bool high = (positive == mount_profile.axes[axis].dir_positive_level);
    gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].dir_gpio, high ? 1 : 0);
}

/* Timer ISR: alternate the emission and cleanup phases, advance both axes and
 * apply deferred DIR changes. */
static bool IRAM_ATTR gen_timer_isr(gptimer_handle_t timer,
                                    const gptimer_alarm_event_data_t *edata,
                                    void *ctx) {
    (void) timer;
    (void) edata;
    (void) ctx;

    portENTER_CRITICAL_ISR(&s_lock);

    s_phase = !s_phase;
    if (s_phase) {
        /* Cleanup phase: drop the falling edge only once min HIGH elapsed. */
        const int64_t now = esp_timer_get_time();
        for (int axis = 0; axis < 2; axis++) {
            if (s_axis[axis].pulse_high && now - s_last_rising_us[axis] >= GEN_MIN_HIGH_US) {
                gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].step_gpio, 0);
                gen_axis_falling(&s_axis[axis]);
                s_last_falling_us[axis] = now;
            }
        }
    } else {
        /* Emission phase: real elapsed ticks from the monotonic clock. */
        const int64_t now_us = esp_timer_get_time();
        s_frac_us += now_us - s_last_emit_us;
        s_last_emit_us = now_us;
        int64_t elapsed = s_frac_us / GEN_EMIT_US;
        s_frac_us -= elapsed * GEN_EMIT_US;

        if (s_fault) {
            /* fault latched: no new emission */
        } else if (elapsed > GEN_MAX_RECOVERY_TICKS) {
            /* excessive delay: bounded global fault. */
            s_fault = true;
            gen_axis_stop(&s_axis[0]);
            gen_axis_stop(&s_axis[1]);
        } else {
            bool axis_fault = false;
            for (int axis = 0; axis < 2; axis++) {
                const int old_dir = s_axis[axis].dir;
                if (!gen_axis_step(&s_axis[axis], axis, elapsed, GEN_MAX_PENDING_Q,
                                   gen_emit_pulse, NULL)) {
                    axis_fault = true;
                    break;
                }
                if (s_dir_dirty[axis]) {
                    /* Retry the deferred DIR change (the hold may have elapsed
                     * since), even though the logical dir did not change again. */
                    const int64_t now = esp_timer_get_time();
                    if (now - s_last_rising_us[axis] >= GEN_DIR_HOLD_US) {
                        set_dir_gpio(axis, s_axis[axis].dir);
                        s_last_dir_change_us[axis] = now;
                        s_dir_dirty[axis] = false;
                    }
                } else if (s_axis[axis].dir != old_dir && s_axis[axis].dir != 0) {
                    /* DIR change: apply only once the DIR hold (time since the
                     * last rising edge) has elapsed; otherwise defer the change
                     * and its emission. */
                    const int64_t now = esp_timer_get_time();
                    if (now - s_last_rising_us[axis] >= GEN_DIR_HOLD_US) {
                        set_dir_gpio(axis, s_axis[axis].dir);
                        s_last_dir_change_us[axis] = now;
                        s_dir_dirty[axis] = false;
                    } else {
                        s_dir_dirty[axis] = true;   /* GPIO lags the logical dir */
                    }
                }
            }
            /* A fault already handled inside gen_axis_step (excessive debt or
             * arithmetic): no further pending check needed here. */
            if (axis_fault) {
                /* One axis failing inhibits the other immediately. */
                s_fault = true;
                gen_axis_stop(&s_axis[0]);
                gen_axis_stop(&s_axis[1]);
            }
        }
    }

    /* Detect a finite-move finish or a fault so the coordinator is woken once. */
    bool notify = false;
    for (int axis = 0; axis < 2; axis++) {
        if (!s_finish_notified[axis]
            && s_axis[axis].finite
            && !s_axis[axis].running
            && s_axis[axis].finish != GEN_FINISH_NONE) {
            s_finish_notified[axis] = true;
            notify = true;
        }
    }
    if (s_fault && !s_fault_notified) {
        s_fault_notified = true;
        notify = true;
    }

    portEXIT_CRITICAL_ISR(&s_lock);

    if (notify && s_notify_task != NULL) {
        BaseType_t higher_prio = pdFALSE;
        vTaskNotifyGiveFromISR(s_notify_task, &higher_prio);
        return (higher_prio == pdTRUE);
    }
    return false;
}

/* Initialize the STEP/DIR GPIO and start the generator timer. */
esp_err_t gen_hw_init(void) {
    uint64_t step_mask = 0;
    uint64_t dir_mask = 0;
    for (int axis = 0; axis < 2; axis++) {
        step_mask |= 1ULL << mount_profile.hardware.axes[axis].step_gpio;
        dir_mask |= 1ULL << mount_profile.hardware.axes[axis].dir_gpio;
    }
    gpio_config_t io = {
        .pin_bit_mask = step_mask | dir_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        return err;
    }
    for (int axis = 0; axis < 2; axis++) {
        gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].step_gpio, 0);
        gen_axis_init(&s_axis[axis]);
    }
    s_phase = false;
    s_fault = false;
    s_error = false;
    s_last_emit_us = esp_timer_get_time();
    s_frac_us = 0;
    for (int axis = 0; axis < 2; axis++) {
        s_last_rising_us[axis] = 0;
        s_last_falling_us[axis] = 0;
        s_last_dir_change_us[axis] = 0;
        s_dir_dirty[axis] = false;
        s_finish_notified[axis] = false;
    }
    s_fault_notified = false;

    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = GEN_TIMER_HZ,
        .intr_priority = 3,
    };
    if ((err = gptimer_new_timer(&cfg, &s_timer)) != ESP_OK) {
        return err;
    }
    gptimer_alarm_config_t alarm = {
        .alarm_count = 1,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    if ((err = gptimer_set_alarm_action(s_timer, &alarm)) != ESP_OK) {
        return err;
    }
    gptimer_event_callbacks_t cbs = { .on_alarm = gen_timer_isr };
    if ((err = gptimer_register_event_callbacks(s_timer, &cbs, NULL)) != ESP_OK) {
        return err;
    }
    if ((err = gptimer_enable(s_timer)) != ESP_OK) {
        return err;
    }
    return gptimer_start(s_timer);
}

/* Emission-opportunity tick period in seconds. */
double gen_hw_tick_period(void) {
    return (double) GEN_EMIT_US / 1000000.0;
}

/* Re-reference the executed position of one axis. */
void gen_hw_set_executed(int axis, int64_t steps) {
    if (axis < 0 || axis > 1) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    gen_axis_t *ax = &s_axis[axis];
    ax->executed = steps;
    /* Keep the desired reference consistent with the new executed position so the
     * next motion is planned from the re-referenced origin. */
    int64_t q;
    if (curve_q_from_int64(steps, &q)) {
        ax->origin_q = q;
    }
    portEXIT_CRITICAL(&s_lock);
}

/* True while a generator fault is latched. */
bool gen_hw_fault(void) {
    bool fault;
    portENTER_CRITICAL(&s_lock);
    fault = s_fault;
    portEXIT_CRITICAL(&s_lock);
    return fault;
}

/* Latch the motors ERROR in the generator: stop both axes and inhibit every
 * later load. */
void gen_hw_enter_error(void) {
    portENTER_CRITICAL(&s_lock);
    s_error = true;
    for (int axis = 0; axis < 2; axis++) {
        gen_axis_stop(&s_axis[axis]);
    }
    portEXIT_CRITICAL(&s_lock);
}

/* Release the generator ERROR inhibit. */
void gen_hw_clear_error(void) {
    portENTER_CRITICAL(&s_lock);
    s_error = false;
    portEXIT_CRITICAL(&s_lock);
}

/* Load a finite trajectory on one axis; rejected while faulted or in ERROR. */
bool gen_hw_load_trajectory(int axis, const curve_trajectory_t *traj, uint32_t quantum) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && !s_error && gen_axis_load_trajectory(&s_axis[axis], traj, quantum);
    if (ok) {
        s_finish_notified[axis] = false;   /* arm the completion notification */
    }
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

/* Load an open-ended velocity on one axis; rejected while faulted or in ERROR. */
bool gen_hw_load_velocity(int axis, double velocity, double h, uint32_t quantum) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && !s_error && gen_axis_load_velocity(&s_axis[axis], velocity, h, quantum);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

/* Arm a guide on one axis; rejected while faulted or in ERROR. */
bool gen_hw_guide(int axis, int64_t guide_d1, int64_t duration) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && !s_error && gen_axis_guide(&s_axis[axis], guide_d1, duration);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

/* Set operational limits on one axis. */
void gen_hw_set_limits(int axis, int64_t min_steps, int64_t max_steps) {
    if (axis < 0 || axis > 1) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    gen_axis_set_limits(&s_axis[axis], min_steps, max_steps);
    portEXIT_CRITICAL(&s_lock);
}

/* Stop both axes: cancel motion and guides, preserving any in-progress pulse for
 * the ISR to finish. */
void gen_hw_stop(void) {
    portENTER_CRITICAL(&s_lock);
    for (int axis = 0; axis < 2; axis++) {
        gen_axis_stop(&s_axis[axis]);   /* cancels motion + guide, keeps pulse_high */
        /* Do NOT drop STEP LOW here: the ISR cleanup phase finishes the
         * in-progress pulse once the minimum HIGH has elapsed, and only that
         * phase publishes electrical rest (pulse_high -> false). */
    }
    portEXIT_CRITICAL(&s_lock);
}

/* Stop one axis, preserving its in-progress pulse. */
void gen_hw_stop_axis(int axis) {
    if (axis < 0 || axis > 1) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    gen_axis_stop(&s_axis[axis]);
    portEXIT_CRITICAL(&s_lock);
}

/* Register the task the ISR notifies when a finite move finishes or a fault
 * occurs. */
void gen_hw_set_notify_task(TaskHandle_t task) {
    s_notify_task = task;
}

/* Fill a coherent snapshot from one axis state. */
static void fill_snapshot(const gen_axis_t *ax, gen_axis_snapshot_t *out) {
    out->running = ax->running;
    out->finite = ax->finite;
    out->executed = ax->executed;
    out->pulse_high = ax->pulse_high;
    out->pending_q = ax->pending_q;
    out->guide_active = (ax->guide.d1 != 0)
                        && ((ax->now - ax->guide.start) < ax->guide.duration);
}

/* Snapshot one axis; false on a bad axis or NULL output. */
bool gen_hw_axis_snapshot(int axis, gen_axis_snapshot_t *out) {
    if (axis < 0 || axis > 1 || out == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    fill_snapshot(&s_axis[axis], out);
    portEXIT_CRITICAL(&s_lock);
    return true;
}

/* Snapshot both axes together. */
void gen_hw_axis_snapshots(gen_axis_snapshot_t *ra, gen_axis_snapshot_t *dec) {
    if (ra == NULL || dec == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    fill_snapshot(&s_axis[0], ra);
    fill_snapshot(&s_axis[1], dec);
    portEXIT_CRITICAL(&s_lock);
}
