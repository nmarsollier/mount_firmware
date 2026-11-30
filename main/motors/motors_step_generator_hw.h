/* Motors — motors_step_generator_hw.h
 *
 * EXPERIMENTAL (REF02.2B) — GPTimer + GPIO layer of the step generator.
 * Kept for REF02.3 integration; not compiled into the production build.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "motors_curve.h"
#include "motors_step_generator.h"

/* Coherent snapshot of one axis (a copy, never a pointer into the ISR state). */
typedef struct {
    bool running;
    bool finite;
    int64_t executed;      /* persistent canonical position */
    int dir;               /* current applied direction (+1/-1/0) */
    bool pulse_high;
    int64_t pending_q;     /* Q: |desired - executed|        */
    gen_finish_t finish;   /* how the last finite move finished */
} gen_axis_snapshot_t;

/* Instrumentation snapshot (read from a task; the ISR is the writer).  All
 * timing values are SOFTWARE timestamps (esp_timer_get_time / cycle counter) —
 * they estimate the electrical signals, they do not measure them; the true
 * electrical times require a logic analyzer. */
typedef struct {
    uint64_t isr_count;
    uint64_t isr_cycles_total;
    uint32_t isr_cycles_max;
    uint64_t delayed_events;
    uint64_t delayed_ticks_total;
    uint32_t delayed_max_ticks;   /* max emission delay observed (ticks) */
    uint64_t pulses[2];
    uint32_t interval_min_us[2];  /* min rising-edge interval (software) */
    uint32_t interval_max_us[2];  /* max rising-edge interval (software) */
    uint32_t high_min_us[2];      /* min STEP HIGH (software)          */
    uint32_t high_max_us[2];      /* max STEP HIGH (software)          */
    uint32_t low_min_us[2];       /* min STEP LOW (software)           */
    int64_t max_pending_q;
    bool fault;
} gen_hw_metrics_t;

/* Initialize the generator hardware (one GPTimer + STEP/DIR GPIO) and start it.
 * The firmware starts with no motion and no emission. */
esp_err_t gen_hw_init(void);

/* Load a motion on one axis.  Rejected while a fault is latched. */
bool gen_hw_load_trajectory(int axis, const curve_trajectory_t *traj, uint32_t quantum);
bool gen_hw_load_velocity(int axis, double velocity, double h, uint32_t quantum);

/* Arm a PulseGuide correction on one axis.  Rejected while a fault is latched. */
bool gen_hw_guide(int axis, int64_t guide_d1, int64_t duration);

/* Set / clear operational position limits on one axis. */
void gen_hw_set_limits(int axis, int64_t min_steps, int64_t max_steps);
void gen_hw_clear_limits(int axis);

/* Stop both axes: cancel motions + guides, drop pending displacement, finish any
 * in-progress pulse's falling edge. */
void gen_hw_stop(void);

/* Clear a latched fault so the generator can emit again (explicit action).
 * Does NOT reactivate pre-fault trajectories (they were already cancelled). */
void gen_hw_reset(void);

/* Coherent snapshot of one axis.  Returns false on a bad axis / NULL out. */
bool gen_hw_axis_snapshot(int axis, gen_axis_snapshot_t *out);

/* Coherent instrumentation snapshot. */
gen_hw_metrics_t gen_hw_metrics(void);

/* Reset the accumulated instrumentation (per-run report, not boot totals). */
void gen_hw_metrics_reset(void);
