/* Motors — motors_axis_exec.c
 *
 * Per-axis motion executor: the single implementation that materializes a signed
 * velocity consigna into STEP pulses.  One executor instance per axis (RA, DEC);
 * each is processed independently and non-blockingly with respect to the other.
 *
 * The planner (motors_motion_task.c) decides WHAT to move and hands each axis a
 * signed velocity, an emission geometry (canonical steps per pulse) and a
 * destination when there is one; this module decides HOW to emit it:
 *   - fractional accumulation in emitted pulses, integrated with the velocity
 *     that was in effect over the elapsed interval;
 *   - adaptive emission: uniform batches in the fast regime (period fits one RMT
 *     symbol), a single pulse whose idle is the loop's sleep in the slow regime;
 *   - a double buffer per axis with safe pointer swap (a buffer is reused only
 *     after its own transmission confirms);
 *   - non-blocking direction change (DIR flips only once no transmission is
 *     committed);
 *   - limit and finite-destination clamp against the projected position
 *     (canonical position plus committed-but-unconfirmed pulses).
 *
 * The executor owns the physical state of an axis (buffers, DIR, canonical
 * counters); it never decides trajectories, destinations or speeds.
 */
#include "motors_internal.h"

#include <math.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Sleep ceiling: even at a very slow rate the executor wakes at least this
 * often, so a setpoint update or STOP is never delayed by a long idle. */
#define AXIS_EXEC_MAX_SLEEP_US          50000U
/* Max step period (RMT ticks) that still fits a STEP pulse + idle in a single
 * RMT symbol (15-bit duration field).  Above it the idle is handled as a sleep
 * (interruptible), never as a long RMT transmission. */
#define AXIS_EXEC_FAST_MAX_PERIOD_TICKS 32767U

/* =========================================================================
 * Limit clamp — applied per emission by the executor.
 * ========================================================================= */

/* Clamp a batch so the axis never emits a step past its limit.  Applied per
 * batch, so a limit changed while a move is in flight still holds. */
uint32_t motors_clamp_ra_batch(int64_t current, int sign, uint32_t batch, uint32_t spp) {
    int64_t limit = (sign > 0) ? motors_deg_to_steps(motors_state.limits.ra_max)
                               : motors_deg_to_steps(motors_state.limits.ra_min);
    int64_t headroom = (sign > 0) ? (limit - current) : (current - limit);
    uint32_t max_steps = (headroom > 0) ? (uint32_t)(headroom / (int64_t)spp) : 0;
    return (batch > max_steps) ? max_steps : batch;
}

uint32_t motors_clamp_dec_batch(int64_t current, int sign, uint32_t batch, uint32_t spp) {
    int64_t limit = (sign > 0) ? motors_deg_to_steps(motors_state.limits.dec_max)
                               : motors_deg_to_steps(motors_state.limits.dec_min);
    int64_t headroom = (sign > 0) ? (limit - current) : (current - limit);
    uint32_t max_steps = (headroom > 0) ? (uint32_t)(headroom / (int64_t)spp) : 0;
    return (batch > max_steps) ? max_steps : batch;
}

/* =========================================================================
 * Drain — reconcile committed batches after a motion ends.
 * ========================================================================= */

/* Account the two submitted batches (ping + pong) for one axis, each exactly
 * once, within a shared deadline.  Returns false when the deadline expires with
 * a batch unconfirmed. */
bool motors_drain_axis_batches(uint32_t batch[2], int ping, int pong,
                               int sign, uint32_t spp, int64_t *steps,
                               bool (*try_wait)(void), int64_t deadline_us) {
    while (batch[ping] > 0 || batch[pong] > 0) {
        if (batch[ping] == 0 && batch[pong] > 0) {
            batch[ping] = batch[pong];
            batch[pong] = 0;
        }
        if (batch[ping] > 0 && try_wait()) {
            /* Consume and account even past the deadline, so a completed batch
             * is never lost because the *other* axis exhausted it. */
            portENTER_CRITICAL(&motors_state_lock);
            *steps += (int64_t)sign * (int64_t)batch[ping] * (int64_t)spp;
            portEXIT_CRITICAL(&motors_state_lock);
            batch[ping] = batch[pong];
            batch[pong] = 0;
        } else if (batch[ping] > 0) {
            motors_test_hook_drain_wait();
            if (motors_status_is_error(motors_state.status)) {
                return false;
            }
            if (esp_timer_get_time() > deadline_us) {
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    return true;
}

/* =========================================================================
 * Executor internals.
 * ========================================================================= */

/* Account `steps` confirmed canonical steps for one axis (signed, already
 * multiplied by the applied direction).  The accumulator was reserved at submit,
 * so confirmation only advances the counter. */
static void axis_exec_account(AxisId axis, int64_t steps) {
    portENTER_CRITICAL(&motors_state_lock);
    if (axis == AXIS_RA) {
        motors_state.ra_steps += steps;
    } else {
        motors_state.dec_steps += steps;
    }
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Step period in RMT ticks for |velocity|, in double to avoid the uint32_t
 * overflow a very low velocity would hit. */
static double axis_exec_period_ticks(double deg_per_pulse, float vel) {
    return (deg_per_pulse / (double)fabsf(vel)) * (double)RMT_RESOLUTION_HZ;
}

/* Steps in one batch, bounded by the horizon and the hard ceiling.  The horizon
 * and ceiling are parameters so each motion type supplies its own temporal
 * budget: MoveAxis/tracking use AXIS_EXEC_HORIZON_TICKS, a coarse slew uses
 * RMT_BATCH_TARGET_TICKS. */
static uint32_t axis_exec_batch_size(double period_ticks, uint32_t horizon_ticks,
                                     uint32_t max_steps) {
    uint32_t count = (period_ticks < (double)horizon_ticks)
                     ? (uint32_t)(horizon_ticks / period_ticks) : 1;
    if (count > max_steps) count = max_steps;
    return count;
}

/* Encode + transmit one batch/pulse for `axis`: a uniform `count`-step batch in
 * the fast regime, a single bare STEP pulse (whose idle is the loop's sleep) in
 * the slow regime.  Returns the number of steps committed, 0 when nothing could
 * be encoded (benign, the displacement stays unsubmitted), or -1 on a hardware
 * fault (RMT transmission failure, latched by the caller). */
static int axis_exec_transmit(AxisId axis, double period_ticks, uint32_t count,
                              rmt_symbol_word_t *buf) {
    uint32_t syms;
    uint32_t steps = count;

    if (period_ticks <= (double)AXIS_EXEC_FAST_MAX_PERIOD_TICKS) {
        syms = motors_rmt_encode_steps(buf, RMT_BUFFER_SYMBOLS,
                                       (uint32_t)period_ticks, count);
        if (syms == 0) {
            return 0;   /* could not encode — leave the displacement unsubmitted */
        }
    } else {
        motors_rmt_encode_pulse(buf);
        syms = 1;
        steps = 1;
    }

    esp_err_t tx_err = (axis == AXIS_RA)
        ? motors_rmt_transmit_no_drain_ra(buf, syms)
        : motors_rmt_transmit_no_drain_dec(buf, syms);
    if (tx_err != ESP_OK) {
        return -1;
    }
    return (int)steps;
}

/* =========================================================================
 * Executor public surface.
 * ========================================================================= */

/* Initialize one axis executor for a fresh motion: adopt the first signed
 * velocity and the motion's emission configuration, reset the accumulator and the
 * double buffer.  `dir` starts unset so the first emission always drives the DIR
 * pin; the accumulator starts at zero — the first pulse is owed only after a real
 * integration interval. */
void axis_exec_init(axis_exec_t *ax, float vel_dps, int64_t now_us,
                    const axis_exec_config_t *cfg) {
    ax->vel_dps = vel_dps;
    ax->phase = 0.0;
    ax->last_us = now_us;
    ax->dir = 0;
    ax->spp = cfg->spp;
    ax->target_steps = cfg->target_steps;
    ax->horizon_ticks = cfg->horizon_ticks;
    ax->batch_max = cfg->batch_max;
    ax->buf[0] = ax->storage[0];
    ax->buf[1] = ax->storage[1];
    ax->batch[0] = 0;
    ax->batch[1] = 0;
    ax->committed_us[0] = 0;
    ax->committed_us[1] = 0;
    ax->at_limit = false;
    ax->at_target = false;
    ax->force_single_pulse = cfg->force_single_pulse;
}

/* Integrate the elapsed interval with the velocity that was in effect during it,
 * then adopt the new velocity for the next interval.  Pure math — no hardware, no
 * emission — so the planner may call it several times (e.g. splitting an interval
 * at a guide deadline) before emitting once. */
void axis_exec_integrate(axis_exec_t *ax, float vel_dps, double deg_per_pulse,
                         int64_t now_us) {
    double dt = (double)(now_us - ax->last_us) / 1000000.0;
    ax->last_us = now_us;
    ax->phase += (double)ax->vel_dps * dt / deg_per_pulse;
    ax->vel_dps = vel_dps;
}

/* Materialize the accumulated whole pulses: confirm the completed oldest batch,
 * emit the owed displacement in the applied direction (a correction that just
 * ended still emits the whole pulse its integral owed), and apply a non-blocking
 * direction change.  During an inversion the executor never commits look-ahead
 * batches in the previous direction.  Returns false on a hardware fault (RMT
 * transmission failure or a stuck unconfirmed batch); the caller latches the
 * fault. */
bool axis_exec_step(axis_exec_t *ax, AxisId axis, double deg_per_pulse) {
    int dir = ax->dir;
    int target_dir = (ax->vel_dps > 0.0f) ? 1 : (ax->vel_dps < 0.0f) ? -1 : 0;

    /* Account the completed oldest transmission (slot 0), then check the
     * stuck-transmission timeout on whatever remains pending — never faulting a
     * transmission whose completion was just consumed. */
    if (ax->batch[0] != 0) {
        bool done = (axis == AXIS_RA) ? motors_rmt_try_wait_ra() : motors_rmt_try_wait_dec();
        if (done) {
            axis_exec_account(axis, (int64_t)dir * (int64_t)ax->batch[0] * (int64_t)ax->spp);
            ax->batch[0] = 0;
        }
    }
    if (ax->batch[0] != 0
        && esp_timer_get_time() - ax->committed_us[0] > MOTION_DRAIN_TIMEOUT_US) {
        return false;
    }

    /* Promote slot 1 → slot 0 (metadata, buffer pointer and commit instant) so
     * the freed buffer is reused only after its transmission has confirmed. */
    if (ax->batch[0] == 0 && ax->batch[1] != 0) {
        ax->batch[0] = ax->batch[1];
        ax->batch[1] = 0;
        rmt_symbol_word_t *t = ax->buf[0];
        ax->buf[0] = ax->buf[1];
        ax->buf[1] = t;
        ax->committed_us[0] = ax->committed_us[1];
    }

    /* Set the initial direction so the first emission drives the DIR pin and the
     * accumulator is decremented with the right sign. */
    if (dir == 0 && target_dir != 0) {
        dir = target_dir;
        ax->dir = dir;
        if (axis == AXIS_RA) {
            motors_hw_set_direction_ra(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                               : MOTOR_DIRECTION_NEGATIVE);
        } else {
            motors_hw_set_direction_dec(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                                : MOTOR_DIRECTION_NEGATIVE);
        }
    }

    /* Emit the owed displacement into the free newest slot.  The emission is
     * driven by the accumulated phase in the APPLIED direction, not by the new
     * velocity's direction, so an axis that just stopped (zero or reversed
     * velocity) still emits the whole pulse its last interval owed. */
    if (ax->batch[1] == 0) {
        double period_ticks = axis_exec_period_ticks(deg_per_pulse, ax->vel_dps);
        uint32_t count = ax->force_single_pulse
                             ? 1
                             : axis_exec_batch_size(period_ticks, ax->horizon_ticks,
                                                    ax->batch_max);

        bool inverting = (dir != 0 && target_dir != 0 && target_dir != dir);

        bool emit = false;
        if (count == 1 || inverting) {
            /* Single-pulse, or a pending inversion: emit only the single owed pulse,
             * never a full look-ahead batch in the previous direction. */
            count = 1;
            if (ax->batch[0] == 0) {
                int64_t owed = (int64_t)ax->phase;
                emit = (owed * dir > 0);
                if (!emit && target_dir == 0 && owed != 0) {
                    /* Velocity zero but a whole pulse is owed in the direction
                     * opposite to the applied DIR (a short reversal that ended at
                     * zero velocity, or DIR not yet set): flip DIR — nothing is
                     * committed here — and materialize the accrued pulse. */
                    dir = (owed > 0) ? 1 : -1;
                    ax->dir = dir;
                    if (axis == AXIS_RA) {
                        motors_hw_set_direction_ra(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                                           : MOTOR_DIRECTION_NEGATIVE);
                    } else {
                        motors_hw_set_direction_dec(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                                            : MOTOR_DIRECTION_NEGATIVE);
                    }
                    emit = true;
                }
            }
        } else {
            /* Batched, no inversion: schedule ahead, bounded to two batches of
             * look-ahead debt. */
            double lookahead = 2.0 * (double)count;
            emit = (ax->phase * (double)dir > -lookahead);
        }

        if (emit) {
            /* Clamp to the limit headroom and then to the finite destination, both
             * accounting for committed-but-unconfirmed pulses (the projected
             * position in canonical steps). */
            int64_t committed = (int64_t)(ax->batch[0] + ax->batch[1]);
            int64_t projected = ((axis == AXIS_RA) ? motors_state.ra_steps : motors_state.dec_steps)
                                + (int64_t)dir * committed * (int64_t)ax->spp;
            count = (axis == AXIS_RA) ? motors_clamp_ra_batch(projected, dir, count, ax->spp)
                                      : motors_clamp_dec_batch(projected, dir, count, ax->spp);
            bool limit_stopped = (count == 0);

            /* Finite destination: never emit a pulse past the target.  The
             * distance is measured in the applied direction, so a negative slew
             * still yields a positive remaining-pulse count. */
            if (count > 0 && ax->target_steps != INT64_MAX) {
                int64_t remaining_dir = (ax->target_steps - projected) * dir;
                if (remaining_dir <= 0) {
                    count = 0;
                    ax->at_target = true;
                } else {
                    uint32_t remaining_pulses = (uint32_t)(remaining_dir / (int64_t)ax->spp);
                    if (count > remaining_pulses) {
                        count = remaining_pulses;
                    }
                    ax->at_target = (count == 0);
                }
            }

            if (count == 0) {
                /* At the limit or the destination: drop the pending whole-pulse
                 * displacement but keep the fractional remainder, so a reversal or
                 * the fine residual resumes without unbounded phase accumulation. */
                double phase = ax->phase;
                if (phase * (double)dir > 0.0) {
                    ax->phase -= (double)(int64_t)phase;
                }
                if (limit_stopped) {
                    ax->at_limit = true;
                }
            } else {
                ax->at_limit = false;
                int steps = axis_exec_transmit(axis, period_ticks, count, ax->buf[1]);
                if (steps < 0) {
                    return false;
                }
                if (steps > 0) {
                    ax->phase -= (double)((int64_t)steps * dir);
                    ax->batch[1] = (uint32_t)steps;
                    /* Commit instant is captured after the transmission was accepted,
                     * so a stuck-transmission timeout measures from the moment the
                     * batch was actually handed to the RMT channel. */
                    ax->committed_us[1] = esp_timer_get_time();
                }
            }
        } else if (target_dir == 0) {
            /* Idle and nothing owed: not stuck at a limit. */
            ax->at_limit = false;
        }
    }

    /* Direction change is non-blocking: stop scheduling on this axis, keep
     * consuming its confirmations, and flip DIR only once it has no committed
     * transmission — the other axis keeps its own pipeline undisturbed. */
    if (target_dir != 0 && dir != target_dir) {
        if (ax->batch[0] != 0 || ax->batch[1] != 0) {
            return true;
        }
        dir = target_dir;
        ax->dir = dir;
        if (axis == AXIS_RA) {
            motors_hw_set_direction_ra(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                               : MOTOR_DIRECTION_NEGATIVE);
        } else {
            motors_hw_set_direction_dec(dir > 0 ? MOTOR_DIRECTION_POSITIVE
                                                : MOTOR_DIRECTION_NEGATIVE);
        }
    }

    return true;
}

/* Reconfigure an idle axis for the fine-resolution residual of a coarse slew: the
 * exact signed canonical residual becomes the owed whole steps.  `spp` drops to 1
 * so each emitted pulse advances one canonical step; direction, buffers and the
 * finite destination are preserved.  The velocity is zeroed so the residual loop's
 * first integration never re-applies the previous coarse velocity at the new fine
 * resolution.  Call only when the axis has no committed transmission and the
 * drivers have switched back to the canonical resolution. */
void axis_exec_switch_to_fine(axis_exec_t *ax, int64_t residual_steps) {
    ax->spp = 1;
    ax->phase = (double)residual_steps;
    ax->vel_dps = 0.0f;
}

/* Time to the next whole pulse boundary for one axis, in µs, bounded by
 * AXIS_EXEC_MAX_SLEEP_US.  The remaining fraction is measured in the velocity's
 * direction, so a reversal where the accumulator still carries the old sign
 * yields a positive wait until it crosses zero. */
int64_t axis_exec_next_step_us(const axis_exec_t *ax, double deg_per_pulse) {
    float vel = ax->vel_dps;
    if (vel == 0.0f) {
        /* Idle velocity: if a whole pulse is still owed or a transmission is still
         * committed-but-unconfirmed, wake immediately so the executor can
         * materialize/confirm it; otherwise sleep the full ceiling. */
        if (fabs(ax->phase) >= 1.0 || ax->batch[0] != 0 || ax->batch[1] != 0) {
            return 0;
        }
        return AXIS_EXEC_MAX_SLEEP_US;
    }
    double phase = ax->phase;
    double remaining = (vel > 0.0f) ? (1.0 - phase) : (1.0 + phase);
    if (remaining <= 0.0) {
        return 0;   /* a whole pulse is already owed */
    }
    double us = remaining * deg_per_pulse / (double)fabsf(vel) * 1e6;
    if (!isfinite(us) || us <= 0.0) {
        return AXIS_EXEC_MAX_SLEEP_US;
    }
    if (us > (double)AXIS_EXEC_MAX_SLEEP_US) {
        us = (double)AXIS_EXEC_MAX_SLEEP_US;
    }
    return (int64_t)us;
}

/* Reconcile the committed batches of one axis after its loop ends.  Returns false
 * when a batch could not be confirmed within the deadline (the position may be
 * off by the unconfirmed batch). */
bool axis_exec_drain(axis_exec_t *ax, AxisId axis, int64_t deadline_us) {
    int64_t *steps = (axis == AXIS_RA) ? &motors_state.ra_steps : &motors_state.dec_steps;
    bool (*try_wait)(void) = (axis == AXIS_RA) ? motors_rmt_try_wait_ra : motors_rmt_try_wait_dec;
    return motors_drain_axis_batches(ax->batch, 0, 1, ax->dir, ax->spp, steps, try_wait, deadline_us);
}

/* True when the axis has no pending whole pulse and no committed transmission —
 * the materialization of a just-expired correction is complete.  A pending whole
 * pulse is detected by the accumulator magnitude alone (both signs of phase),
 * never by its sign relative to the applied DIR, so a short reversal ending at
 * zero velocity still reports the pending pulse.  A sub-pulse fractional
 * remainder does not prevent finalization. */
bool axis_exec_idle(const axis_exec_t *ax) {
    return (fabs(ax->phase) < 1.0)
        && ax->batch[0] == 0 && ax->batch[1] == 0;
}
