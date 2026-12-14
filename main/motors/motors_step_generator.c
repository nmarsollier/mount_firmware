/* Motors - motors_step_generator.c
 *
 * Pure per-axis state machine of the step generator (see the header).
 *
 * The hot path advances the loaded motion with incremental finite differences
 * (p += d1; d1 += d2), crossing segment boundaries by re-adopting the next
 * segment's velocity.  DIR is derived from the sign of the remaining
 * displacement.  A finite trajectory finishes once it reaches its destination or
 * a limit and no pulse is pending.
 */

#include "motors_internal.h"

#include <math.h>
#include <stddef.h>

#include "esp_attr.h"

/* Reset the relative motion state only.  The ELECTRICAL state (pulse_high, dir)
 * is deliberately preserved so a stop can finish an in-progress pulse; the
 * guide, time, origin, executed position and limits are persistent. */
static void IRAM_ATTR motion_reset(gen_axis_t *ax) {
    ax->running = false;
    ax->finite = false;
    ax->transition = false;
    ax->transition_d1 = 0;
    ax->seg = 0;
    ax->t = 0;
    ax->p = 0;
    ax->d1 = 0;
    ax->dest_q = 0;
    ax->quantum = 0;
    ax->pending_q = 0;
    ax->finish = GEN_FINISH_NONE;
    ax->limited = false;
    ax->fault_reason = GEN_FAULT_NONE;
}

/* Fresh per-axis reset for startup. */
void gen_axis_init(gen_axis_t *ax) {
    motion_reset(ax);
    ax->guide = (curve_guide_t){0};
    ax->now = 0;
    ax->origin_q = 0;
    ax->executed = 0;
    ax->has_limits = false;
    ax->limit_min_q = 0;
    ax->limit_max_q = 0;
    ax->pulse_high = false;
    ax->dir = 0;
}

/* Base desired position (origin + relative integral), excluding the guide.
 * Returns false if the executed position or the sum is out of the Q28.36 range. */
static bool gen_base_desired(const gen_axis_t *ax, int64_t *out) {
    if (!ax->running) {
        return curve_q_from_int64(ax->executed, out);
    }
    const int64_t rel = (ax->finite && !ax->transition && ax->seg >= ax->traj.count)
                        ? ax->dest_q : ax->p;
    return !__builtin_add_overflow(ax->origin_q, rel, out);
}

bool gen_axis_load_trajectory(gen_axis_t *ax, const curve_trajectory_t *traj,
                              uint32_t quantum) {
    if (ax->running || ax->pulse_high) {
        return false;   /* requires mathematical AND electrical rest */
    }
    if (traj == NULL || quantum == 0 || quantum >= (1u << 27) || traj->count == 0) {
        return false;   /* quantum must be < 2^27 so quantum*Q_ONE fits int64 */
    }
    int64_t dest_q;
    if (!curve_q_from_int64(traj->destination, &dest_q)) {
        return false;
    }
    if (traj->destination % (int64_t) quantum != 0) {
        return false;   /* the displacement must be a multiple of the quantum */
    }
    /* The origin is the executed position (the axis is at rest). */
    if (!curve_q_from_int64(ax->executed, &ax->origin_q)) {
        return false;
    }
    /* Validate the absolute destination is representable in Q28.36. */
    int64_t dest_abs_q;
    if (__builtin_add_overflow(ax->origin_q, dest_q, &dest_abs_q)) {
        return false;
    }
    motion_reset(ax);
    ax->guide = (curve_guide_t){0};   /* no guide during a finite trajectory */
    ax->running = true;
    ax->finite = true;
    ax->traj = *traj;   /* copied: the caller's stack frame may be gone */
    ax->quantum = quantum;
    ax->dest_q = dest_q;
    ax->seg = 0;
    ax->t = 0;
    ax->p = 0;
    ax->d1 = traj->seg[0].d1_start;
    return true;
}

bool gen_axis_load_velocity(gen_axis_t *ax, double velocity, double h, uint32_t quantum) {
    /* A velocity update is a mathematical setpoint: it may replace the slope
     * while an electrical pulse is still HIGH — the DIR change for a sign
     * reversal is deferred by the hardware layer, and the position origin is
     * re-adopted for continuity.  The resolution is not touched. */
    if (quantum == 0 || quantum >= (1u << 27) || !isfinite(velocity)
        || !isfinite(h) || h <= 0.0) {
        return false;
    }
    /* A pending limit termination is never erased by a subsequent velocity update: the
     * coordinator's non-finite limit branch consumes the finish (via gen_hw_stop).  This runs
     * under the same generator critical section as motion_reset below, so the ISR cannot record
     * a limit between the check and the reset.  The load is a no-op success, not a refusal, so the
     * caller neither faults nor publishes motion over the stopped axis. */
    if (ax->finish == GEN_FINISH_LIMIT) {
        return true;
    }
    int64_t vel_d1;
    if (!curve_q_from_double(velocity * h, &vel_d1)) {
        return false;
    }
    if (!gen_base_desired(ax, &ax->origin_q)) {
        return false;
    }
    motion_reset(ax);
    ax->running = true;
    ax->finite = false;
    ax->quantum = quantum;
    ax->d1 = vel_d1;
    return true;
}

bool gen_axis_load_transition(gen_axis_t *ax, const curve_trajectory_t *traj,
                              int64_t v1_d1, uint32_t quantum) {
    if (traj == NULL || quantum == 0 || quantum >= (1u << 27) || traj->count == 0) {
        return false;
    }
    /* A pending limit termination is never erased by a replacement. */
    if (ax->finish == GEN_FINISH_LIMIT) {
        return true;
    }
    /* Re-adopt the current desired position for continuity (before motion_reset). */
    if (!gen_base_desired(ax, &ax->origin_q)) {
        return false;
    }
    motion_reset(ax);
    ax->running = true;
    ax->finite = true;
    ax->transition = true;
    ax->transition_d1 = v1_d1;
    ax->traj = *traj;   /* copied: the caller's stack frame may be gone */
    ax->quantum = quantum;
    ax->seg = 0;
    ax->t = 0;
    ax->p = 0;
    ax->d1 = traj->seg[0].d1_start;
    return true;
}

/* Arm a PulseGuide correction; refused during a finite trajectory. */
bool gen_axis_guide(gen_axis_t *ax, int64_t guide_d1, int64_t duration) {
    if (ax->running && ax->finite && !ax->transition) {
        return false;   /* no PulseGuide during a position trajectory */
    }
    return curve_guide_start(&ax->guide, guide_d1, ax->now, duration);
}

/* Set operational position limits; an invalid configuration is rejected and
 * leaves the existing limits untouched. */
void gen_axis_set_limits(gen_axis_t *ax, int64_t min_steps, int64_t max_steps) {
    if (min_steps >= max_steps) {
        return;
    }
    int64_t min_q, max_q;
    if (!curve_q_from_int64(min_steps, &min_q) || !curve_q_from_int64(max_steps, &max_q)) {
        return;
    }
    ax->limit_min_q = min_q;
    ax->limit_max_q = max_q;
    ax->has_limits = true;
}

/* Advance the finite-difference state by `ticks` ticks. */
static bool IRAM_ATTR gen_advance(gen_axis_t *ax, int64_t ticks) {
    if (!ax->finite) {
        return curve_advance_n(&ax->p, &ax->d1, 0, ticks);   /* d2 == 0 */
    }
    while (ticks > 0 && ax->seg < ax->traj.count) {
        const curve_segment_t *s = &ax->traj.seg[ax->seg];
        const int64_t remaining = s->n - ax->t;
        if (remaining <= 0) {
            ax->seg++;
            if (ax->seg < ax->traj.count) {
                ax->d1 = ax->traj.seg[ax->seg].d1_start;   /* velocity-continuous */
                ax->t = 0;
            }
            continue;
        }
        const int64_t use = (ticks < remaining) ? ticks : remaining;
        if (!curve_advance_n(&ax->p, &ax->d1, s->d2, use)) {
            return false;
        }
        ax->t += use;
        ticks -= use;
        if (ax->t >= s->n) {
            ax->seg++;
            if (ax->seg < ax->traj.count) {
                ax->d1 = ax->traj.seg[ax->seg].d1_start;
                ax->t = 0;
            }
        }
    }
    /* A velocity-transition curve that just expired continues at its terminal velocity: consume
     * any remaining elapsed ticks at that velocity so execution time is never lost at the
     * transition boundary (a zero remainder is a no-op).  A zero terminal velocity (controlled
     * stop) stays finite so gen_axis_step finalizes the stop once the position settles. */
    if (ax->transition && ax->transition_d1 != 0 && ax->seg >= ax->traj.count) {
        ax->transition = false;
        ax->finite = false;   /* open-ended continuation at the terminal velocity */
        ax->d1 = ax->transition_d1;
        return curve_advance_n(&ax->p, &ax->d1, 0, ticks);
    }
    return true;
}

/* Relative desired position (destination boundary for finite, raw for open). */
static int64_t IRAM_ATTR gen_relative_desired(const gen_axis_t *ax) {
    if (!ax->finite || ax->transition) {
        return ax->p;
    }
    if (ax->seg >= ax->traj.count) {
        return ax->dest_q;   /* expired: snap to the relative destination */
    }
    if (ax->dest_q >= 0) {
        return (ax->p > ax->dest_q) ? ax->dest_q : ax->p;
    }
    return (ax->p < ax->dest_q) ? ax->dest_q : ax->p;
}

/* Signed magnitude, overflow-safe: returns false for INT64_MIN. */
static bool IRAM_ATTR q_magnitude(int64_t x, int64_t *out) {
    if (x == INT64_MIN) {
        return false;   /* |x| is not representable */
    }
    *out = (x >= 0) ? x : -x;
    return true;
}

/* Record the fault reason and return false, so the hardware layer can capture
 * why the step failed before it stops the axis. */
static bool IRAM_ATTR gen_axis_fault(gen_axis_t *ax, gen_fault_reason_t reason) {
    ax->fault_reason = reason;
    return false;
}

/* Advance one axis by `elapsed` ticks and emit a pulse when one is owed and
 * electrically safe; finish the trajectory at its destination or a limit. */
IRAM_ATTR bool gen_axis_step(gen_axis_t *ax, int axis, int64_t elapsed, int64_t max_pending_q,
                   gen_emit_fn emit, void *ctx) {
    if (!ax->running || elapsed <= 0) {
        ax->pending_q = 0;
        return true;
    }

    if (__builtin_add_overflow(ax->now, elapsed, &ax->now)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }

    if (!gen_advance(ax, elapsed)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }

    int64_t desired;
    if (__builtin_add_overflow(ax->origin_q, gen_relative_desired(ax), &desired)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }
    int64_t guide_disp;
    if (!curve_guide_displacement(&ax->guide, ax->now, &guide_disp)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }
    if (__builtin_add_overflow(desired, guide_disp, &desired)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }
    ax->limited = false;   /* refreshed each tick; a transient overshoot must not latch */
    if (ax->has_limits) {
        if (desired > ax->limit_max_q) {
            desired = ax->limit_max_q;
            ax->limited = true;   /* truncated by a limit */
        }
        if (desired < ax->limit_min_q) {
            desired = ax->limit_min_q;
            ax->limited = true;
        }
    }

    int64_t executed_q;
    if (!curve_q_from_int64(ax->executed, &executed_q)) {
        return gen_axis_fault(ax, GEN_FAULT_POSITION_RANGE);
    }
    int64_t err;
    if (__builtin_sub_overflow(desired, executed_q, &err)) {
        return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
    }
    int64_t mag;
    if (!q_magnitude(err, &mag)) {
        return gen_axis_fault(ax, GEN_FAULT_INTERNAL);
    }
    ax->pending_q = mag;

    /* Refuse to emit when the pending debt exceeds the recovery ceiling. */
    if (mag > max_pending_q) {
        return gen_axis_fault(ax, GEN_FAULT_PENDING_DEBT);
    }

    const int sign = (err > 0) ? 1 : (err < 0) ? -1 : 0;
    const int64_t quantum_q = (int64_t) ax->quantum * CURVE_Q_ONE;
    if (sign != 0 && mag >= quantum_q && !ax->pulse_high) {
        if (ax->dir != sign) {
            ax->dir = sign;   /* DIR change: defer the pulse one phase for setup */
        } else {
            /* Validate the resulting executed position BEFORE emitting the
             * physical pulse — both the add and its Q28.36 representability. */
            const int64_t delta = (int64_t) sign * (int64_t) ax->quantum;
            int64_t new_executed;
            if (__builtin_add_overflow(ax->executed, delta, &new_executed)) {
                return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
            }
            int64_t q_tmp;
            if (!curve_q_from_int64(new_executed, &q_tmp)) {
                return gen_axis_fault(ax, GEN_FAULT_POSITION_RANGE);
            }
            if (emit(axis, sign, ctx)) {
                ax->executed = new_executed;
                ax->pulse_high = true;
            }
        }
    }

    /* True while a temporary timed guide is still producing displacement. */
    bool guide_active = (ax->guide.d1 != 0)
                        && ((ax->now - ax->guide.start) < ax->guide.duration);

    /* A finite trajectory truncated by a limit finishes as soon as it is clamped and settled,
     * symmetrically with the non-finite path below — the other axis must not keep moving until
     * the originally planned trajectory expires (D18 global termination). */
    if (ax->finite && ax->limited && !ax->pulse_high && mag < quantum_q) {
        ax->running = false;
        ax->finish = GEN_FINISH_LIMIT;
    } else if (ax->finite && ax->transition && ax->seg >= ax->traj.count
               && !ax->pulse_high && mag < quantum_q && !guide_active) {
        /* Controlled stop: the transition's terminal velocity is zero and the executed position
         * has fully settled (no recoverable debt, no in-flight pulse, no active guide).  The
         * nonzero-terminal-velocity continuation is handled inside gen_advance, which already
         * switched the axis to open-ended motion, so this branch only ever sees a stop. */
        ax->transition = false;
        ax->running = false;
        ax->finish = GEN_FINISH_DESTINATION;
    } else if (ax->finite && !ax->transition && ax->seg >= ax->traj.count && !ax->pulse_high) {
        int64_t executed_q_after;
        if (!curve_q_from_int64(ax->executed, &executed_q_after)) {
            return gen_axis_fault(ax, GEN_FAULT_POSITION_RANGE);
        }
        int64_t err_after;
        if (__builtin_sub_overflow(desired, executed_q_after, &err_after)) {
            return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
        }
        int64_t mag_after;
        if (!q_magnitude(err_after, &mag_after)) {
            return gen_axis_fault(ax, GEN_FAULT_INTERNAL);
        }
        if (mag_after < quantum_q) {
            ax->running = false;
            /* Confirm DESTINATION only when the executed position EXACTLY
             * matches the absolute destination (origin + destination);
             * otherwise it is a real limit truncation (or a planning error). */
            if (ax->limited) {
                ax->finish = GEN_FINISH_LIMIT;
            } else {
                int64_t dest_abs_q;
                if (__builtin_add_overflow(ax->origin_q, ax->dest_q, &dest_abs_q)) {
                    return gen_axis_fault(ax, GEN_FAULT_OVERFLOW);
                }
                ax->finish = (executed_q_after == dest_abs_q)
                                 ? GEN_FINISH_DESTINATION : GEN_FINISH_LIMIT;
            }
        }
    }

    /* A non-finite (open-velocity) axis finishes only when it is clamped by a
     * limit this tick, has fully reached the clamped position (no recoverable
     * debt), no pulse is in flight and no temporary guide is still pushing it.
     * Otherwise it holds the clamped position and resumes once the guide expires
     * or the velocity reverses. */
    if (!ax->finite && ax->limited && !ax->pulse_high
        && mag < quantum_q && !guide_active) {
        ax->running = false;
        ax->finish = GEN_FINISH_LIMIT;
    }
    return true;
}

/* Stop one axis: cancel the motion, the active guide, the accumulated
 * corrections and the pending displacement, and adopt the executed position as
 * the new reference.  pulse_high and dir are preserved for safe electrical
 * completion. */
IRAM_ATTR void gen_axis_stop(gen_axis_t *ax) {
    motion_reset(ax);
    ax->guide = (curve_guide_t){0};
    int64_t q;
    if (!curve_q_from_int64(ax->executed, &q)) {
        /* Defensive clamp: executed is bounded in practice (the step would have
         * faulted before an out-of-range position). */
        const int64_t lim = ((1LL << (63 - CURVE_Q_FRAC_BITS)) - 1) * CURVE_Q_ONE;
        q = (ax->executed > 0) ? lim : -lim;
    }
    ax->origin_q = q;
}
