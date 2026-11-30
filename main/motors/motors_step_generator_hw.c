/* Motors - motors_step_generator_hw.c
 *
 * EXPERIMENTAL (REF02.2B) — GPTimer + GPIO layer of the step generator.
 *
 * Timing (E02/E12): ONE GPTimer at 80 kHz with alternating phases gives 40 kHz
 * emission opportunities.  The electrical minimums (STEP HIGH/LOW and rising-edge
 * separation) are enforced with REAL timestamps (esp_timer_get_time), not by
 * assuming the phases fire on schedule — a delayed-then-burst ISR could otherwise
 * violate them.
 *
 * Time/fault (E07/E14/E16): elapsed ticks from the monotonic clock; a delay
 * beyond GEN_MAX_RECOVERY_TICKS or a pending displacement beyond
 * GEN_MAX_PENDING_STEPS is a bounded global fault that inhibits BOTH axes.
 */

#include "motors_step_generator_hw.h"

#include "mount_profile.h"

#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_cpu.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#define GEN_TIMER_HZ            80000u   /* 12.5 us per ISR                   */
#define GEN_EMIT_US             25u      /* 25 us per emission opportunity    */
/* Driver electrical minimums (TMC2209 ~100 ns; 2 us is a conservative margin). */
#define GEN_MIN_HIGH_US         2u
#define GEN_MIN_LOW_US          2u
/* Safe emission interval (E20): one pulse per opportunity at 40 kHz = 25 us.
 * Distinct from the driver minimums above — this is the generator budget, not a
 * driver constraint. */
#define GEN_MIN_RISING_INTERVAL_US   GEN_EMIT_US
/* DIR setup/hold: DIR stable before the rising edge (setup) and after the last
 * rising edge (hold) — ~100 ns driver; 2 us margin each. */
#define GEN_DIR_SETUP_US        2u
#define GEN_DIR_HOLD_US         2u
/* Conservative experimental recovery ceiling: an emission delay beyond this
 * (ticks of GEN_EMIT_US) is a bounded fault, not physically validated. */
#define GEN_MAX_RECOVERY_TICKS  200u
/* Maximum recoverable pending displacement (canonical steps). */
#define GEN_MAX_PENDING_STEPS   2000
#define GEN_MAX_PENDING_Q       ((int64_t) GEN_MAX_PENDING_STEPS * CURVE_Q_ONE)

static gptimer_handle_t s_timer;

static gen_axis_t s_axis[2];
static gen_hw_metrics_t s_metrics;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static bool s_phase;          /* false = emission, true = cleanup          */
static bool s_fault;          /* latched generator fault (inhibit emission) */
static int64_t s_last_emit_us;
static int64_t s_frac_us;
static int64_t s_last_rising_us[2];
static int64_t s_last_falling_us[2];
static int64_t s_last_dir_change_us[2];
static int64_t s_last_pulse_us[2];
static uint32_t s_interval_min[2];
static uint32_t s_interval_max[2];
static bool s_dir_dirty[2];     /* logical DIR changed but the GPIO not applied yet */

/* Pulse emission (E12/E20): raise STEP only if the driver minimums AND the safe
 * emission interval allow it.  Returns false (not emitted) so the generator does
 * not account the pulse. */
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
    const uint32_t low = (uint32_t) (now - s_last_falling_us[axis]);
    s_last_rising_us[axis] = now;
    if (low < s_metrics.low_min_us[axis] || s_metrics.low_min_us[axis] == 0) {
        s_metrics.low_min_us[axis] = low;
    }

    if (s_last_pulse_us[axis] != 0) {
        uint32_t dt = (uint32_t) (now - s_last_pulse_us[axis]);
        if (dt < s_interval_min[axis] || s_interval_min[axis] == 0) {
            s_interval_min[axis] = dt;
        }
        if (dt > s_interval_max[axis]) {
            s_interval_max[axis] = dt;
        }
    }
    s_last_pulse_us[axis] = now;
    s_metrics.pulses[axis]++;
    return true;
}

/* Set the DIR level that yields `dir` (positive rotation -> dir_positive_level). */
static void set_dir_gpio(int axis, int dir) {
    const bool positive = (dir > 0);
    const bool high = (positive == mount_profile.axes[axis].dir_positive_level);
    gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].dir_gpio, high ? 1 : 0);
}

static bool IRAM_ATTR gen_timer_isr(gptimer_handle_t timer,
                                    const gptimer_alarm_event_data_t *edata,
                                    void *ctx) {
    (void) timer;
    (void) edata;
    (void) ctx;
    const uint32_t start_cycles = esp_cpu_get_cycle_count();

    portENTER_CRITICAL_ISR(&s_lock);

    s_phase = !s_phase;
    if (s_phase) {
        /* Cleanup phase (E12): drop the falling edge only once min HIGH elapsed. */
        const int64_t now = esp_timer_get_time();
        for (int axis = 0; axis < 2; axis++) {
            if (s_axis[axis].pulse_high && now - s_last_rising_us[axis] >= GEN_MIN_HIGH_US) {
                const uint32_t high = (uint32_t) (now - s_last_rising_us[axis]);
                gpio_set_level((gpio_num_t) mount_profile.hardware.axes[axis].step_gpio, 0);
                gen_axis_falling(&s_axis[axis]);
                s_last_falling_us[axis] = now;
                if (high < s_metrics.high_min_us[axis] || s_metrics.high_min_us[axis] == 0) {
                    s_metrics.high_min_us[axis] = high;
                }
                if (high > s_metrics.high_max_us[axis]) {
                    s_metrics.high_max_us[axis] = high;
                }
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
            /* fault latched: no new emission until gen_hw_reset() */
        } else if (elapsed > GEN_MAX_RECOVERY_TICKS) {
            /* excessive delay: bounded global fault (E07). */
            s_fault = true;
            gen_axis_stop(&s_axis[0]);
            gen_axis_stop(&s_axis[1]);
        } else {
            if (elapsed > 1) {
                s_metrics.delayed_events++;
                s_metrics.delayed_ticks_total += (uint64_t) (elapsed - 1);
                if (elapsed > s_metrics.delayed_max_ticks) {
                    s_metrics.delayed_max_ticks = (uint32_t) elapsed;
                }
            }
            bool axis_fault = false;
            for (int axis = 0; axis < 2; axis++) {
                const int old_dir = s_axis[axis].dir;
                if (!gen_axis_step(&s_axis[axis], axis, elapsed, GEN_MAX_PENDING_Q,
                                   gen_emit_pulse, NULL)) {
                    axis_fault = true;
                    break;
                }
                if (s_dir_dirty[axis]) {
                    /* E34: retry the deferred DIR change (the hold may have
                     * elapsed since), even though the logical dir did not change
                     * again. */
                    const int64_t now = esp_timer_get_time();
                    if (now - s_last_rising_us[axis] >= GEN_DIR_HOLD_US) {
                        set_dir_gpio(axis, s_axis[axis].dir);
                        s_last_dir_change_us[axis] = now;
                        s_dir_dirty[axis] = false;
                    }
                } else if (s_axis[axis].dir != old_dir && s_axis[axis].dir != 0) {
                    /* DIR change (E04/E31): apply only once the DIR hold (time
                     * since the last rising edge) has elapsed; otherwise defer
                     * the change and its emission. */
                    const int64_t now = esp_timer_get_time();
                    if (now - s_last_rising_us[axis] >= GEN_DIR_HOLD_US) {
                        set_dir_gpio(axis, s_axis[axis].dir);
                        s_last_dir_change_us[axis] = now;
                        s_dir_dirty[axis] = false;
                    } else {
                        s_dir_dirty[axis] = true;   /* GPIO lags the logical dir */
                    }
                }
                if (s_axis[axis].pending_q > s_metrics.max_pending_q) {
                    s_metrics.max_pending_q = s_axis[axis].pending_q;
                }
            }
            /* A fault already handled inside gen_axis_step (excessive debt or
             * arithmetic): no further pending check needed here (E22). */
            if (axis_fault) {
                /* E14: one axis failing inhibits the other immediately. */
                s_fault = true;
                gen_axis_stop(&s_axis[0]);
                gen_axis_stop(&s_axis[1]);
            }
        }
    }

    /* All shared metrics are updated under the lock (E16): coherent 64-bit. */
    const uint32_t cycles = esp_cpu_get_cycle_count() - start_cycles;
    s_metrics.isr_count++;
    s_metrics.isr_cycles_total += cycles;
    if (cycles > s_metrics.isr_cycles_max) {
        s_metrics.isr_cycles_max = cycles;
    }

    portEXIT_CRITICAL_ISR(&s_lock);
    return false;
}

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
    s_metrics = (gen_hw_metrics_t){0};
    s_phase = false;
    s_fault = false;
    s_last_emit_us = esp_timer_get_time();
    s_frac_us = 0;
    for (int axis = 0; axis < 2; axis++) {
        s_last_rising_us[axis] = 0;
        s_last_falling_us[axis] = 0;
        s_last_dir_change_us[axis] = 0;
        s_last_pulse_us[axis] = 0;
        s_interval_min[axis] = 0;
        s_interval_max[axis] = 0;
        s_dir_dirty[axis] = false;
    }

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

bool gen_hw_load_trajectory(int axis, const curve_trajectory_t *traj, uint32_t quantum) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && gen_axis_load_trajectory(&s_axis[axis], traj, quantum);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

bool gen_hw_load_velocity(int axis, double velocity, double h, uint32_t quantum) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && gen_axis_load_velocity(&s_axis[axis], velocity, h, quantum);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

bool gen_hw_guide(int axis, int64_t guide_d1, int64_t duration) {
    if (axis < 0 || axis > 1) {
        return false;
    }
    bool ok;
    portENTER_CRITICAL(&s_lock);
    ok = !s_fault && gen_axis_guide(&s_axis[axis], guide_d1, duration);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

void gen_hw_set_limits(int axis, int64_t min_steps, int64_t max_steps) {
    if (axis < 0 || axis > 1) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    gen_axis_set_limits(&s_axis[axis], min_steps, max_steps);
    portEXIT_CRITICAL(&s_lock);
}

void gen_hw_clear_limits(int axis) {
    if (axis < 0 || axis > 1) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    gen_axis_clear_limits(&s_axis[axis]);
    portEXIT_CRITICAL(&s_lock);
}

void gen_hw_stop(void) {
    portENTER_CRITICAL(&s_lock);
    for (int axis = 0; axis < 2; axis++) {
        gen_axis_stop(&s_axis[axis]);   /* cancels motion + guide, keeps pulse_high */
        /* E18: do NOT drop STEP LOW here.  The ISR cleanup phase finishes the
         * in-progress pulse once the minimum HIGH has elapsed; electrical rest is
         * only published (pulse_high -> false) by that phase, never by STOP. */
    }
    portEXIT_CRITICAL(&s_lock);
}

void gen_hw_reset(void) {
    /* E14: clears the fault only; pre-fault trajectories are already cancelled
     * and are NOT reactivated. */
    portENTER_CRITICAL(&s_lock);
    s_fault = false;
    portEXIT_CRITICAL(&s_lock);
}

bool gen_hw_axis_snapshot(int axis, gen_axis_snapshot_t *out) {
    if (axis < 0 || axis > 1 || out == NULL) {
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    const gen_axis_t *ax = &s_axis[axis];
    out->running = ax->running;
    out->finite = ax->finite;
    out->executed = ax->executed;
    out->dir = ax->dir;
    out->pulse_high = ax->pulse_high;
    out->pending_q = ax->pending_q;
    out->finish = ax->finish;
    portEXIT_CRITICAL(&s_lock);
    return true;
}

gen_hw_metrics_t gen_hw_metrics(void) {
    gen_hw_metrics_t m;
    portENTER_CRITICAL(&s_lock);
    m = s_metrics;
    m.interval_min_us[0] = s_interval_min[0];
    m.interval_min_us[1] = s_interval_min[1];
    m.interval_max_us[0] = s_interval_max[0];
    m.interval_max_us[1] = s_interval_max[1];
    m.fault = s_fault;
    portEXIT_CRITICAL(&s_lock);
    return m;
}

void gen_hw_metrics_reset(void) {
    portENTER_CRITICAL(&s_lock);
    s_metrics = (gen_hw_metrics_t){0};
    for (int axis = 0; axis < 2; axis++) {
        s_interval_min[axis] = 0;
        s_interval_max[axis] = 0;
        s_last_pulse_us[axis] = 0;   /* so the first pulse has no stale interval */
    }
    portEXIT_CRITICAL(&s_lock);
}
