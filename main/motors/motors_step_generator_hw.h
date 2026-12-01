/* Motors — motors_step_generator_hw.h
 *
 * GPTimer + GPIO layer of the step generator.  The timer alternates emission and
 * cleanup phases to produce emission opportunities one emission interval apart;
 * the ISR enforces the electrical minimums (STEP HIGH/LOW, DIR setup/hold) with
 * real timestamps.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "motors_curve.h"
#include "motors_step_generator.h"

/* Coherent snapshot of one axis (a copy, never a pointer into the ISR state). */
typedef struct {
    bool running;
    bool finite;
    int64_t executed;      /* persistent canonical position */
    bool pulse_high;
    int64_t pending_q;     /* Q: |desired - executed|        */
    bool guide_active;     /* the PulseGuide correction is still producing displacement */
    gen_finish_t finish;   /* how the last finite motion finished (NONE while running) */
} gen_axis_snapshot_t;

/* Minimal diagnostic of the first latched generator fault, captured in the ISR
 * before gen_axis_stop() resets the axis state.  Only valid while gen_hw_fault()
 * is true. */
typedef struct {
    gen_fault_reason_t reason;  /* why the fault was latched           */
    int axis;                   /* failing axis, or -1 for a global fault */
    int64_t elapsed;            /* emission-opportunity ticks this call */
    int64_t executed;           /* canonical steps at the fault          */
    int64_t pending_q;          /* Q: |desired - executed| at the fault */
    bool finite;                /* true = trajectory, false = velocity  */
    uint32_t quantum;           /* canonical steps per pulse             */
} gen_fault_capture_t;

/* Initialize the generator hardware (one GPTimer + STEP/DIR GPIO) and start it.
 * The firmware starts with no motion and no emission. */
esp_err_t gen_hw_init(void);

/* Tick period (seconds) of one emission opportunity — the `h` the planner passes
 * to curve_plan_finite and gen_hw_load_velocity.  Derived from the single
 * generator clock so callers never duplicate the timing. */
double gen_hw_tick_period(void);

/* Overwrite the executed canonical position of one axis.  The single authority
 * over physical position is the generator, so re-referencing HOME must reset it
 * here (and only while the axis is at rest). */
void gen_hw_set_executed(int axis, int64_t steps);

/* True while a generator fault is latched (inhibits emission on both axes). */
bool gen_hw_fault(void);

/* Emit the first latched generator fault's diagnostic exactly once.  Call from
 * the coordinator, outside any critical section. */
void gen_hw_log_fault(void);

/* Latch the motors ERROR state in the generator: stops both axes and inhibits
 * every subsequent load, so an operation admitted before the error cannot
 * reactivate the generator afterwards.  Cleared on recovery. */
void gen_hw_enter_error(void);
void gen_hw_clear_error(void);

/* Load a motion on one axis.  Rejected while a fault is latched. */
bool gen_hw_load_trajectory(int axis, const curve_trajectory_t *traj, uint32_t quantum);
bool gen_hw_load_velocity(int axis, double velocity, double h, uint32_t quantum);

/* Arm a PulseGuide correction on one axis.  Rejected while a fault is latched. */
bool gen_hw_guide(int axis, int64_t guide_d1, int64_t duration);

/* Set the operational position limits on one axis. */
void gen_hw_set_limits(int axis, int64_t min_steps, int64_t max_steps);

/* Stop both axes: cancel motions + guides, drop pending displacement, finish any
 * in-progress pulse's falling edge. */
void gen_hw_stop(void);

/* Stop one axis (cancel its motion + guide, preserve the in-progress pulse). */
void gen_hw_stop_axis(int axis);

/* Coherent snapshot of one axis.  Returns false on a bad axis / NULL out. */
bool gen_hw_axis_snapshot(int axis, gen_axis_snapshot_t *out);

/* Coherent snapshots of both axes under a single lock acquisition. */
void gen_hw_axis_snapshots(gen_axis_snapshot_t *ra, gen_axis_snapshot_t *dec);

/* Register the task the ISR notifies when a finite trajectory finishes or a
 * generator fault occurs (so the coordinator wakes instead of polling). */
void gen_hw_set_notify_task(TaskHandle_t task);
