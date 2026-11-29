#pragma once

#include "motors.h"

#include "motion/axis_units.h"

#include "driver/rmt_tx.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/* =========================================================================
 * Motion command queue — thread-safe communication with the motion task.
 *
 * External callers (protocol handlers, button poller) send MotionCommand
 * structs to the queue.  The motors task is the sole consumer and the
 * sole writer of motors_state position fields.
 *
 * Only motion-producing commands go through the queue.  Stop / park
 * are handled directly by their callers via
 * motors_motion_stop() + motors_state update — no queue round-trip.
 * ========================================================================= */

typedef enum {
    MOTION_CMD_SLEW = 0,
    MOTION_CMD_TRACK,
    MOTION_CMD_MOVE_AXIS,
    MOTION_CMD_PULSE_GUIDE,
} MotionCommandType;

typedef struct {
    MotionCommandType type;
    float ra_target_deg;
    float dec_target_deg;
    float ra_speed;
    float dec_speed;
    TrackingMode tracking_mode;
    bool relative;
    float ra_delta_deg;
    float dec_delta_deg;
    /* PulseGuide fields (valid when type == MOTION_CMD_PULSE_GUIDE) */
    int guide_axis;        /* 0 = RA, 1 = DEC */
    float guide_offset_dps; /* signed deg/s */
    uint32_t guide_duration_ms;
    /* Stop epoch captured at enqueue — a command whose epoch is stale
     * (a STOP landed after it was enqueued) is discarded at execution. */
    uint32_t generation;
    /* Manual-session identity captured at enqueue — a MoveAxis order whose
     * session no longer matches the active one is discarded at execution (a
     * global STOP generation no longer distinguishes two manual sessions). */
    uint32_t session;
} MotionCommand;

/* Queue handle — created by motors_init(), shared across the module. */
extern QueueHandle_t motion_cmd_queue;

/* Stop epoch — incremented on every stop so queued commands can be
 * invalidated.  Read/written from multiple tasks (uint32, monotonic). */
extern volatile uint32_t motors_stop_generation;

/* MoveAxis continuous-move setpoint (signed deg/s) + version.  The newest
 * value is authoritative: the producer overwrites it and bumps the version, and
 * the motion task reads it directly, so obsolete MoveAxis orders never
 * accumulate behind interleaved commands. */
extern volatile float motors_move_axis_ra_dps;
extern volatile float motors_move_axis_dec_dps;
extern volatile uint32_t motors_move_axis_version;

/* Manual-session state — owned by motors_admission_lock together with the
 * setpoint and the stop generation: the session opens atomically with MoveAxis
 * acceptance (motors_queue_put_move_axis) and closes atomically with STOP/PARK
 * (motors_stop_begin) or the zero that ends the session (motors_move_axis_stop).
 * Every reader and writer must hold motors_admission_lock. */
extern volatile bool motors_manual_move;
extern TrackingMode motors_saved_tracking;
extern volatile uint32_t motors_manual_session;
/* True while the manual session's executor is running (a MOVE_AXIS command was
 * dequeued and its loop has not yet completed).  Distinguishes "session alive"
 * from "executor active" so a setpoint after the executor finished re-starts it.
 * Owned by motors_admission_lock. */
extern volatile bool motors_manual_running;

/* Spinlock guarding the int64_t position counters against torn cross-core
 * reads (motors_current_state / motors_get_*_deg). */
extern portMUX_TYPE motors_state_lock;

/* Spinlock guarding command admission and the stop generation.  A producer that
 * enqueues a command and a STOP that closes admission are linearised against
 * each other through this lock: either the command is enqueued with the pre-stop
 * generation (and discarded by the task), or admission is already closed and the
 * command is rejected. */
extern portMUX_TYPE motors_admission_lock;

/* Send a MotionCommand to the back of the queue (FIFO).  The admission check,
 * the generation stamp and the (non-blocking) enqueue happen atomically under
 * motors_admission_lock, so no command can slip between a STOP's admission close
 * and its generation bump.  Returns false if the queue is full, uninitialised,
 * or admission is closed. */
bool motors_queue_put(MotionCommand *cmd);

/* Enqueue a MOVE_AXIS command and publish its setpoint (rate + version) and the
 * manual session as one admission transaction, so a STOP cannot clear the
 * command between the enqueue and the setpoint/session publication — which would
 * orphan the setpoint and spuriously preempt the running move, or leave a
 * phantom session after the stop.  Returns false on a full queue or closed
 * admission, leaving the setpoint and session untouched. */
bool motors_queue_put_move_axis(MotionCommand *cmd, float ra_speed, float dec_speed);

/* Enqueue a MOVE_AXIS command and publish its setpoint + session assuming
 * motors_admission_lock is already held.  Exposed so the single-axis update can
 * read, modify and publish a setpoint as one atomic admission transaction. */
bool motors_queue_put_move_axis_under_lock(MotionCommand *cmd, float ra_speed, float dec_speed);

/* Publish a MoveAxis setpoint update for the ACTIVE manual session, WITHOUT
 * enqueueing a new command.  The session-liveness check and the publication are
 * one critical section under motors_admission_lock (already held), so a STOP/PARK
 * that lands concurrently either invalidates the session first (rejecting the
 * update) or invalidates the just-published setpoint with it — a stale update can
 * never revive a finalised session.  Returns false (publishing nothing) when
 * admission is closed or no manual session is active.  The caller notifies the
 * executor after a successful publish. */
bool motors_move_axis_publish_update_under_lock(float ra_speed, float dec_speed);

/* Enqueue a command assuming motors_admission_lock is already held.  Performs
 * the admission check (s_stopping), the generation stamp and the non-blocking
 * enqueue.  Exposed so a caller can validate a condition and insert a command in
 * one critical section. */
bool motors_queue_put_under_lock(MotionCommand *cmd);

/* Atomically verify no new manual session was admitted and enqueue the tracking
 * restore for `mode`.  A new manual session is a successful skip (MOTOR_OK);
 * otherwise the enqueue result is returned (MOTOR_OK, or MOTOR_ERR_BUSY on a
 * full queue / closed admission).  The check and the enqueue are one
 * admission-lock critical section, so a MoveAxis admitted concurrently cannot
 * leave a stale TRACK queued behind the new session. */
MotorResultCode motors_restore_tracking_if_idle(TrackingMode mode);

/* Begin a stop window: atomically close command admission, advance the stop
 * generation, and invalidate the manual session (manual_move + saved_tracking),
 * so a MoveAxis accepted before this stop is definitively cancelled.  Returns
 * the new generation, which identifies this stop and is used to confirm rest
 * and reject stale commands. */
uint32_t motors_stop_begin(void);

/* Close command admission and invalidate queued + manual work (generation bump),
 * for a hardware fault or a failed drain that makes new motion unsafe.  Idempotent:
 * does not advance the generation if admission is already closed.  Takes
 * motors_admission_lock only. */
void motors_admission_close(void);

/* True when command admission is currently closed (the s_stopping gate). */
bool motors_admission_is_closed(void);

/* Reopen command admission only when no ERROR is latched.  Returns true when
 * admission was reopened, false when ERROR keeps it closed.  Must only be called
 * after rest has been confirmed; a timeout without confirmed rest must leave
 * admission closed. */
bool motors_admission_open(void);

/* Reopen the admission gate, assuming motors_state_lock is already held.  Shared
 * by motors_admission_open() and motors_recover_to_ready(). */
void motors_admission_open_locked(void);

/* Atomically discard every command in the queue. */
void motors_queue_clear(void);

/* Validate axis values against the configured inclusive limits. */
bool motors_is_valid_ra(float value);

bool motors_is_valid_dec(float value);

/* =========================================================================
 * Mechanical conversion — degrees per canonical microstep.
 * ========================================================================= */

/*
 * Angular displacement per microstep — shared by both axes (same motor,
 * reduction and canonical resolution; see MountProfile).
 */
static inline float motors_get_deg_per_microstep(void) {
    return (float) axis_deg_per_step();
}

/* =========================================================================
 * Runtime microstep resolution (motors_microsteps.c)
 *
 * The STEP counters stay in the profile's canonical (tracking) microsteps
 * regardless of the active driver resolution.  A large ramped slew switches
 * both drivers to the profile's slew microsteps and emits one STEP pulse per
 * `motors_steps_per_pulse()` canonical steps; every other motion runs at the
 * canonical resolution (factor 1).
 * ========================================================================= */

/* Canonical counter steps advanced by a single STEP pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void);

/* Select the resolution and chopper mode for a motion command: a ramped SLEW
 * uses the coarse resolution + SpreadCycle when either axis travels more than
 * the profile's gentle-slew threshold; every other command type uses fine +
 * StealthChop.  `ra_dist`/`dec_dist` are the canonical axis distances
 * (meaningful only for SLEW).  Returns false (and puts the mount into ERROR)
 * when a driver switch could not be verified. */
bool motors_microsteps_prepare(MotionCommandType type, int64_t ra_dist, int64_t dec_dist);

/* =========================================================================
 * Slew ramp profile — the parameters live in the mount profile
 * (mount_profile.slew), so the motion task's ramp_velocity() and the
 * arrival-time estimator (slew_ramp_duration) share the same definition.
 * ========================================================================= */

/* =========================================================================
 * Hardware layer — DIR GPIO control (motors_hw.c).
 *
 * STEP pulse generation is handled by the RMT peripheral (motors_rmt.c).
 * The TMC2209 drivers are always enabled (no EN pin connected), so there is
 * no enable GPIO to manage.  ALARM pins are not connected.
 * ========================================================================= */

typedef enum {
    MOTOR_DIRECTION_NEGATIVE = 0,
    MOTOR_DIRECTION_POSITIVE = 1,
} MotorDirection;

esp_err_t motors_hw_init(void);

void motors_hw_set_direction_ra(MotorDirection direction);

void motors_hw_set_direction_dec(MotorDirection direction);

/* Test-only: clear the DIR write cache (motors_hw.c). */
void motors_hw_reset_dir_cache(void);

/* =========================================================================
 * RMT+DMA step pulse generation (motors_rmt.c).
 *
 * Replaces software GPIO bit-banging with hardware-timed RMT symbols
 * streamed via GDMA. Zero jitter, near-zero CPU.
 * ========================================================================= */

/* RMT clock resolution — 2 MHz (0.5 us per tick).
 * Balanced for high-reduction configurations while keeping slow-step
 * idle symbols within SOC_RMT_MEM_WORDS_PER_CHANNEL (48). */
#define RMT_RESOLUTION_HZ 2000000U

/* STEP pulse timing in RMT ticks (2 MHz reference).
 *
 * Driver (TMC2209): one microstep per accepted STEP pulse (rising edge).
 * The STEP input is 3.3 V CMOS, driven directly (no level shifting), so a
 * 2 µs HIGH pulse is ample margin. */
#define STEP_PULSE_TICKS     4U    /* 2 us HIGH — TMC2209 direct drive */
#define STEP_MIN_LOW_TICKS   4U    /* 2 us LOW floor */
#define STEP_MIN_PERIOD_TICKS (STEP_PULSE_TICKS + STEP_MIN_LOW_TICKS)  /* 8 ticks = 4 us */

/* Symbols in one motion-step buffer — fits one GDMA descriptor. */
#define RMT_BUFFER_SYMBOLS 256U

/* =========================================================================
 * Position representation — int64_t absolute microstep counters.
 *
 * Degrees are a derived view over the step counter, computed on demand
 * for API consumers.  All internal position tracking uses integer steps
 * for zero-accumulation-error precision over arbitrarily long sessions.
 * ========================================================================= */

/* Convert between steps and degrees using the active microstep resolution.
 * Declared public in motors.h; the inline deg->steps conversion follows. */
static inline int64_t motors_deg_to_steps(float degrees) {
    int64_t steps;
    /* Callers keep the angle finite and within the mechanical limits, so this
     * conversion never fails in practice; on a defensive failure, fall back to
     * 0 (home) rather than propagate an invalid step count into a distance. */
    if (!axis_deg_to_steps((double) degrees, &steps)) {
        return 0;
    }
    return steps;
}

/* =========================================================================
 * Per-axis motion executor (motors_axis_exec.c)
 *
 * One executor instance per axis materializes a signed velocity consigna into
 * STEP pulses.  The planner (motors_motion_task.c) owns WHAT to move and the
 * executor owns HOW: fractional accumulation, adaptive emission, double buffer,
 * direction, limit clamp and accounting.
 * ========================================================================= */

/* Stop/drain timeout: the bounded window a graceful stop waits for the committed
 * batches of both axes to confirm before degrading to an abort.  It must
 * comfortably exceed the worst in-flight work (two batches per axis, each bounded
 * by RMT_BATCH_MAX_STEPS) at the slowest coarse slew; a drain that cannot confirm
 * within it surfaces as position-uncertain. */
#define MOTION_DRAIN_TIMEOUT_US  500000

/* Test hook — weak no-op overridden by the host harness.  Defined (weak) in
 * motors_motion_task.c; referenced by the axis executor's drain. */
void motors_test_hook_drain_wait(void);

/* Per-axis execution state.  Owned by the motion task (single writer), embedded
 * in its `s_motion` state.  The planner reads the completion status (`at_limit`
 * and the in-flight batches) and drives it through the functions below; it never
 * writes the buffers, DIR, canonical counters or this struct directly. */
/* Fine-motion batch geometry shared by MoveAxis and tracking/guide: the batch
 * horizon (temporal budget of one committed batch) and the pulse ceiling.  A
 * coarse slew overrides both with the slew's own RMT_BATCH_* constants. */
#define AXIS_EXEC_HORIZON_TICKS  40000U
#define AXIS_EXEC_BATCH_MAX      100U

/* Per-axis execution configuration, fixed at motion start.  The three consumers
 * differ only in these fields: MoveAxis and tracking/guide run at the canonical
 * resolution (`spp == 1`) open-ended; a coarse slew runs `spp` canonical steps per
 * pulse toward a finite destination with the slew's own batch horizon. */
typedef struct {
    bool force_single_pulse;   /* tracking/guide: always one pulse per whole step */
    uint32_t spp;              /* canonical steps advanced by one emitted pulse */
    int64_t target_steps;      /* finite canonical destination; INT64_MAX = open */
    uint32_t horizon_ticks;    /* batch temporal horizon (RMT ticks) */
    uint32_t batch_max;        /* pulse ceiling per batch */
} axis_exec_config_t;

typedef struct {
    /* Signed applied velocity (deg/s) and the fractional accumulator, in emitted
     * pulses (a pulse advances `spp` canonical microsteps).  The accumulator
     * integrates the velocity that was in effect over the elapsed interval, then
     * adopts the next consigna. */
    float vel_dps;
    double phase;
    int64_t last_us;
    int dir;   /* +1 / -1 applied physical direction, 0 = unset */

    /* Emission geometry for this motion, adopted at init and never re-read from
     * the mutable TMC state mid-motion. */
    uint32_t spp;              /* canonical steps per emitted pulse */
    int64_t target_steps;      /* finite canonical destination; INT64_MAX = open */
    uint32_t horizon_ticks;    /* batch temporal horizon (RMT ticks) */
    uint32_t batch_max;        /* pulse ceiling per batch */

    /* Per-axis double buffer.  Slot 0 is the oldest committed transmission, slot
     * 1 the newest; the buffer POINTERS swap when slot 0 confirms, so a physical
     * buffer is reused only after its own transmission has confirmed. */
    rmt_symbol_word_t storage[2][RMT_BUFFER_SYMBOLS];
    rmt_symbol_word_t *buf[2];
    uint32_t batch[2];
    int64_t committed_us[2];   /* commit instant per slot (stuck-transmission timeout) */

    bool at_limit;   /* true once the axis reached its limit and stopped */
    bool at_target;  /* true once the axis is within one coarse pulse of (or past) its
                      * finite destination — a velocity hint, not the completion signal */
    bool force_single_pulse;   /* tracking/guide: always emit one pulse per whole step */
} axis_exec_t;

/* Initialize one axis executor for a fresh motion (adopt the first velocity and
 * configuration, reset accumulator, direction, double buffer and target flag). */
void axis_exec_init(axis_exec_t *ax, float vel_dps, int64_t now_us,
                    const axis_exec_config_t *cfg);

/* Integrate the elapsed interval with the velocity that was in effect during it,
 * then adopt the new velocity for the next interval.  Pure math — no hardware, no
 * emission — so the planner may call it several times (e.g. splitting an interval
 * at a guide deadline) before emitting once.  `deg_per_pulse` is the angular
 * displacement of one emitted pulse (canonical steps × spp). */
void axis_exec_integrate(axis_exec_t *ax, float vel_dps, double deg_per_pulse, int64_t now_us);

/* Materialize the accumulated whole pulses: confirm the completed oldest batch,
 * emit the owed displacement in the applied direction, clamp to the limit and the
 * finite destination, and apply a non-blocking direction change (never committing
 * look-ahead batches during an inversion).  Returns false on a hardware fault (RMT
 * transmission failure or a stuck unconfirmed batch). */
bool axis_exec_step(axis_exec_t *ax, AxisId axis, double deg_per_pulse);

/* Reconfigure an idle axis for the fine-resolution residual of a coarse slew: the
 * exact signed canonical residual (computed by the planner from the confirmed
 * counter) becomes the owed whole steps, emitted one canonical step per pulse at
 * velocity zero.  Preserves direction, buffers and the finite destination. */
void axis_exec_switch_to_fine(axis_exec_t *ax, int64_t residual_steps);

/* Time (µs) to the next whole pulse boundary for one axis, bounded by the sleep
 * ceiling. */
int64_t axis_exec_next_step_us(const axis_exec_t *ax, double deg_per_pulse);

/* Reconcile the committed batches of one axis after its loop ends.  Returns false
 * when a batch could not be confirmed within the deadline. */
bool axis_exec_drain(axis_exec_t *ax, AxisId axis, int64_t deadline_us);

/* True when the axis has no pending whole step and no committed transmission — the
 * materialization of a just-expired correction is complete (a sub-step fractional
 * remainder does not prevent it). */
bool axis_exec_idle(const axis_exec_t *ax);

/* Clamp a batch so the axis never emits a step past its limit (used by the
 * per-axis executor). */
uint32_t motors_clamp_ra_batch(int64_t current, int sign, uint32_t batch, uint32_t spp);
uint32_t motors_clamp_dec_batch(int64_t current, int sign, uint32_t batch, uint32_t spp);

/* Account the two submitted batches (ping + pong) for one axis, each exactly
 * once, within a shared deadline (used by the per-axis executor's drain).
 * Returns false when the deadline expires with a batch unconfirmed. */
bool motors_drain_axis_batches(uint32_t batch[2], int ping, int pong,
                               int sign, uint32_t spp, int64_t *steps,
                               bool (*try_wait)(void), int64_t deadline_us);

esp_err_t motors_rmt_init(void);

uint32_t motors_rmt_encode_steps(rmt_symbol_word_t *symbols,
                                  uint32_t max_symbols,
                                  uint32_t step_period_ticks,
                                  uint32_t step_count);

/*
 * Encode a bare STEP pulse (HIGH + minimal LOW).  The inter-step timing is
 * handled by the executor's accumulator + sleep, not by RMT symbols.  Always
 * consumes 1 symbol.
 */
uint32_t motors_rmt_encode_pulse(rmt_symbol_word_t *symbols);

/*
 * Pipelined transmit — no completion-semaphore drain before launching; the
 * executor's double buffer confirms the oldest transmission before reusing it.
 */
esp_err_t motors_rmt_transmit_no_drain_ra(const rmt_symbol_word_t *symbols,
                                           uint32_t num_symbols);

esp_err_t motors_rmt_transmit_no_drain_dec(const rmt_symbol_word_t *symbols,
                                            uint32_t num_symbols);

bool motors_rmt_try_wait_ra(void);

bool motors_rmt_try_wait_dec(void);

/* Recreate both RMT channels — motion task only. */
void motors_rmt_reset_both(void);

/* =========================================================================
 * Module-global state — motors_state is the single source of truth for
 * the motors layer.  External code reads it through motors_current_state().
 * ========================================================================= */
extern MotorsState motors_state;

/* Latched hardware-fault tracking — see motors_enter_error_state.c.
 * A hardware fault is never cleared by a power-loss recovery. */
void motors_enter_hardware_fault(void);
bool motors_has_hardware_fault(void);
/* Recover from a non-hardware ERROR (power loss) to READY and reopen admission,
 * only if no hardware fault is latched.  Atomic under motors_state_lock; the
 * caller holds the control mutex. */
void motors_recover_to_ready(void);
/* Test-only: clear the latched fault (production clears it only on reboot). */
void motors_reset_hardware_fault(void);

/* Mark the current ERROR as a recoverable power fault so a later power-on
 * re-initialises the drivers (motors_power.c). */
void motors_mark_power_fault(void);

float motors_get_tracking_speed(TrackingMode mode);

/* Motion task handle — exposed so external code can send notifications. */
extern TaskHandle_t motors_motion_task_handle;

/* =========================================================================
 * Task & queue lifecycle (motors_task.c, motors_queue.c).
 * ========================================================================= */

/* Stop the active motion loop from outside the motion task.
 * Owns s_motion.active and task notification.  Does not touch admission or the
 * stop generation — call motors_stop_begin() first for a full stop window.
 * Safe to call from any task. */
void motors_motion_stop(void);

/* Mark the running motion as gracefully stopped (active=false, graceful=true),
 * called with motors_admission_lock already held so the STOP path can bump the
 * generation and set this flag in one coherent critical section. */
void motors_motion_mark_stopped_locked(void);

/* Full stop request shared by STOP/PARK/reset: close admission, advance the
 * generation, clear the queue, abort the running motion and wait for the motion
 * task to confirm rest at that generation.  Returns MOTOR_OK with admission
 * still closed (the caller publishes the final state and reopens it), or an
 * error.  On a timeout rest is NOT confirmed and admission is left closed. */
MotorResultCode motors_stop_and_wait(void);

/* Manual-session finalization, shared by the full-zero stop (motors_move_axis_stop)
 * and the single-axis zero (motors_set_move_axis_rate).  Split in two halves:
 * the atomic capture + invalidation under motors_admission_lock, and the drain
 * wait + result interpretation + tracking restore outside the spinlock. */
void motors_manual_invalidate_locked(uint32_t *session, TrackingMode *restore);
MotorResultCode motors_manual_finish(uint32_t session, TrackingMode restore);

/* Read the stop generation under the admission lock (the same mechanism as the
 * writes), so a reader on another core sees the latest bump coherently. */
uint32_t motors_stop_generation_get(void);

/* Wait (bounded) until the motion task confirms rest at `generation` or later,
 * returning the confirmation and the abort result together (one coherent read).
 * On success returns true and fills `*aborted`; on timeout returns false and
 * leaves `*aborted` untouched.  The caller must NOT reopen admission on timeout. */
bool motors_motion_wait_idle(uint32_t generation, bool *aborted);

/* Wait (bounded) until the executor publishes the explicit completion of the
 * MoveAxis session `session` (or a later one): its motion drained gracefully, or
 * its command was discarded.  Independent of the stop generation, so a normal
 * manual finalization confirms its completion without advancing the global
 * generation.  Returns the drain outcome (true if the drain aborted). */
bool motors_motion_wait_drained(uint32_t session, bool *aborted);

/* Observability — read the last published manual-session completion (guarded by
 * motors_state_lock): the completed session identity and whether its drain
 * aborted.  Exposed so tests can assert the completion is stable, monotonic and
 * tied to the session that was finalised. */
uint32_t motors_finished_manual_session(void);
bool motors_finished_manual_aborted(void);

/* Observability — read the last published global stop confirmation. */
uint32_t motors_idle_generation(void);
bool motors_idle_aborted(void);
/* The generation the last published drain result belongs to (stable record). */
uint32_t motors_idle_aborted_generation(void);
/* Test-only: clear the stable drain-result record (production never clears it). */
void motors_reset_idle_completion(void);

/* Serialise complete control operations (STOP/PARK/limits) against each other,
 * so one operation cannot reopen admission while another is still finalising.
 * A FreeRTOS mutex (not a spinlock): held across the bounded rest-wait, never
 * across UART/NVS/RMT.  Create it once with motors_control_init() during
 * startup — never lazily. */
esp_err_t motors_control_init(void);
bool motors_control_lock(void);
void motors_control_unlock(void);

esp_err_t motors_motion_task_init(void);

esp_err_t motors_queue_init(void);
