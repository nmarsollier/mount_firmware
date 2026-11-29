/* Motors - motors_motion_task.c
 *
 * The motion task consumes MotionCommands from the queue and drives axis
 * positions via RMT+DMA step pulses.  It is the sole writer of motors_state
 * position fields during slews and tracking.
 *
 * The per-axis executors (motors_axis_exec.c) materialize pulses; the three
 * loops here are planners:
 *   slewing_loop_rmt   — distance-bounded, ramped accel/decel to a destination
 *   tracking_loop_rmt  — open-ended tracking + PulseGuide velocity offsets
 *   move_axis_loop_rmt — continuous signed-setpoint motion
 */

#include "motors_internal.h"

#include "motion/slew_ramp.h"

#include <math.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "MOTORS_MOTION_TASK";

/* Test hooks — weak no-ops overridden by the host harness to pause the executor
 * at a precise point so a STOP/fault can land deterministically in that window. */
void __attribute__((weak)) motors_test_hook_after_process_command(void) {}
void __attribute__((weak)) motors_test_hook_before_move_axis_saved_tracking_publish(void) {}
void __attribute__((weak)) motors_test_hook_before_idle_publish(void) {}
void __attribute__((weak)) motors_test_hook_drain_wait(void) {}
void __attribute__((weak)) motors_test_hook_loop_top(void) {}
void __attribute__((weak)) motors_test_hook_after_motion_loop(void) {}

/* =========================================================================
 * Definitions and state
 * ========================================================================= */

#define MOTION_TASK_STACK_WORDS 6144  /* 24 KB — room for 2×256-symbol ping-pong buffers */
#define MOTION_TASK_PRIORITY    23  /* near real-time */

/* Target batch duration in RMT ticks (≈160 ms at 2 MHz): shorter batches give
 * finer ramp granularity at higher CPU cost. */
#define RMT_BATCH_TARGET_TICKS  320000U

/* Batch step ceiling: also bounds the uncounted error of an aborted motion
 * (STOP during a slew is rare and the error stays bounded by one batch). */
#define RMT_BATCH_MAX_STEPS  100U

/* Idle confirmation must outlast the drain deadline plus loop-exit teardown and
 * the idle re-publish latency. */
#define MOTION_IDLE_TIMEOUT_US  1000000

/* Idle queue poll period: keeps a STOP that lands while idle from sleeping past
 * the rest confirmation. */
#define MOTION_IDLE_QUEUE_POLL_MS 100

TaskHandle_t motors_motion_task_handle = NULL;

/* Stop epoch — bumped on every stop (atomically with admission) so commands
 * enqueued before the stop are discarded by the motion task. */
volatile uint32_t motors_stop_generation = 0;

/* True while the motion task is blocked on the command queue, false while it
 * runs a motion loop. */
static volatile bool s_motion_idle = true;

/* Rest confirmation published by the motion task under motors_state_lock:
 *   s_idle_generation          — generation at which the executor is now at
 *                                rest (re-published every barrier).  Monotonic.
 *   s_idle_aborted_generation  — generation the drain result below belongs to,
 *                                published only when a motion actually ends. */
static volatile uint32_t s_idle_generation = 0;
static volatile bool s_idle_aborted = false;
static volatile uint32_t s_idle_aborted_generation = 0;

/* Explicit manual-session completion, published by the executor (single writer).
 * The finalization waits on s_finished_manual_session >= session, so an
 * unrelated idle barrier or setpoint-version preemption can never confirm it. */
static volatile uint32_t s_finished_manual_session = 0;
static volatile bool s_finished_manual_aborted = false;

/* Active command state.  `active` and `graceful` are written by
 * motors_motion_stop() from any task; every other field is single-writer
 * (motion task only). */
static struct {
    volatile bool active;      /* false → abort at next iteration (any task) */
    bool aborted;              /* true → loop exited via fault/preempt, not completion */
    volatile bool graceful;    /* true → STOP requested; drain in-flight batches (any task) */
    bool completed;            /* true → READY must be published at the idle barrier */
    bool ran;                  /* true → a motion actually ran this iteration */
    /* Drain identity, frozen at the end of motion_loop (not at the barrier), so
     * a later preemption or STOP cannot re-tag the published result. */
    uint32_t drain_generation;
    bool drain_graceful;
    bool drain_aborted;
    /* True when the current MoveAxis motion was preempted by a newer setpoint
     * in the same session: drains the committed batches without finalising the
     * session (single-writer, motion task). */
    bool preempted;
    volatile MotionCommandType active_cmd_type;  /* volatile: read by the manual-drain wait */
    int64_t ra_target;         /* steps */
    int64_t dec_target;        /* steps */
    int64_t ra_start;          /* steps — captured at motion start (for ramps) */
    int64_t dec_start;         /* steps */
    TrackingMode resume_tracking;   /* restore after the current slew (SLEW only) */
    uint32_t move_axis_version;     /* setpoint version captured at motion start */
    uint32_t move_axis_session;     /* manual-session identity of the active move */

    /* PulseGuide state (single-writer, motion task). */
    int64_t ra_guide_deadline_us;
    int64_t dec_guide_deadline_us;
    float ra_guide_offset_dps;
    float dec_guide_offset_dps;

    /* Per-axis motion executor state (single-writer, motion task).  The signed
     * applied velocity and fractional accumulator live here — not in motors_state
     * — because motors_state.ra_speed/dec_speed are magnitudes reported to the
     * protocol, while the executor needs the signed setpoint. */
    axis_exec_t exec[2];
} s_motion;

/* =========================================================================
 * Common helpers
 * ========================================================================= */

/* Clear any in-flight guide pulse so a stale deadline/offset cannot "resume"
 * the pulse after a stop or a hardware fault. */
static void clear_guide_state(void) {
    s_motion.ra_guide_deadline_us = 0;
    s_motion.ra_guide_offset_dps = 0.0f;
    s_motion.dec_guide_deadline_us = 0;
    s_motion.dec_guide_offset_dps = 0.0f;
}

/* RMT emission failure — an unrecoverable hardware fault (survives power
 * recovery), not a user STOP or a limit. */
static void abort_rmt_hardware_fault(void) {
    s_motion.active = false;
    s_motion.aborted = true;
    clear_guide_state();
    motors_enter_hardware_fault();
}

/* Mark the motion finished.  READY is published at the idle barrier, not here,
 * so a reader never observes READY while the task is still leaving its loop. */
static void finish_motion(void) {
    s_motion.active = false;
    s_motion.completed = true;
}

/* Returns false when the current motion should end. */
static bool check_motion_conditions(void) {
    if (motors_status_is_error(motors_state.status)) {
        motors_enter_error_state();
        s_motion.active = false;
        s_motion.aborted = true;
        return false;
    }

    int64_t ra_diff = s_motion.ra_target - motors_state.ra_steps;
    if (ra_diff < 0) ra_diff = -ra_diff;
    int64_t dec_diff = s_motion.dec_target - motors_state.dec_steps;
    if (dec_diff < 0) dec_diff = -dec_diff;

    bool ra_has_target = (ra_diff > 0);
    bool dec_has_target = (dec_diff > 0);

    /* Slew/move-axis completion: both axes at target.  Use active_cmd_type (not
     * status), which the resume-after-slew pattern may already have changed. */
    if ((s_motion.active_cmd_type == MOTION_CMD_SLEW ||
         s_motion.active_cmd_type == MOTION_CMD_MOVE_AXIS) &&
        !ra_has_target && !dec_has_target) {
        s_motion.completed = true;
        s_motion.active = false;

        return false;
    }

    /* External tracking stop. */
    if (motors_state.tracking == TRACKING_NONE &&
        motors_state.status == MOTORS_STATUS_TRACKING) {
        s_motion.completed = true;
        s_motion.active = false;

        return false;
    }

    return true;
}

/* =========================================================================
 * Stop the active motion loop (from outside the motion task)
 * ========================================================================= */

void motors_motion_stop(void) {
    /* The stop generation is advanced separately by motors_stop_begin() so that
     * admission-close and generation-bump are one atomic step.  The flags are
     * written under the admission lock — the same mechanism the motion task uses
     * to read them at motion start. */
    portENTER_CRITICAL(&motors_admission_lock);
    motors_motion_mark_stopped_locked();
    portEXIT_CRITICAL(&motors_admission_lock);

    clear_guide_state();

    if (motors_motion_task_handle) {
        /* eIncrement: the tracking loop sleeps in ulTaskNotifyTake(pdTRUE, …),
         * which only wakes early on a non-zero notification count. */
        xTaskNotifyGive(motors_motion_task_handle);
    }
}

/* Mark the running motion as gracefully stopped, called with the admission lock
 * held, so the generation bump and the graceful flag are one coherent critical
 * section. */
void motors_motion_mark_stopped_locked(void) {
    s_motion.active = false;
    s_motion.graceful = true;
}

/* =========================================================================
 * Command processing
 * ========================================================================= */

/* Clamp an absolute step target to the configured RA/DEC limits. */
static int64_t clamp_ra_steps(int64_t steps) {
    int64_t lo = motors_deg_to_steps(motors_state.limits.ra_min);
    int64_t hi = motors_deg_to_steps(motors_state.limits.ra_max);
    if (steps < lo) return lo;
    if (steps > hi) return hi;
    return steps;
}

static int64_t clamp_dec_steps(int64_t steps) {
    int64_t lo = motors_deg_to_steps(motors_state.limits.dec_min);
    int64_t hi = motors_deg_to_steps(motors_state.limits.dec_max);
    if (steps < lo) return lo;
    if (steps > hi) return hi;
    return steps;
}

/* Extend or replace a PulseGuide deadline for one axis: same direction extends,
 * opposite direction replaces. */
static void update_guide(
        int64_t *deadline_us,
        float *offset_dps,
        const MotionCommand *cmd)
{
    int64_t new_deadline = esp_timer_get_time()
                         + (int64_t)cmd->guide_duration_ms * 1000;

    if (*deadline_us && *offset_dps == cmd->guide_offset_dps) {
        if (new_deadline > *deadline_us)
            *deadline_us = new_deadline;
        return;
    }

    *deadline_us = new_deadline;
    *offset_dps = cmd->guide_offset_dps;
}

/* Enter tracking for `mode`: set the base rate and the open-ended RA target so
 * the loop runs until an external stop.  Shared by the TRACK command and the
 * inline tracking resume after a slew. */
static void begin_tracking(TrackingMode mode) {
    float ra_speed = motors_get_tracking_speed(mode);

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_speed = ra_speed;
    motors_state.dec_speed = 0.0f;
    motors_state.status = MOTORS_STATUS_TRACKING;
    motors_state.tracking = mode;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Open-ended: target the axis limit so the loop never completes on its own. */
    s_motion.ra_target = (ra_speed >= 0.0f)
        ? motors_deg_to_steps(motors_state.limits.ra_max)
        : motors_deg_to_steps(motors_state.limits.ra_min);
    s_motion.dec_target = motors_state.dec_steps;
    s_motion.ra_start = motors_state.ra_steps;
    s_motion.dec_start = motors_state.dec_steps;
    s_motion.active_cmd_type = MOTION_CMD_TRACK;
    s_motion.active = true;
    /* The per-axis executors are initialized at the top of tracking_loop_rmt(),
     * never here: begin_tracking can run inline while a tracking loop is active
     * (a tracking-mode change), and re-initializing would discard its phase. */
}

static void begin_slew(const MotionCommand *cmd) {
    portENTER_CRITICAL(&motors_state_lock);
    /* Capture the tracking mode to restore after the slew: the tracking loop
     * just ended, so the mode read here is the live one. */
    s_motion.resume_tracking = (motors_state.status == MOTORS_STATUS_TRACKING
                                && motors_state.tracking != TRACKING_NONE)
                                   ? motors_state.tracking : TRACKING_NONE;
    motors_state.ra_speed = cmd->ra_speed;
    motors_state.dec_speed = cmd->dec_speed;
    motors_state.status = MOTORS_STATUS_SLEWING;
    motors_state.tracking = TRACKING_NONE;
    motors_state.guiding = false;   /* a slew cancels any in-flight guide */
    portEXIT_CRITICAL(&motors_state_lock);

    clear_guide_state();

    if (cmd->relative) {
        s_motion.ra_target = motors_state.ra_steps
                             + motors_deg_to_steps(cmd->ra_delta_deg);
        s_motion.dec_target = motors_state.dec_steps
                              + motors_deg_to_steps(cmd->dec_delta_deg);
    } else {
        s_motion.ra_target = motors_deg_to_steps(cmd->ra_target_deg);
        s_motion.dec_target = motors_deg_to_steps(cmd->dec_target_deg);
    }
    /* Re-clamp at execution: the relative destination is computed from the live
     * position, which may have advanced since the request was validated. */
    s_motion.ra_target = clamp_ra_steps(s_motion.ra_target);
    s_motion.dec_target = clamp_dec_steps(s_motion.dec_target);
    s_motion.ra_start = motors_state.ra_steps;
    s_motion.dec_start = motors_state.dec_steps;
    s_motion.active = true;
}

static void begin_move_axis(const MotionCommand *cmd) {
    /* MoveAxis is a setpoint: read the newest published rate (guarded by the
     * admission lock), not the possibly-stale queued value. */
    float ra_sp, dec_sp;

    /* Discard a MoveAxis whose manual session no longer matches the active one
     * (finalised or replaced).  A discarded MoveAxis marks its session finished. */
    bool session_active;
    uint32_t cur_session;
    portENTER_CRITICAL(&motors_admission_lock);
    session_active = motors_manual_move;
    cur_session = motors_manual_session;
    portEXIT_CRITICAL(&motors_admission_lock);
    if (!session_active || cmd->session != cur_session) {
        portENTER_CRITICAL(&motors_state_lock);
        if (cmd->session > s_finished_manual_session) {
            s_finished_manual_session = cmd->session;
            s_finished_manual_aborted = false;
        }
        if (!session_active
            && motors_state.status == MOTORS_STATUS_SLEWING) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        return;
    }

    portENTER_CRITICAL(&motors_admission_lock);
    ra_sp = motors_move_axis_ra_dps;
    dec_sp = motors_move_axis_dec_dps;
    portEXIT_CRITICAL(&motors_admission_lock);

    /* Capture the tracking mode to restore when the manual session ends — the
     * tracking loop just ended, so the mode read here is the live one. */
    TrackingMode saved = TRACKING_NONE;
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status == MOTORS_STATUS_TRACKING
        && motors_state.tracking != TRACKING_NONE) {
        saved = motors_state.tracking;
    }
    motors_state.ra_speed = fabsf(ra_sp);
    motors_state.dec_speed = fabsf(dec_sp);
    motors_state.status = MOTORS_STATUS_SLEWING;
    motors_state.tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Initialise the per-axis executors for continuous fine motion: `dir` starts
     * unset (0) so the first emission always drives the DIR pin; the accumulator
     * starts at zero — the first pulse is owed only after a real integration
     * interval. */
    int64_t now = esp_timer_get_time();
    const axis_exec_config_t exec_cfg = {
        .force_single_pulse = false,
        .spp = 1,
        .target_steps = INT64_MAX,
        .horizon_ticks = AXIS_EXEC_HORIZON_TICKS,
        .batch_max = AXIS_EXEC_BATCH_MAX,
    };
    axis_exec_init(&s_motion.exec[0], ra_sp, now, &exec_cfg);
    axis_exec_init(&s_motion.exec[1], dec_sp, now, &exec_cfg);

    s_motion.move_axis_session = cmd->session;
    s_motion.active = true;

    motors_test_hook_before_move_axis_saved_tracking_publish();

    /* Record the saved tracking only when transitioning from tracking AND the
     * session is still the one being processed.  The check and the publication
     * are one admission-lock critical section. */
    if (saved != TRACKING_NONE) {
        portENTER_CRITICAL(&motors_admission_lock);
        if (motors_manual_move
            && motors_manual_session == cmd->session) {
            motors_saved_tracking = saved;
        }
        portEXIT_CRITICAL(&motors_admission_lock);
    }
}

static void begin_pulse_guide(const MotionCommand *cmd) {
    if (cmd->guide_axis == 0) {
        update_guide(&s_motion.ra_guide_deadline_us,
                     &s_motion.ra_guide_offset_dps, cmd);
    } else {
        update_guide(&s_motion.dec_guide_deadline_us,
                     &s_motion.dec_guide_offset_dps, cmd);
    }

    motors_state.guiding = true;
    motors_state.guide_truncated = false;   /* a fresh guide clears the truncation latch */
    /* Set active so a standalone guide pulse (READY, no tracking) runs its
     * motion loop; during tracking this is a no-op. */
    s_motion.active = true;
    /* The executors are initialized at the top of tracking_loop_rmt() for a fresh
     * start; a guide accepted inline while tracking must not re-initialize them. */
}

static void process_command(MotionCommand cmd) {
    /* Reject a command that was queued while the motors were (or are) in ERROR. */
    if (motors_status_is_error(motors_state.status)) {
        return;
    }

    /* Discard a command invalidated by a STOP that landed after it was enqueued.
     * Read the generation under the admission lock — the same mechanism the STOP
     * uses to bump it. */
    if (cmd.generation != motors_stop_generation_get()) {
        return;
    }

    s_motion.active_cmd_type = cmd.type;
    s_motion.resume_tracking = TRACKING_NONE;

    switch (cmd.type) {
        case MOTION_CMD_SLEW:
            begin_slew(&cmd);
            break;
        case MOTION_CMD_TRACK:
            begin_tracking(cmd.tracking_mode);
            break;
        case MOTION_CMD_MOVE_AXIS:
            begin_move_axis(&cmd);
            break;
        case MOTION_CMD_PULSE_GUIDE:
            begin_pulse_guide(&cmd);
            break;
    }
}

/* =========================================================================
 * Slew — distance-bounded planner for the per-axis executor
 * ========================================================================= */

/* Ramp velocity in deg/s from the executor's step/centidegree state. */
static float slew_velocity_dps(float speed_dps, int64_t travelled_steps,
                               int64_t distance_steps, int distance_cds) {
    float distance_deg = (float) distance_cds / 100.0f;
    float travelled_deg = (distance_steps > 0)
        ? (float) travelled_steps * distance_deg / (float) distance_steps
        : 0.0f;
    return slew_ramp_velocity(&mount_profile.slew, distance_deg, travelled_deg, speed_dps);
}

/* Outcome of the fine-residual phase: separates a normal arrival from a limit
 * truncation (both end the slew) and from a STOP/fault (which do not). */
typedef enum {
    SLEW_RESIDUAL_REACHED,   /* both counters reached their destinations */
    SLEW_RESIDUAL_LIMIT,     /* a limit stopped an axis short of its destination */
    SLEW_RESIDUAL_STOPPED,   /* STOP cancelled the residual */
    SLEW_RESIDUAL_FAULTED,   /* a hardware fault interrupted the residual */
} SlewResidualResult;

/* Emit the fine-resolution residual of a coarse slew through the executor: switch
 * both drivers back to the canonical resolution, hand each idle axis its exact
 * signed canonical residual (already computed by the caller from the confirmed
 * counter), and materialize it one canonical step per pulse at velocity zero.
 * The result distinguishes a normal arrival from a limit truncation. */
static SlewResidualResult slew_apply_fine_residual(int64_t ra_residual,
                                                   int64_t dec_residual) {
    if (ra_residual == 0 && dec_residual == 0) {
        return SLEW_RESIDUAL_REACHED;
    }

    if (!motors_microsteps_prepare(MOTION_CMD_TRACK, 0, 0)) {
        return SLEW_RESIDUAL_FAULTED;
    }

    axis_exec_switch_to_fine(&s_motion.exec[0], ra_residual);
    axis_exec_switch_to_fine(&s_motion.exec[1], dec_residual);

    const double deg_per_step = motors_get_deg_per_microstep();
    while (s_motion.active) {
        int64_t now = esp_timer_get_time();
        for (int axis = 0; axis < 2; axis++) {
            if (!s_motion.active) break;
            axis_exec_t *ax = &s_motion.exec[axis];
            AxisId id = (axis == 0) ? AXIS_RA : AXIS_DEC;
            axis_exec_integrate(ax, 0.0f, deg_per_step, now);
            if (!axis_exec_step(ax, id, deg_per_step)) {
                abort_rmt_hardware_fault();
                return SLEW_RESIDUAL_FAULTED;
            }
        }
        if (!s_motion.active) break;
        if (axis_exec_idle(&s_motion.exec[0]) && axis_exec_idle(&s_motion.exec[1])) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    if (!s_motion.active) {
        return SLEW_RESIDUAL_STOPPED;
    }

    /* Both axes are idle: verify the confirmed counters reached the requested
     * destinations.  A limit can stop an axis short of its target (the residual
     * is then blocked by the limit clamp); the counters stay exact at the limit,
     * but the destination is not reached. */
    bool reached = (motors_state.ra_steps == s_motion.ra_target)
                && (motors_state.dec_steps == s_motion.dec_target);
    return reached ? SLEW_RESIDUAL_REACHED : SLEW_RESIDUAL_LIMIT;
}

/* Distance-bounded slew planner.  Each axis advances independently toward its
 * finite destination; the common per-axis executor generates, transmits and
 * accounts the coarse pulses while this loop owns the ramp velocity and the
 * completion/termination decision. */
static void slewing_loop_rmt(void) {
    int64_t ra_dist = s_motion.ra_target - s_motion.ra_start;
    int64_t dec_dist = s_motion.dec_target - s_motion.dec_start;
    if (ra_dist < 0) ra_dist = -ra_dist;
    if (dec_dist < 0) dec_dist = -dec_dist;

    /* One emitted pulse advances `spp` canonical steps at the active (slew)
     * resolution; the residual is reconciled at fine resolution on completion. */
    uint32_t spp = motors_steps_per_pulse();
    double deg_per_pulse = motors_get_deg_per_microstep() * (double) spp;

    int ra_sign = (s_motion.ra_target > s_motion.ra_start) ? 1 : -1;
    int dec_sign = (s_motion.dec_target > s_motion.dec_start) ? 1 : -1;

    int64_t ra_pulses = ra_dist / (int64_t) spp;
    int64_t dec_pulses = dec_dist / (int64_t) spp;
    int distance_ra_cds = (int)(motors_steps_to_deg(ra_dist) * 100.0f);
    int distance_dec_cds = (int)(motors_steps_to_deg(dec_dist) * 100.0f);

    const axis_exec_config_t ra_cfg = {
        .force_single_pulse = false,
        .spp = spp,
        .target_steps = s_motion.ra_target,
        .horizon_ticks = RMT_BATCH_TARGET_TICKS,
        .batch_max = RMT_BATCH_MAX_STEPS,
    };
    const axis_exec_config_t dec_cfg = {
        .force_single_pulse = false,
        .spp = spp,
        .target_steps = s_motion.dec_target,
        .horizon_ticks = RMT_BATCH_TARGET_TICKS,
        .batch_max = RMT_BATCH_MAX_STEPS,
    };

    int64_t now = esp_timer_get_time();
    axis_exec_init(&s_motion.exec[0],
                   (float) ra_sign * slew_velocity_dps(motors_state.ra_speed, 0,
                                                       ra_pulses, distance_ra_cds),
                   now, &ra_cfg);
    axis_exec_init(&s_motion.exec[1],
                   (float) dec_sign * slew_velocity_dps(motors_state.dec_speed, 0,
                                                        dec_pulses, distance_dec_cds),
                   now, &dec_cfg);

    /* Drain any stale completion from a prior aborted motion. */
    while (motors_rmt_try_wait_ra()) { }
    while (motors_rmt_try_wait_dec()) { }

    const int64_t fine_margin_us = 2000;

    while (s_motion.active) {
        motors_test_hook_loop_top();
        now = esp_timer_get_time();

        /* Step each axis independently.  The ramp velocity is recomputed every
         * iteration (at most one pulse period apart); the executor clamps to the
         * limit and the finite destination.  A fault observed on one axis must not
         * start a new transmission on the other in the same iteration. */
        for (int axis = 0; axis < 2; axis++) {
            if (!s_motion.active) break;

            axis_exec_t *ax = &s_motion.exec[axis];
            AxisId id = (axis == 0) ? AXIS_RA : AXIS_DEC;
            bool is_ra = (axis == 0);
            int sign = is_ra ? ra_sign : dec_sign;
            int64_t start = is_ra ? s_motion.ra_start : s_motion.dec_start;
            int64_t steps = is_ra ? motors_state.ra_steps : motors_state.dec_steps;
            int64_t pulses = is_ra ? ra_pulses : dec_pulses;
            int cds = is_ra ? distance_ra_cds : distance_dec_cds;
            float speed = is_ra ? motors_state.ra_speed : motors_state.dec_speed;

            /* Travelled coarse pulses: the confirmed advance plus the committed
             * (still in-flight) pulses, both in the applied direction. */
            int64_t committed = (int64_t)(ax->batch[0] + ax->batch[1]);
            int64_t travelled = sign * (steps - start) / (int64_t) spp + committed;

            float vel = ax->at_target
                ? 0.0f
                : (float) sign * slew_velocity_dps(speed, travelled, pulses, cds);

            axis_exec_integrate(ax, vel, deg_per_pulse, now);
            if (!axis_exec_step(ax, id, deg_per_pulse)) {
                abort_rmt_hardware_fault();
                break;
            }
        }

        if (!s_motion.active) break;

        if (!check_motion_conditions()) break;

        /* Completion: both axes are idle and can make no further coarse progress.
         * An axis is done when it is within one coarse pulse of its destination
         * (or exactly on it) — the residual below reconciles the rest — or when a
         * limit has stopped it.  This is decided from the confirmed canonical
         * counters and the limit flag, never from a transmission attempt. */
        if (axis_exec_idle(&s_motion.exec[0]) && axis_exec_idle(&s_motion.exec[1])) {
            int64_t ra_remaining = s_motion.ra_target - motors_state.ra_steps;
            int64_t dec_remaining = s_motion.dec_target - motors_state.dec_steps;
            bool ra_done = (ra_sign * ra_remaining < (int64_t) spp)
                           || s_motion.exec[0].at_limit;
            bool dec_done = (dec_sign * dec_remaining < (int64_t) spp)
                            || s_motion.exec[1].at_limit;
            if (ra_done && dec_done) {
                SlewResidualResult rr = slew_apply_fine_residual(ra_remaining,
                                                                 dec_remaining);
                /* A normal arrival and a limit truncation both end the slew — the
                 * mount returns to READY with exact counters (at the destination or
                 * at the limit).  STOP and fault do not finish here; the post-loop
                 * drain reconciles them. */
                if (rr == SLEW_RESIDUAL_REACHED || rr == SLEW_RESIDUAL_LIMIT) {
                    finish_motion();
                }
                break;
            }
        }

        /* Poll while a transmission is in flight so a STOP is observed within a
         * tick; otherwise sleep until the next pulse boundary (interruptible),
         * never busy-looping. */
        if (s_motion.exec[0].batch[0] || s_motion.exec[0].batch[1]
            || s_motion.exec[1].batch[0] || s_motion.exec[1].batch[1]) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        int64_t w_us = axis_exec_next_step_us(&s_motion.exec[0], deg_per_pulse);
        int64_t dec_us = axis_exec_next_step_us(&s_motion.exec[1], deg_per_pulse);
        if (dec_us < w_us) {
            w_us = dec_us;
        }
        if (w_us > fine_margin_us) {
            uint32_t sm = (uint32_t)((w_us - fine_margin_us) / 1000);
            if (sm > 50) sm = 50;
            if (sm < 1) sm = 1;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(sm));
        } else {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
        }
    }

    /* Post-loop: reconcile committed batches (the same contract as MoveAxis). */
    if (s_motion.graceful && !s_motion.aborted) {
        int64_t deadline_us = esp_timer_get_time() + MOTION_DRAIN_TIMEOUT_US;
        bool ra_ok = axis_exec_drain(&s_motion.exec[0], AXIS_RA, deadline_us);
        bool dec_ok = axis_exec_drain(&s_motion.exec[1], AXIS_DEC, deadline_us);
        if (!ra_ok || !dec_ok) {
            s_motion.aborted = true;
        }
    } else if (s_motion.aborted) {
        (void) axis_exec_drain(&s_motion.exec[0], AXIS_RA, 0);
        (void) axis_exec_drain(&s_motion.exec[1], AXIS_DEC, 0);
    }
}

/* =========================================================================
 * Tracking and PulseGuide — planner for the per-axis executor
 * ========================================================================= */

/* A tracking step was submitted but its completion never arrived: the pulse may
 * or may not have been emitted, so the position is untrustworthy until a
 * re-reference. */
static void mark_tracking_position_uncertain(void) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.position_uncertain = true;
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Open-ended tracking and PulseGuide.  The planner computes the signed velocity
 * of each axis — the base tracking rate plus any active guide correction — and
 * the common per-axis executor materializes it.  A guide correction is a signed
 * velocity offset with a deadline; when an iteration spans the deadline the
 * planner splits the interval so a delayed task never prolongs the correction. */
static void tracking_loop_rmt(void) {
    const double deg_per_step = motors_get_deg_per_microstep();
    const int64_t fine_margin_us = 2000;
    int64_t last_check_us = 0;

    /* Fresh start: initialize the per-axis executors with single-pulse emission.
     * RA adopts the base rate when tracking, otherwise both axes are idle until a
     * guide takes effect.  This runs only on a fresh entry (never on an inline
     * TRACK/guide update), so an active executor is never re-initialized. */
    int64_t init_now = esp_timer_get_time();
    float init_ra = (motors_state.status == MOTORS_STATUS_TRACKING)
                        ? motors_state.ra_speed : 0.0f;
    const axis_exec_config_t exec_cfg = {
        .force_single_pulse = true,
        .spp = 1,
        .target_steps = INT64_MAX,
        .horizon_ticks = AXIS_EXEC_HORIZON_TICKS,
        .batch_max = AXIS_EXEC_BATCH_MAX,
    };
    axis_exec_init(&s_motion.exec[0], init_ra, init_now, &exec_cfg);
    axis_exec_init(&s_motion.exec[1], 0.0f, init_now, &exec_cfg);

    /* Drain any stale completion from a prior aborted motion. */
    while (motors_rmt_try_wait_ra()) { }
    while (motors_rmt_try_wait_dec()) { }

    while (s_motion.active) {
        int64_t now_us = esp_timer_get_time();

        /* Capture the deadlines and the base rate in effect over the elapsed
         * interval, before the inline drain can replace them (a just-expired
         * correction or a tracking-mode change): the split below must use the
         * ORIGINAL values, not the replacement. */
        int64_t cap_ra_deadline = s_motion.ra_guide_deadline_us;
        int64_t cap_dec_deadline = s_motion.dec_guide_deadline_us;
        float cap_ra_speed = motors_state.ra_speed;

        /* Inline-drain queued TRACK and PULSE_GUIDE (the task never returns to
         * xQueueReceive while tracking); a MOVE_AXIS or SLEW ends this loop so the
         * main loop dequeues and dispatches it. */
        {
            MotionCommand queued;
            while (xQueuePeek(motion_cmd_queue, &queued, 0) == pdTRUE
                   && (queued.type == MOTION_CMD_PULSE_GUIDE
                       || queued.type == MOTION_CMD_TRACK)) {
                xQueueReceive(motion_cmd_queue, &queued, 0);
                process_command(queued);
            }
        }
        {
            MotionCommand queued;
            if (xQueuePeek(motion_cmd_queue, &queued, 0) == pdTRUE
                && (queued.type == MOTION_CMD_MOVE_AXIS
                    || queued.type == MOTION_CMD_SLEW)) {
                s_motion.active = false;
                break;
            }
        }

        /* Step each axis against the common reference. */
        for (int axis = 0; axis < 2; axis++) {
            if (!s_motion.active) {
                break;
            }

            axis_exec_t *ax = &s_motion.exec[axis];
            AxisId id = (axis == 0) ? AXIS_RA : AXIS_DEC;
            bool is_ra = (axis == 0);

            float base = (is_ra && motors_state.status == MOTORS_STATUS_TRACKING)
                         ? motors_state.ra_speed : 0.0f;
            /* The base rate in effect over the elapsed interval (captured before
             * the inline drain): the split's second leg must integrate at the OLD
             * base, never at a rate that only applies from `now` onward. */
            float old_base = (is_ra && motors_state.status == MOTORS_STATUS_TRACKING)
                             ? cap_ra_speed : 0.0f;
            int64_t deadline = is_ra ? s_motion.ra_guide_deadline_us
                                     : s_motion.dec_guide_deadline_us;
            float offset = is_ra ? s_motion.ra_guide_offset_dps
                                 : s_motion.dec_guide_offset_dps;
            /* The original deadline (captured before the inline drain): a
             * correction that expired during this interval must still be split at
             * that original instant even if it was replaced this iteration. */
            int64_t old_deadline = is_ra ? cap_ra_deadline : cap_dec_deadline;

            bool expired = (deadline != 0 && deadline <= now_us);
            bool splits_interval = (old_deadline != 0 && old_deadline > ax->last_us
                                    && old_deadline <= now_us);

            if (splits_interval) {
                /* Integrate [ax->last_us, old_deadline] with the base+correction
                 * velocity already adopted; adopt the OLD bare base rate from here.
                 * Math only — no transmission is committed at this historical
                 * instant. */
                axis_exec_integrate(ax, old_base, deg_per_step, old_deadline);
            }

            if (expired) {
                if (is_ra) {
                    s_motion.ra_guide_deadline_us = 0;
                    s_motion.ra_guide_offset_dps = 0.0f;
                } else {
                    s_motion.dec_guide_deadline_us = 0;
                    s_motion.dec_guide_offset_dps = 0.0f;
                }
            }

            float vel_next = base + (expired ? 0.0f : offset);
            axis_exec_integrate(ax, vel_next, deg_per_step, now_us);
            if (!axis_exec_step(ax, id, deg_per_step)) {
                mark_tracking_position_uncertain();
                abort_rmt_hardware_fault();
                break;
            }

            /* Tracking-specific limit semantics: an RA limit ends the tracking
             * base (and truncates any in-flight guide); a DEC limit truncates the
             * DEC guide while tracking continues. */
            if (ax->at_limit) {
                if (is_ra) {
                    bool any_guide = (s_motion.ra_guide_deadline_us != 0
                                      || s_motion.dec_guide_deadline_us != 0);
                    clear_guide_state();
                    portENTER_CRITICAL(&motors_state_lock);
                    motors_state.tracking = TRACKING_NONE;
                    motors_state.guiding = false;
                    if (any_guide) {
                        motors_state.guide_truncated = true;
                    }
                    portEXIT_CRITICAL(&motors_state_lock);
                    /* End the tracking base.  READY is published by the idle
                     * barrier only after the post-loop drain has reconciled every
                     * committed transmission on both axes (a DEC guide may still
                     * be in flight). */
                    finish_motion();
                    break;
                } else {
                    motors_state.guide_truncated = true;
                    s_motion.dec_guide_deadline_us = 0;
                    s_motion.dec_guide_offset_dps = 0.0f;
                }
            }
        }

        if (!s_motion.active) {
            break;
        }

        /* Recompute the guiding flag.  A guide remains active while a deadline is
         * set or while its accrued displacement is still being materialized (a
         * pending whole step or a committed-but-unconfirmed transmission).  During
         * tracking, DEC's materialization is guide-specific (its base is zero) but
         * RA's is the tracking base, so RA is excluded; for a standalone guide both
         * axes are guide-specific.  A sub-step fractional remainder does not
         * prevent finalization. */
        bool guiding = (s_motion.ra_guide_deadline_us != 0
                        || s_motion.dec_guide_deadline_us != 0
                        || !axis_exec_idle(&s_motion.exec[1]));
        if (motors_state.status != MOTORS_STATUS_TRACKING) {
            guiding = guiding || !axis_exec_idle(&s_motion.exec[0]);
        }
        motors_state.guiding = guiding;

        /* Conditions check (throttled). */
        if (now_us - last_check_us >= 500) {
            last_check_us = now_us;
            if (!check_motion_conditions()) break;
            if (motors_state.status != MOTORS_STATUS_TRACKING
                && !motors_state.guiding) {
                s_motion.active = false;
                break;
            }
        }

        /* Sleep until the next step boundary or the earliest guide deadline. */
        int64_t w_us = axis_exec_next_step_us(&s_motion.exec[0], deg_per_step);
        int64_t dec_us = axis_exec_next_step_us(&s_motion.exec[1], deg_per_step);
        if (dec_us < w_us) {
            w_us = dec_us;
        }
        if (s_motion.ra_guide_deadline_us) {
            int64_t until = s_motion.ra_guide_deadline_us - now_us;
            if (until < w_us) w_us = until;
        }
        if (s_motion.dec_guide_deadline_us) {
            int64_t until = s_motion.dec_guide_deadline_us - now_us;
            if (until < w_us) w_us = until;
        }
        if (w_us < 0) w_us = 0;

        if (w_us > fine_margin_us) {
            uint32_t sm = (uint32_t)((w_us - fine_margin_us) / 1000);
            if (sm > 50) sm = 50;
            if (sm < 1) sm = 1;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(sm));
        } else {
            /* Owed (or nearly owed), or the executor cannot yet emit because a
             * transmission is still pending: a 1 ms tick both serves the owed
             * pulse and bounds the wait, never busy-looping. */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
        }
    }

    /* Post-loop: reconcile any committed-but-unconfirmed pulse.  A committed
     * tracking pulse whose completion never arrives is a hardware problem: it
     * marks the position uncertain and latches a fault (matching the previous
     * single-step executor). */
    if (s_motion.aborted) {
        (void) axis_exec_drain(&s_motion.exec[0], AXIS_RA, 0);
        (void) axis_exec_drain(&s_motion.exec[1], AXIS_DEC, 0);
        /* An already-aborted motion may still carry a committed pulse that the
         * non-blocking drain could not confirm: it is indeterminate. */
        if (s_motion.exec[0].batch[0] || s_motion.exec[0].batch[1]
            || s_motion.exec[1].batch[0] || s_motion.exec[1].batch[1]) {
            mark_tracking_position_uncertain();
        }
    } else {
        int64_t deadline_us = esp_timer_get_time() + MOTION_DRAIN_TIMEOUT_US;
        bool ra_ok = axis_exec_drain(&s_motion.exec[0], AXIS_RA, deadline_us);
        bool dec_ok = axis_exec_drain(&s_motion.exec[1], AXIS_DEC, deadline_us);
        if (!ra_ok || !dec_ok) {
            mark_tracking_position_uncertain();
            abort_rmt_hardware_fault();
        }
    }
}

/* =========================================================================
 * MoveAxis — continuous motion planner (drives the per-axis executor)
 * ========================================================================= */

/* Continuous MoveAxis: one loop that re-reads the signed setpoint every
 * iteration and drives the two per-axis executors.  A rate/direction change is
 * applied at the next batch boundary without draining or re-entering — the
 * executor's accumulator carries the pending sub-step displacement across the
 * update. */
static void move_axis_loop_rmt(void) {
    const double deg_per_step = motors_get_deg_per_microstep();
    const float max_dps = mount_profile.max_manual_dps;
    const int64_t fine_margin_us = 2000;

    /* Drain any stale completion from a prior aborted motion. */
    while (motors_rmt_try_wait_ra()) { }
    while (motors_rmt_try_wait_dec()) { }

    while (s_motion.active) {
        motors_test_hook_loop_top();

        /* Coherent read of both setpoints + session validity. */
        float ra_sp, dec_sp;
        uint32_t setpoint_version;
        bool session_ok;
        portENTER_CRITICAL(&motors_admission_lock);
        ra_sp = motors_move_axis_ra_dps;
        dec_sp = motors_move_axis_dec_dps;
        setpoint_version = motors_move_axis_version;
        session_ok = motors_manual_move
                     && motors_manual_session == s_motion.move_axis_session;
        portEXIT_CRITICAL(&motors_admission_lock);

        if (!session_ok) {
            s_motion.active = false;
            s_motion.graceful = true;
            break;
        }

        /* Clamp defensively (the producer clamps; keep the executor safe), then
         * publish the magnitude to the public speed state. */
        if (ra_sp > max_dps) ra_sp = max_dps;
        else if (ra_sp < -max_dps) ra_sp = -max_dps;
        if (dec_sp > max_dps) dec_sp = max_dps;
        else if (dec_sp < -max_dps) dec_sp = -max_dps;
        portENTER_CRITICAL(&motors_state_lock);
        motors_state.ra_speed = fabsf(ra_sp);
        motors_state.dec_speed = fabsf(dec_sp);
        portEXIT_CRITICAL(&motors_state_lock);

        /* Step each axis independently, both against the same iteration reference
         * so the two axes integrate over the same elapsed interval.  A fault/STOP/
         * invalidation observed while processing one axis must not start a new
         * transmission on the other in this same iteration. */
        int64_t now_us = esp_timer_get_time();
        for (int axis = 0; axis < 2; axis++) {
            if (!s_motion.active) {
                break;
            }
            float sp = (axis == 0) ? ra_sp : dec_sp;
            AxisId id = (axis == 0) ? AXIS_RA : AXIS_DEC;
            axis_exec_integrate(&s_motion.exec[axis], sp, deg_per_step, now_us);
            if (!axis_exec_step(&s_motion.exec[axis], id, deg_per_step)) {
                abort_rmt_hardware_fault();
                break;
            }
        }

        if (!s_motion.active) {
            break;
        }

        /* The motion completes (matching the prior executor) once every axis has
         * either zero velocity or has reached its limit and drained its committed
         * batches.  This is a graceful completion (not a fault): it publishes the
         * manual-session completion so a subsequent zero/STOP finalises the
         * session and restores tracking.  Stopping emission on one axis is
         * distinct from finalising the whole operation. */
        bool ra_done = (ra_sp == 0.0f) || s_motion.exec[0].at_limit;
        bool dec_done = (dec_sp == 0.0f) || s_motion.exec[1].at_limit;
        bool no_in_flight = (s_motion.exec[0].batch[0] == 0 && s_motion.exec[0].batch[1] == 0
                             && s_motion.exec[1].batch[0] == 0 && s_motion.exec[1].batch[1] == 0);
        if (ra_done && dec_done && no_in_flight) {
            /* Do not complete if a setpoint was published while this iteration
             * ran: it must be re-read and applied instead of being lost.  The
             * version check and the "executor no longer running" flag are one
             * critical section, so a concurrent setpoint publication is never
             * lost by the completion decision. */
            portENTER_CRITICAL(&motors_admission_lock);
            if (motors_move_axis_version != setpoint_version) {
                portEXIT_CRITICAL(&motors_admission_lock);
                continue;
            }
            motors_manual_running = false;
            portEXIT_CRITICAL(&motors_admission_lock);

            s_motion.graceful = true;
            s_motion.active = false;
            break;
        }

        /* Poll while a transmission is in flight, so a STOP is observed within a
         * tick; otherwise sleep until the next step boundary (interruptible),
         * never busy-looping. */
        if (s_motion.exec[0].batch[0] || s_motion.exec[0].batch[1]
            || s_motion.exec[1].batch[0] || s_motion.exec[1].batch[1]) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        int64_t w_us = axis_exec_next_step_us(&s_motion.exec[0], deg_per_step);
        int64_t dec_us = axis_exec_next_step_us(&s_motion.exec[1], deg_per_step);
        if (dec_us < w_us) {
            w_us = dec_us;
        }

        if (w_us > fine_margin_us) {
            uint32_t sm = (uint32_t)((w_us - fine_margin_us) / 1000);
            if (sm > 50) sm = 50;
            if (sm < 1) sm = 1;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(sm));
        } else {
            /* Owed (or nearly owed): a 1 ms tick both serves the owed pulse and
             * bounds the wait when nothing can be scheduled (limit, reversal,
             * no free buffer). */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
        }
    }

    /* Post-loop: reconcile committed batches.  A STOP or session invalidation is
     * graceful (bounded drain, abort on timeout); a fault or failed drain aborts
     * (non-blocking drain). */
    if (s_motion.graceful && !s_motion.aborted) {
        int64_t deadline_us = esp_timer_get_time() + MOTION_DRAIN_TIMEOUT_US;
        bool ra_ok = axis_exec_drain(&s_motion.exec[0], AXIS_RA, deadline_us);
        bool dec_ok = axis_exec_drain(&s_motion.exec[1], AXIS_DEC, deadline_us);
        if (!ra_ok || !dec_ok) {
            s_motion.aborted = true;
        }
    } else if (s_motion.aborted) {
        (void) axis_exec_drain(&s_motion.exec[0], AXIS_RA, 0);
        (void) axis_exec_drain(&s_motion.exec[1], AXIS_DEC, 0);
    }
}

/* =========================================================================
 * Motion lifecycle and finalization
 * ========================================================================= */

/* Dispatch the active command to the right loop, then finalise. */
static void motion_loop(void) {
    if (motors_status_is_error(motors_state.status)) {
        return;
    }

    /* Synchronize the start with STOP: read `active` and reset
     * aborted/graceful/preempted together under the admission lock, so a STOP
     * that landed after process_command() set active=true is seen coherently. */
    portENTER_CRITICAL(&motors_admission_lock);
    bool stopped = !s_motion.active;
    if (!stopped) {
        s_motion.aborted = false;
        s_motion.graceful = false;
        s_motion.preempted = false;
    }
    portEXIT_CRITICAL(&motors_admission_lock);
    if (stopped) {
        return;
    }

    /* Select the microstep resolution BEFORE any STEP pulse is emitted.  A
     * failed switch stops the mount and puts it into ERROR. */
    int64_t ra_dist = 0;
    int64_t dec_dist = 0;
    if (s_motion.active_cmd_type == MOTION_CMD_SLEW) {
        ra_dist = s_motion.ra_target - s_motion.ra_start;
        dec_dist = s_motion.dec_target - s_motion.dec_start;
    }
    if (!motors_microsteps_prepare(s_motion.active_cmd_type, ra_dist, dec_dist)) {
        return;
    }

    s_motion.ran = true;

    if ((motors_state.status == MOTORS_STATUS_TRACKING
         && motors_state.tracking != TRACKING_NONE)
        || motors_state.guiding) {
        tracking_loop_rmt();
    } else if (s_motion.active_cmd_type == MOTION_CMD_MOVE_AXIS) {
        move_axis_loop_rmt();
    } else {
        slewing_loop_rmt();

        /* A slew enqueued while tracking carries the mode to restore.  Resume
         * inline so the transition is atomic; an aborted slew cancels it. */
        if (!s_motion.aborted && !s_motion.graceful
            && s_motion.resume_tracking != TRACKING_NONE) {
            TrackingMode resume = s_motion.resume_tracking;
            s_motion.resume_tracking = TRACKING_NONE;

            /* A coarse slew left the drivers coarse; tracking runs fine. */
            if (!motors_microsteps_prepare(MOTION_CMD_TRACK, 0, 0)) {
                return;
            }

            begin_tracking(resume);
            tracking_loop_rmt();
        }
    }

    /* Recreate the RMT channels only after an external abort (STOP/PARK/preempt):
     * the one case where a queued double-buffered batch must be dropped. */
    if (s_motion.aborted) {
        motors_rmt_reset_both();

        /* An aborted batched move drops a fraction of the in-flight batch, so the
         * step counters may be off by up to one batch.  Surface that uncertainty;
         * the tracking loop is excluded (it accounts one step per transaction). */
        if (s_motion.active_cmd_type == MOTION_CMD_SLEW
            || s_motion.active_cmd_type == MOTION_CMD_MOVE_AXIS) {
            portENTER_CRITICAL(&motors_state_lock);
            motors_state.position_uncertain = true;
            portEXIT_CRITICAL(&motors_state_lock);
        }
    }

    /* The drain result is final here.  Capture its identity and motive (graceful/
     * aborted) at the true finalisation point, under the admission lock, so a STOP
     * landing before the barrier cannot re-tag it with a foreign generation. */
    portENTER_CRITICAL(&motors_admission_lock);
    s_motion.drain_generation = motors_stop_generation;
    s_motion.drain_graceful = s_motion.graceful;
    portEXIT_CRITICAL(&motors_admission_lock);
    s_motion.drain_aborted = s_motion.aborted;
    motors_test_hook_after_motion_loop();
}

/* =========================================================================
 * Task entry
 * ========================================================================= */

static void motors_motion_task_run(void *arg) {
    (void) arg;

    /* Initialize RMT from this task — pins the RMT ISR to core 1. */
    esp_err_t rmt_err = motors_rmt_init();
    if (rmt_err != ESP_OK) {
        ESP_LOGE(TAG, "motors_rmt_init failed: %s — entering ERROR state",
                 esp_err_to_name(rmt_err));
        motors_enter_hardware_fault();
        motors_motion_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }
    while (true) {
        /* Publish the stop outcome BEFORE signalling idle.  The rest generation
         * is read here so a STOP landing while the task is held is still
         * confirmed at the current generation. */
        motors_test_hook_before_idle_publish();
        uint32_t rest_gen = motors_stop_generation_get();
        portENTER_CRITICAL(&motors_state_lock);
        s_idle_generation = rest_gen;
        if (s_motion.ran) {
            /* Use the snapshot captured at the end of motion_loop, not the live
             * flags, so a STOP after the motion ended cannot rewrite the reason. */
            bool graceful = s_motion.drain_graceful;
            bool motion_aborted = s_motion.drain_aborted;
            s_idle_aborted_generation = s_motion.drain_generation;
            s_idle_aborted = graceful && motion_aborted;
            s_motion.aborted = false;
            s_motion.ran = false;
            /* A MoveAxis whose session was finalised (graceful) publishes READY
             * and the explicit session completion here.  A setpoint preemption
             * (not graceful) drains without finalising. */
            if (s_motion.active_cmd_type == MOTION_CMD_MOVE_AXIS) {
                if (graceful) {
                    if (!motion_aborted
                        && motors_state.status == MOTORS_STATUS_SLEWING) {
                        motors_state.status = MOTORS_STATUS_READY;
                    }
                    if (s_motion.move_axis_session > s_finished_manual_session) {
                        s_finished_manual_session = s_motion.move_axis_session;
                        s_finished_manual_aborted = motion_aborted;
                    }
                }
                if (motion_aborted) {
                    /* The drain failed (position uncertain): close admission at
                     * the point of detection.  Idempotent. */
                    motors_admission_close();
                }
            }
        }
        /* Publish READY for a motion that just completed. */
        if (s_motion.completed) {
            if (motors_state.status == MOTORS_STATUS_SLEWING
                || (motors_state.status == MOTORS_STATUS_TRACKING
                    && motors_state.tracking == TRACKING_NONE)) {
                motors_state.status = MOTORS_STATUS_READY;
                motors_state.tracking = TRACKING_NONE;
            }
            s_motion.completed = false;
        }
        s_motion_idle = true;
        portEXIT_CRITICAL(&motors_state_lock);

        MotionCommand cmd;
        /* Block for at most MOTION_IDLE_QUEUE_POLL_MS so a STOP landing while
         * idle re-publishes the idle generation instead of sleeping past it. */
        if (xQueueReceive(motion_cmd_queue, &cmd,
                          pdMS_TO_TICKS(MOTION_IDLE_QUEUE_POLL_MS)) != pdTRUE) {
            continue;
        }

        portENTER_CRITICAL(&motors_state_lock);
        s_motion_idle = false;
        portEXIT_CRITICAL(&motors_state_lock);

        process_command(cmd);

        motors_test_hook_after_process_command();

        if (cmd.type == MOTION_CMD_SLEW || cmd.type == MOTION_CMD_TRACK ||
            cmd.type == MOTION_CMD_MOVE_AXIS) {
            motion_loop();
        }
        /* Standalone guide (not tracking): run a short motion loop for the pulse. */
        if (cmd.type == MOTION_CMD_PULSE_GUIDE
            && motors_state.status != MOTORS_STATUS_TRACKING) {
            motion_loop();
        }

        /* Clear the guiding flag when both axes are idle. */
        bool ra_active = (s_motion.ra_guide_deadline_us != 0)
                      && (esp_timer_get_time() < s_motion.ra_guide_deadline_us);
        bool dec_active = (s_motion.dec_guide_deadline_us != 0)
                       && (esp_timer_get_time() < s_motion.dec_guide_deadline_us);
        motors_state.guiding = (ra_active || dec_active);
    }
}

/* =========================================================================
 * Public API
 * ========================================================================= */

esp_err_t motors_motion_task_init(void) {
    if (xTaskCreatePinnedToCore(
        motors_motion_task_run,
        "motors_motion",
        MOTION_TASK_STACK_WORDS,
        NULL,
        MOTION_TASK_PRIORITY,
        &motors_motion_task_handle,
        1) != pdPASS) {  /* dedicated core — CPU 1 is reserved for motion */
        ESP_LOGE(TAG, "Failed to create motion task");
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

/* Wait (bounded) until the motion task confirms rest at `generation` or later,
 * returning the confirmation and the abort result in one coherent read. */
bool motors_motion_wait_idle(uint32_t generation, bool *aborted) {
    const int64_t deadline_us = esp_timer_get_time() + MOTION_IDLE_TIMEOUT_US;
    while (true) {
        bool idle;
        uint32_t idle_gen;
        bool idle_aborted;
        uint32_t idle_aborted_gen;
        portENTER_CRITICAL(&motors_state_lock);
        idle = s_motion_idle;
        idle_gen = s_idle_generation;
        idle_aborted = s_idle_aborted;
        idle_aborted_gen = s_idle_aborted_generation;
        if (idle && idle_gen >= generation) {
            /* The drain result is attributed only to the generation it belongs to:
             * a later generation's confirmation never hands a stale result. */
            portEXIT_CRITICAL(&motors_state_lock);
            if (aborted != NULL) {
                *aborted = (idle_aborted_gen == generation) ? idle_aborted : false;
            }
            return true;
        }
        portEXIT_CRITICAL(&motors_state_lock);

        if (esp_timer_get_time() >= deadline_us) {
            ESP_LOGW(TAG, "motion task did not confirm rest at generation %lu",
                     (unsigned long) generation);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

/* Wait (bounded) until the executor publishes the explicit completion of the
 * MoveAxis session `session` (or a later one). */
bool motors_motion_wait_drained(uint32_t session, bool *aborted) {
    const int64_t deadline_us = esp_timer_get_time() + MOTION_IDLE_TIMEOUT_US;
    while (true) {
        uint32_t finished_session;
        bool finished_aborted;
        portENTER_CRITICAL(&motors_state_lock);
        finished_session = s_finished_manual_session;
        finished_aborted = s_finished_manual_aborted;
        if (finished_session >= session) {
            portEXIT_CRITICAL(&motors_state_lock);
            if (aborted != NULL) {
                *aborted = finished_aborted;
            }
            return true;
        }
        portEXIT_CRITICAL(&motors_state_lock);

        if (esp_timer_get_time() >= deadline_us) {
            ESP_LOGW(TAG, "motion task did not confirm manual session completion");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

/* Observability: the last published manual-session completion (monotonic). */
uint32_t motors_finished_manual_session(void) {
    uint32_t session;
    portENTER_CRITICAL(&motors_state_lock);
    session = s_finished_manual_session;
    portEXIT_CRITICAL(&motors_state_lock);
    return session;
}

bool motors_finished_manual_aborted(void) {
    bool aborted;
    portENTER_CRITICAL(&motors_state_lock);
    aborted = s_finished_manual_aborted;
    portEXIT_CRITICAL(&motors_state_lock);
    return aborted;
}

/* Observability: the last published global stop confirmation. */
uint32_t motors_idle_generation(void) {
    uint32_t gen;
    portENTER_CRITICAL(&motors_state_lock);
    gen = s_idle_generation;
    portEXIT_CRITICAL(&motors_state_lock);
    return gen;
}

bool motors_idle_aborted(void) {
    bool aborted;
    portENTER_CRITICAL(&motors_state_lock);
    aborted = s_idle_aborted;
    portEXIT_CRITICAL(&motors_state_lock);
    return aborted;
}

/* The generation the last published drain result belongs to. */
uint32_t motors_idle_aborted_generation(void) {
    uint32_t gen;
    portENTER_CRITICAL(&motors_state_lock);
    gen = s_idle_aborted_generation;
    portEXIT_CRITICAL(&motors_state_lock);
    return gen;
}

/* Test-only: clear the stable drain-result record.  Production never clears it
 * mid-session. */
void motors_reset_idle_completion(void) {
    portENTER_CRITICAL(&motors_state_lock);
    s_idle_aborted = false;
    s_idle_aborted_generation = 0;
    portEXIT_CRITICAL(&motors_state_lock);
}
