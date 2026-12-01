/* Motors — motors_step_generator.h
 *
 * Pure per-axis state machine of the step generator.  No hardware dependency:
 * it advances a curve with incremental finite differences and decides pulse
 * emission against the persistent executed counter.  The GPTimer/GPIO layer lives
 * in motors_step_generator_hw.c.
 *
 * Separation of concerns:
 *   - the MATHEMATICAL motion (running, curve, guide, position) is reset by a
 *     stop;
 *   - the ELECTRICAL state (pulse_high, dir) survives a motion reset so a stop
 *     can finish an in-progress pulse and a new trajectory reuses the applied
 *     DIR.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "motors_curve.h"

/* How a finite trajectory finished. */
typedef enum {
    GEN_FINISH_NONE = 0,     /* still running / idle */
    GEN_FINISH_DESTINATION,  /* reached the finite destination */
    GEN_FINISH_LIMIT,        /* truncated by an operational limit */
} gen_finish_t;

/* Why gen_axis_step() reported a fault (GEN_FAULT_EMISSION_DELAY is latched by
 * the hardware layer, the rest inside gen_axis_step()). */
typedef enum {
    GEN_FAULT_NONE = 0,        /* no fault */
    GEN_FAULT_EMISSION_DELAY,  /* elapsed > recovery ceiling */
    GEN_FAULT_PENDING_DEBT,    /* |desired - executed| > recovery ceiling */
    GEN_FAULT_OVERFLOW,        /* arithmetic overflow */
    GEN_FAULT_POSITION_RANGE,  /* executed position unrepresentable in Q */
    GEN_FAULT_INTERNAL,        /* other internal error */
} gen_fault_reason_t;

/* Per-axis runtime state.  Owned by the generator; read by the hardware layer
 * and the snapshot API. */
typedef struct {
    /* Motion source — finite trajectory or open-ended velocity. */
    bool running;                    /* a motion is active                */
    bool finite;                     /* true = trajectory, false = velocity */
    curve_trajectory_t traj;         /* finite trajectory (finite), copied  */
    uint8_t seg;                     /* current segment index             */
    int64_t t;                       /* ticks consumed within segment     */
    int64_t p;                       /* Q: relative integral              */
    int64_t d1;                      /* Q: current D1                     */
    int64_t dest_q;                  /* Q: relative destination (finite)  */
    uint32_t quantum;                /* canonical steps per pulse         */

    /* PulseGuide — independent temporal velocity correction. */
    curve_guide_t guide;
    int64_t now;                     /* global tick (guide timing)        */

    /* Persistent position. */
    int64_t origin_q;                /* Q: desired position at motion start */
    int64_t executed;                /* canonical steps, PERSISTENT       */

    /* Direction + electrical. */
    int dir;                         /* +1 / -1 / 0 (applied DIR)         */
    bool pulse_high;                 /* rising edge out, falling pending  */

    /* Configurable position limits. */
    bool has_limits;
    int64_t limit_min_q;             /* Q: lower clamp                    */
    int64_t limit_max_q;             /* Q: upper clamp                    */

    /* Diagnostics. */
    int64_t pending_q;               /* Q: current |desired - executed|   */
    gen_finish_t finish;             /* how the last finite move finished */
    bool limited;                    /* the desired was clamped by a limit */
    gen_fault_reason_t fault_reason; /* why the last step failed           */
} gen_axis_t;

/* Pulse emission callback (hardware layer).  Returns true if the pulse was
 * emitted (electrically safe); false means "not emitted now — retry later"
 * (e.g. the minimum STEP interval has not elapsed), so the generator does not
 * account it. */
typedef bool (*gen_emit_fn)(int axis, int dir, void *ctx);

/* ── Per-axis API ────────────────────────────────────────────────────────── */

/* Fresh reset for startup: no motion, executed == 0, no limits, DIR cleared. */
void gen_axis_init(gen_axis_t *ax);

/* Load a finite trajectory.  The curve origin is the current desired position
 * (the executed counter is NOT reset — it is persistent).  Returns false on
 * invalid input or while a pulse is electrically active. */
bool gen_axis_load_trajectory(gen_axis_t *ax, const curve_trajectory_t *traj,
                              uint32_t quantum);

/* Load an open-ended constant velocity (tracking / MoveAxis), in steps/second.
 * Maintains position continuity.  Returns false on invalid input. */
bool gen_axis_load_velocity(gen_axis_t *ax, double velocity, double h, uint32_t quantum);

/* Arm a PulseGuide correction.  A new guide replaces the previous one, keeping
 * the accrued displacement.  Returns false on overflow. */
bool gen_axis_guide(gen_axis_t *ax, int64_t guide_d1, int64_t duration);

/* Set operational position limits (absolute canonical steps).  An invalid
 * configuration (min >= max or out of range) is rejected and leaves the existing
 * limits untouched. */
void gen_axis_set_limits(gen_axis_t *ax, int64_t min_steps, int64_t max_steps);

/* Advance one axis by `elapsed` ticks and, if a pulse is owed and electrically
 * safe, emit it via `emit` and account the executed counter.  A finite
 * trajectory finishes (running -> false) once it reaches its destination or a
 * limit and no pulse is pending.  `max_pending_q` is the operational recovery
 * ceiling: if |desired - executed| reaches it, the axis faults (returns false)
 * WITHOUT emitting — obsolete/unsafe debt is never recovered.  Returns false on
 * arithmetic failure or excessive pending debt. */
bool gen_axis_step(gen_axis_t *ax, int axis, int64_t elapsed, int64_t max_pending_q,
                   gen_emit_fn emit, void *ctx);

/* Stop one axis: cancel the motion, the active guide, the accumulated
 * corrections and the pending displacement; adopt the executed position as the
 * new reference.  The electrical pulse state (pulse_high) and DIR are preserved
 * for safe completion by the hardware layer. */
void gen_axis_stop(gen_axis_t *ax);

/* Record the falling edge of the in-progress pulse (hardware layer). */
static inline void gen_axis_falling(gen_axis_t *ax) {
    ax->pulse_high = false;
}
