#pragma once

#include "motors.h"

#include "tmc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>

/* Q28.36 fixed point: 36 fractional bits over signed int64.
 * One canonical step == CURVE_Q_ONE.  Integer range is +/-2^27 canonical steps;
 * ULP is 2^-36 (~1.455e-11 canonical steps). */
#define CURVE_Q_FRAC_BITS 36
#define CURVE_Q_ONE       (1LL << CURVE_Q_FRAC_BITS)

/* Largest accepted |distance| (canonical steps).  Bounds the `2*|distance|`
 * numerator of the peak-velocity solve below 2^63. */
#define CURVE_MAX_DISTANCE ((int64_t)1 << 25)

/* ── Numeric validation ──────────────────────────────────────────────────── */

/* True when x is a usable positive finite magnitude: rejects zero, negatives,
 * NaN and ±inf.  Shared by the motors module to admit physical parameters. */
static inline bool motors_positive_finite(double x) {
    return x > 0.0 && isfinite(x);
}

/* ── Fixed-point conversions (checked) ───────────────────────────────────── */

/* Integer canonical steps -> Q.  Returns false (leaving *out untouched) if
 * |v| exceeds the Q28.36 integer range; the multiply is well-defined and cannot
 * overflow for an accepted value. */
bool curve_q_from_int64(int64_t v, int64_t *out);

/* double -> Q, rounding to nearest.  Returns false (leaving *out untouched) for
 * non-finite input or a value outside the Q28.36 range.  No silent saturation
 * or zero. */
bool curve_q_from_double(double v, int64_t *out);

/* Q -> double (always well-defined). */
double curve_q_to_double(int64_t q);

/* ── Finite-difference advance ───────────────────────────────────────────── */

/* Advance the state (p, d1) by `n` ticks of a segment with constant second
 * difference `d2`:
 *     p  += n*d1 + n*(n-1)/2 * d2
 *     d1 += n*d2
 * Returns false if any intermediate product would overflow int64 (the caller
 * must treat a false return as a failed computation, never a valid position).
 * n == 0 is a no-op returning true. */
bool curve_advance_n(int64_t *p, int64_t *d1, int64_t d2, int64_t n);

/* ── Segments and finite trajectories ────────────────────────────────────── */

/* A finite trajectory has at most accel + cruise + decel segments. */
#define CURVE_MAX_SEGMENTS 4

typedef struct {
    int64_t n;        /* duration in ticks (>= 1)                       */
    int64_t d1_start; /* Q: displacement of the first tick of the segment */
    int64_t d2;       /* Q: second difference; 0 = constant velocity     */
} curve_segment_t;

typedef struct {
    curve_segment_t seg[CURVE_MAX_SEGMENTS];
    uint8_t count;        /* 0 = empty trajectory (zero distance)      */
    int64_t n_total;      /* total ticks (sum of n)                    */
    int64_t disp;         /* Q: raw integral of the curve (timing shape) */
    int64_t destination;  /* canonical steps: exact requested destination */
    int64_t v_peak_d1;    /* Q: peak D1 (diagnostic)                   */
} curve_trajectory_t;

/* Plan a finite move of signed `distance` canonical steps, from zero velocity
 * to zero velocity.  `v_max` is the cruise ceiling (steps/s); `a_accel` and
 * `a_decel` are the acceleration magnitudes (steps/s^2); `h` is the tick period
 * (seconds).  Returns false on invalid input or an unrepresentable result.  A
 * zero distance yields an empty trajectory.  On success the raw integral `disp`
 * is within one canonical step of `destination == distance`. */
bool curve_plan_finite(int64_t distance, double v_max, double a_accel,
                       double a_decel, double h, curve_trajectory_t *traj);

/* Peak velocity (steps/s) a finite move actually reaches: the cruise ceiling for
 * a trapezoid, or the triangular apex for a short move.  This is the same
 * trapezoid/triangle decision the planner makes internally, so the planner reuses
 * it instead of duplicating the formula.  Returns 0.0 for a zero distance or
 * invalid input. */
double curve_peak_velocity(int64_t distance, double v_max, double a_accel,
                           double a_decel);

/* Plan a velocity transition from the instantaneous velocity v0_d1 (canonical steps per
 * tick, Q) to v1_d1 (Q) at a constant acceleration magnitude d2_mag (Q, positive).  One segment
 * for acceleration/deceleration in the same direction, two for a reversal through zero.  The
 * first segment starts at v0_d1 so the transition is velocity-continuous at the replacement
 * boundary; the generator continues at the terminal velocity after the curve. */
bool curve_plan_velocity_transition(int64_t v0_d1, int64_t v1_d1, int64_t d2_mag,
                                    curve_trajectory_t *traj);

/* Raw integral (Q, relative to the start) at tick `t`: the finite-difference
 * sum of the segments, independent of the destination.  For t >= n_total the
 * result is the final integral `disp` (the deceleration is never extrapolated).
 * Returns false (leaving *out untouched) if the evaluation would overflow. */
bool curve_trajectory_integral(const curve_trajectory_t *traj, int64_t t, int64_t *out);

/* Effective desired position (Q) at tick `t`, with the destination boundary
 * condition: while the trajectory runs the integral is clamped so it never
 * exceeds `destination` in the direction of motion, and once t >= n_total it is
 * fixed to `destination` exactly.  This is the position a generator compares
 * against the executed counter to decide emission.  Returns false on overflow. */
bool curve_trajectory_desired(const curve_trajectory_t *traj, int64_t t, int64_t *out);

/* ── PulseGuide: independent temporal correction ─────────────────────────── */

/* A guide is a constant-velocity correction active over [start, start+duration),
 * plus a consolidated displacement that survives expiry/replacement.  All
 * displacement in Q canonical steps; times in ticks. */
typedef struct {
    int64_t d1;       /* Q: velocity per tick (signed); 0 = inactive */
    int64_t start;    /* tick the active correction began            */
    int64_t duration; /* ticks                                   */
    int64_t accrued;  /* Q: consolidated displacement               */
} curve_guide_t;

/* Start a new correction, consolidating any active one up to `now` first (a
 * replacement keeps the accrued displacement and resets the active curve).
 * Returns false (leaving g unchanged) on overflow. */
bool curve_guide_start(curve_guide_t *g, int64_t d1, int64_t now, int64_t duration);

/* Consolidate the active correction up to `now` into accrued and clear it (an
 * expiry keeps the accrued displacement and drops the temporal curve).  Returns
 * false (leaving g unchanged) on overflow. */
bool curve_guide_consolidate(curve_guide_t *g, int64_t now);

/* Total displacement (accrued + active) at `now`, without mutating.  Returns
 * false (leaving *out untouched) on overflow. */
bool curve_guide_displacement(const curve_guide_t *g, int64_t now, int64_t *out);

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
    bool transition;                 /* true = velocity transition (no destination snap) */
    int64_t transition_d1;           /* terminal velocity (Q); 0 = controlled stop */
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

/* Load a velocity-transition curve (hot replacement): from the instantaneous executed motion
 * state to the terminal velocity v1_d1 (Q).  v1_d1 == 0 is a controlled stop; a nonzero v1_d1
 * continues at that velocity after the curve.  Preserves position continuity, pulse phase and a
 * pending limit finish. */
bool gen_axis_load_transition(gen_axis_t *ax, const curve_trajectory_t *traj,
                              int64_t v1_d1, uint32_t quantum);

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

/* Emission-opportunity period (µs) and the normal per-axis pulse budget the
 * planner targets.  The timer alternates emission and cleanup phases, so an
 * opportunity occurs every 2× the timer period; the normal budget is half that
 * opportunity rate, leaving headroom for recovery.  The pulse-budget predicate
 * derives the budget from GEN_EMIT_US so the value is never duplicated. */
#define GEN_EMIT_US          25u
#define GEN_NORMAL_PULSE_HZ  (1000000u / (2u * GEN_EMIT_US))

/* Coherent snapshot of one axis (a copy, never a pointer into the ISR state). */
typedef struct {
    bool running;
    bool finite;
    int64_t executed;      /* persistent canonical position */
    bool pulse_high;
    int64_t pending_q;     /* Q: |desired - executed|        */
    bool guide_active;     /* the PulseGuide correction is still producing displacement */
    int64_t guide_d1;      /* Q: signed active guide velocity per tick; 0 when inactive */
    gen_finish_t finish;   /* how the last finite motion finished (NONE while running) */
    /* TEMPORARY stuck diagnostics (finite trajectories only). */
    uint8_t seg;           /* current segment index                 */
    uint8_t count;         /* trajectory segment count              */
    int64_t t;             /* ticks consumed within the segment     */
    int64_t n_total;       /* trajectory total ticks                */
    uint32_t quantum;      /* canonical steps per emitted pulse     */
    int64_t dest_q;        /* Q: relative destination               */
    int64_t origin_q;      /* Q: desired position at motion start   */
    int64_t d1;            /* Q: instantaneous displacement per tick (0 at rest) */
    int64_t d2;            /* Q: current second difference (0 for an open velocity) */
    bool transition;       /* the motion is a velocity-transition curve (not a Slew) */
    int64_t transition_d1; /* Q: terminal velocity of an active transition (0 = stop) */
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

/* Reason of the first latched generator fault (GEN_FAULT_NONE when no fault). */
gen_fault_reason_t gen_hw_fault_reason(void);

/* Clear the latched generator fault.  The real firmware only does this on reboot
 * (gen_hw_init); the host harness calls it to reset the latch between tests. */
void gen_hw_clear_fault(void);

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
bool gen_hw_load_transition(int axis, const curve_trajectory_t *traj,
                            int64_t v1_d1, uint32_t quantum);

/* Plan and install a velocity transition from the axis's instantaneous velocity (recovered with
 * the finite-difference half-acceleration term) to v1_d1, atomically under the generator lock so
 * the captured execution state and the installed curve refer to the same execution boundary.  A
 * zero-length curve (already at the target velocity) installs an open-ended velocity instead.
 * Returns false on invalid input or while faulted/in ERROR. */
bool gen_hw_transition_to(int axis, int64_t v1_d1, int64_t d2_mag, uint32_t quantum);

/* Arm a PulseGuide correction on one axis.  Rejected while a fault is latched. */
bool gen_hw_guide(int axis, int64_t guide_d1, int64_t duration);

/* Cancel the active PulseGuide correction on both axes atomically (one lock
 * acquisition, so the ISR never observes one axis cancelled and the other still
 * guiding), consolidating each axis's accrued displacement (already-emitted steps
 * are never undone) and dropping the active temporal curve.  Base/manual motion is
 * untouched. */
void gen_hw_guide_cancel_all(void);

#ifdef HOST_TEST
/* Host-test-only: force a non-finite axis's limit finish (running=false, finish=LIMIT) so
 * the coordinator's non-finite limit branch is exercised deterministically. */
void gen_hw_force_limit_finish(int axis);
#endif

/* Set the operational position limits on one axis. */
void gen_hw_set_limits(int axis, int64_t min_steps, int64_t max_steps);

/* Stop both axes: cancel motions + guides, drop pending displacement, finish any
 * in-progress pulse's falling edge. */
void gen_hw_stop(void);

/* Stop both axes unless a limit finish is already pending; return true when a pending
 * limit was found (the caller must defer to the coordinator's limit branch, never erase
 * it).  Atomic under the generator lock, so a limit recorded by the ISR is never missed. */
bool gen_hw_stop_check_limit(void);

/* Stop both axes, preserving any pending limit finish: an axis whose limit termination is
 * already recorded is left settled (its finish intact for the coordinator's limit branch),
 * and every other axis is stopped immediately.  Returns true when a pending limit was
 * found.  Atomic under the generator lock, so a limit recorded by the ISR is never missed.
 * This is the global-termination counterpart of gen_hw_stop_check_limit: it terminates the
 * still-moving axes now rather than leaving them to the coordinator. */
bool gen_hw_stop_preserve_limit(void);

/* Stop one axis (cancel its motion + guide, preserve the in-progress pulse). */
void gen_hw_stop_axis(int axis);

/* Coherent snapshot of one axis.  Returns false on a bad axis / NULL out. */
bool gen_hw_axis_snapshot(int axis, gen_axis_snapshot_t *out);

/* Coherent snapshots of both axes under a single lock acquisition. */
void gen_hw_axis_snapshots(gen_axis_snapshot_t *ra, gen_axis_snapshot_t *dec);

/* Register the task the ISR notifies when a finite trajectory finishes or a
 * generator fault occurs (so the coordinator wakes instead of polling). */
void gen_hw_set_notify_task(TaskHandle_t task);

/*
 * Mechanical unit conversion — degrees <-> canonical microsteps.
 *
 * Both axes of a mount share one scale (full-step angle, reduction, canonical
 * microsteps), so there is no per-axis parameter.  The single implementation of
 * the scale and the round-to-nearest conversion is shared by geometry (double)
 * and motors (float wrappers), so both layers agree on quantization near the
 * mechanical limits.
 */

/* Canonical internal position unit: 256 subdivisions per motor full step.  It is
 * a firmware-wide unit, not a per-mount physical characteristic, and is
 * independent of the physical microstep resolution the drivers run at. */
#define MOTORS_AXIS_CANONICAL_MICROSTEPS 256

/* Degrees per canonical microstep. */
double motors_axis_deg_per_step(void);

/* Convert a signed angle in degrees to the nearest canonical microstep count.
 * Returns false (and leaves *out_steps untouched) for non-finite input, an
 * out-of-range result or a null output pointer; true otherwise. */
bool motors_axis_deg_to_steps(double degrees, int64_t *out_steps);

/* Angle in degrees for a canonical microstep count. */
double motors_axis_steps_to_deg(int64_t steps);

/* Motors — motors_internal.h
 *
 * Internal contract shared within the motors module: the motion state used to
 * coordinate producers, admission of new motion, the direct motion functions,
 * STOP, control serialization, mechanical conversion, microstep selection and
 * position.
 *
 * Producers do not queue requests: each calls a direct motion function that
 * validates the request and publishes the motion to the step generator, which
 * executes it autonomously.  A small coordinator task finalizes finite moves,
 * handles faults and restores tracking.
 *
 * Admission serialises producers against STOP; a single active-operation flag
 * keeps a discrete operation exclusive for its whole life.
 */

/* A discrete operation (slew/home) is active, from publication to completion. */
extern volatile bool motors_active_op;

/* Pending SlewAndTrack tracking intent (D17), established atomically with operation
 * admission and consumed by the coordinator after successful positioning.  Guarded by
 * motors_admission_lock. */
extern volatile bool  motors_slew_and_track_pending;
extern volatile float motors_slew_and_track_ra_dps;
extern volatile float motors_slew_and_track_dec_dps;

/* Spinlock guarding the published state (motors_state). */
extern portMUX_TYPE motors_state_lock;

/* Spinlock guarding request admission. */
extern portMUX_TYPE motors_admission_lock;

/* ── Admission ───────────────────────────────────────────────────────────── */

/* Close admission and drop the transient motion state (STOP entry). */
void motors_stop_begin(void);
/* Close admission unless a STOP already did. */
void motors_admission_close(void);
/* Reopen admission unless the motors are in ERROR. */
bool motors_admission_open(void);
/* Reopen admission unconditionally. */
void motors_admission_open_locked(void);

/* Admit a new motion: the gate must be open and, when `exclusive`, no discrete
 * operation may be active; optionally mark a discrete operation active.  Returns
 * false when refused. */
bool motors_motion_admit(bool exclusive, bool mark_active);

/* Admit a PulseGuide: only when no discrete operation and no MoveAxis session is
 * active, so the microstep resolution is never switched mid-operation. */
bool motors_guide_admit(void);

/* ── Direct motion functions ──────────────────────────────────────────────── */

/* Arm a PulseGuide correction on one axis.  Requires maintained tracking and no active
 * manual component on either axis (D28/§12); rejected with INVALID_STATE otherwise. */
MotorResultCode motors_motion_guide(int axis, float offset_dps, uint32_t duration_ms);

/* ── Unified continuous session ──────────────────────────────────────────── */

/* Internal continuous-motion configurations (MA10).  Fine and High are internal mechanical
 * configurations of the existing TRACKING state, not additional public mount states.  Each
 * pins a fixed MRES and a fixed effective velocity ceiling derived from the centralized
 * capability calculation; Fine uses StealthChop, High the hybrid chopper. */
typedef enum {
    CONTINUOUS_CONFIG_FINE = 0,     /* finest resolution, low-speed tracking   */
    CONTINUOUS_CONFIG_HIGH = 1,     /* high-speed continuous tracking (hybrid) */
} continuous_config_t;

/* The panel's startup policy for a new continuous session from REST.  Distinct from the
 * active configuration: the Fine policy may still start a High session when the initial
 * velocity exceeds Fine, while the High policy always starts High. */
typedef enum {
    CONTINUOUS_POLICY_FINE = 0,     /* start Fine if the initial velocity fits, else High */
    CONTINUOUS_POLICY_HIGH = 1,     /* always start High, whatever the initial velocity     */
} continuous_policy_t;

/* Select and apply the fixed configuration's resolution and chopper (StealthChop for Fine,
 * hybrid for High), apply the generator limits, and mark the session admitted with `config`.
 * `maintained` selects the D23 lifecycle.  The resolution and configuration are fixed for the
 * session; the authoritative base and manual components are reset.  The caller holds the
 * control mutex. */
bool motors_continuous_begin(bool maintained, continuous_config_t config);

/* Read-only observability (tests/diagnostics): the active continuous configuration, or -1
 * when no continuous session is admitted. */
int motors_continuous_config(void);

/* Set/read the continuous startup policy (Fine default).  A policy change never reconfigures
 * an active session — it only affects the next session started from REST. */
void motors_continuous_set_policy(continuous_policy_t policy);
int motors_continuous_policy(void);

#ifdef HOST_TEST
/* Host-test observability: the instantaneous executed continuous velocity (deg/s). */
float motors_exec_velocity_dps(int axis);
#endif

/* Admit a continuous session: wait for safe rest, select the fixed configuration resolution and
 * publish the complete initial candidate (base + manual) in one atomic step.  `maintained`
 * selects the D23 lifecycle.  The complete initial candidate is validated against the
 * selected configuration before any configuration or movement side effect, so an
 * ordinary rejected initial request leaves the motor configuration, movement state and
 * previously admitted components untouched.  Refused while another session or a discrete
 * operation is active.  The caller holds the control mutex. */
MotorResultCode motors_continuous_start(bool maintained,
                                        float base_ra, float base_dec,
                                        float manual_ra, float manual_dec,
                                        uint32_t operation_id);

/* Apply a continuous-session velocity candidate: signed base + signed manual per axis.
 * Refused outside an admitted session.  Validates the four reachable combinations
 * (B, B+M, B+P, B+M+P) against the active resolution before publishing the effective
 * velocity (base + manual).  A rejected candidate changes nothing; a publication failure
 * is a hardware fault. */
MotorResultCode motors_continuous_apply(float base_ra, float base_dec,
                                        float manual_ra, float manual_dec);

/* Update the base velocity preserving the admitted manual correction (D16). */
MotorResultCode motors_continuous_set_base(float base_ra, float base_dec);

/* Update the manual correction preserving the admitted base velocity (D16). */
MotorResultCode motors_continuous_set_manual(float manual_ra, float manual_dec);

/* Clear the admitted continuous-session components and end the session (STOP / fault /
 * session termination).  Acquires motors_state_lock. */
void motors_continuous_reset(void);

/* Clear the continuous-session components, assuming motors_state_lock is held.  Used by the
 * asynchronous fault path, which already holds motors_state_lock. */
void motors_continuous_reset_locked(void);

/* ── Renewable MoveAxis authorization (D24/D30) ──────────────────────────── */

/* Per-axis MoveAxis authorization.  `id` is the originating transaction id (0 = no
 * renewable authorization); `deadline_us` is the monotonic deadline (µs) after which the
 * authorization has expired.  Guarded by the control mutex. */
typedef struct {
    uint32_t id;
    int64_t deadline_us;
} motors_move_axis_auth_t;

/* Remove the manual component of every expired renewable authorization (called by the
 * coordinator).  Each axis is treated independently: only the expired axis's manual
 * component is removed; the other axis's manual and authorization, both base components and
 * any timed correction are preserved.  A nonzero manual component with no renewable
 * authorization (id == 0) is never treated as expired (E461).  Acquires the control mutex
 * internally. */
void motors_move_axis_expire_check(void);

/* Read-only authorization observability (tests/diagnostics); each acquires the control
 * mutex briefly. */
uint32_t motors_move_axis_auth_id(int axis);
int64_t motors_move_axis_auth_deadline(int axis);
#ifdef HOST_TEST
/* Host-test-only: mark one axis's renewable authorization as expired (deadline in the past). */
void motors_move_axis_auth_expire_now(int axis);
#endif

/* ── SlewAndTrack composite (D17) ─────────────────────────────────────────── */

/* Record a principal-operation termination reason (STOPPED/LIMIT/FAULT/COMPLETED), guarded by
 * motors_state_lock.  The first termination event owns the outcome: an ordinary non-FAULT
 * publication does not overwrite a FAULT that already invalidated the operation, and a later
 * safety observation does not rewrite an already-completed outcome (E478/E382). */
void motors_mark_termination_reason(motors_termination_reason_t reason);
/* Record a termination reason, assuming motors_state_lock is held (the fault path). */
void motors_mark_termination_reason_locked(motors_termination_reason_t reason);

/* ── STOP ────────────────────────────────────────────────────────────────── */

/* Stop the generator immediately and wake the coordinator. */
void motors_motion_stop(void);
/* Close admission, abort motion and wait for confirmed rest. */
MotorResultCode motors_stop_and_wait(void);

/* True when the STOP command should cancel with a controlled stop (a running finite slew or a
 * running rapid continuous velocity). */
bool motors_rapid_motion_active(void);
/* Install a controlled stop for rapid motion: a deceleration curve to zero on rapid axes, a direct
 * zero on fine axes, cancelling the operation objective.  Returns without waiting for rest; the
 * coordinator finalizes.  Returns false when any installation fails (a fault/ERROR already latched),
 * so the caller falls back to the immediate protective stop.  The caller holds the control mutex. */
bool motors_controlled_stop(void);

/* Bounded wait for the generator to reach mathematical and electrical rest. */
bool motors_wait_generator_rest(void);

/* ── Control ─────────────────────────────────────────────────────────────── */

/* Create the control mutex once. */
esp_err_t motors_control_init(void);
/* Acquire the control mutex; false if it was never created. */
bool motors_control_lock(void);
/* Release the control mutex. */
void motors_control_unlock(void);

/* Create the coordinator task. */
esp_err_t motors_motion_task_init(void);

/* ── Mechanical conversion ───────────────────────────────────────────────── */

/* Angular rate in deg/s to canonical steps per second. */
static inline double motors_dps_to_steps_per_s(double dps) {
    return dps * (double) MOTORS_AXIS_CANONICAL_MICROSTEPS
           * (double) mount_profile.gear_ratio
           / (double) mount_profile.full_step_deg;
}

/* ── Microstep resolution ────────────────────────────────────────────────── */

/* Canonical steps represented by one emitted pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void);

/* True when the physical STEP rate for `max_speed_dps` (deg/s) at `microsteps` stays
 * within the generator's normal pulse budget.  Double-precision so an admission boundary
 * comparison is never shifted by float rounding of a composed velocity.  The single
 * source of truth for the pulse-budget formula. */
bool motors_microsteps_fits(double max_speed_dps, uint16_t microsteps);

/* True when `microsteps` is a supported physical resolution: a power of two within the
 * motors range (MOTORS_MIN..MAX_MICROSTEPS) that divides the canonical unit, so every
 * emitted pulse advances an integer number of canonical steps.  Shared by the fixed-config
 * validation and the MA10 capability calculation. */
bool motors_mres_supported(uint16_t microsteps);

/* ── Pure mechanical-capability cores (parameterized by scale) ─────────────
 *
 * These share the pulse-budget and MRES computation between the admission check and the
 * effective-manual-capability query without touching the live `mount_profile`, so the host
 * tests can exercise synthetic profiles.  The production functions below delegate to them
 * with the real profile's scale. */

/* Steps per degree-per-second for an explicit mechanical scale. */
double motors_steps_per_dps(double gear_ratio, double full_step_deg);

/* Pulse-budget admission check for an explicit scale (the single source of truth for the
 * pulse-budget formula, multiplication form). */
bool motors_microsteps_fits_for(double max_speed_dps, double steps_per_dps,
                                uint16_t microsteps);

/* Pulse-budget velocity ceiling (deg/s) at `microsteps` for an explicit scale: the largest
 * |v| whose STEP rate fits the normal pulse budget, rounded conservatively (verified against
 * motors_microsteps_fits_for so it is always admissible).  0 for an invalid scale/resolution. */
double motors_pulse_budget_dps(double steps_per_dps, uint16_t microsteps);

/* Apply a microstep resolution to both drivers (no-op when already verified). */
bool motors_microsteps_apply(uint16_t microsteps);

/* Apply a chopper mode to both drivers (no-op when already verified). */
bool motors_chop_apply(TmcChopMode mode);

/* ── MA10 capability calculation ─────────────────────────────────────────── */

/* Which constraint limits a derived capability.  Deterministic tie-break: MECH
 * takes precedence over STEP, STEP over RPM — the more restrictive hardware
 * constraint wins when two limits coincide. */
typedef enum {
    MOTORS_LIMIT_RPM = 1,    /* configured motor RPM ceiling binds            */
    MOTORS_LIMIT_STEP = 2,   /* STEP-generation budget binds                 */
    MOTORS_LIMIT_MECH = 3,   /* independent mechanical restriction binds     */
} motors_limit_factor_t;

/* Derived effective capability of one configuration on one axis, from the MA10
 * physical parameters.  Computed in double, reported as float; rpm_eff is kept
 * double so the Fine/High ordering check is not shifted by float rounding. */
typedef struct {
    double rpm_eff;            /* effective motor RPM = min(config, STEP, mech) */
    float velocity_dps;        /* effective axis velocity (deg/s)              */
    float step_hz;             /* effective STEP frequency (Hz)                */
    float resolution_arcsec;   /* nominal angular resolution (arcsec/pulse)    */
    float budget_used;         /* step_hz / budget (0..1)                      */
    motors_limit_factor_t limiting_factor; /* which constraint binds          */
} motors_capability_t;

/* Compute the effective capability of a single configuration from the MA10 physical
 * parameters.  `v_mech_dps` is an independent mechanical velocity ceiling (deg/s):
 * `0` means "no restriction", a positive finite value is applicable, and a negative or
 * non-finite value is invalid input.  Returns false on invalid input (unsupported MRES,
 * non-positive/non-finite scale or ceiling, or an invalid mechanical restriction), leaving
 * *out untouched.  The reported velocity and STEP frequency are floats rounded
 * conservatively (never exceeding their ceiling), since a double-to-float cast can otherwise
 * round upward. */
bool motors_capability_compute(double full_step_deg, double gear_ratio,
                               uint16_t mres, double max_rpm,
                               double v_mech_dps, double step_budget_hz,
                               motors_capability_t *out);

/* Validate a MA10 Fine/High parameter tuple: supported resolutions, High not finer
 * than Fine, positive finite ceilings/threshold, and High effective capacity not below
 * Fine effective capacity.  Reuses motors_capability_compute. */
bool motors_fine_high_validate_for(uint16_t fine_mres, uint16_t high_mres,
                                   float fine_max_rpm, float high_max_rpm,
                                   float hybrid_threshold_rpm,
                                   double gear_ratio, double full_step_deg);

/* Validate the compiled profile's MA10 Fine/High parameters.  Read-only; not wired
 * into startup admission during CP1 (the parameters are experimental). */
bool motors_fine_high_validate(void);

/* Compute the hybrid chopper threshold (TPWMTHRS) from the profile's nominal hybrid
 * threshold RPM and full-step angle, using the nominal TMC2209 clock.  0 = invalid or
 * unrepresentable. */
uint32_t motors_hybrid_tpwmthrs(void);

/* ── Position ────────────────────────────────────────────────────────────── */

/* Convert degrees to a canonical microstep counter. */
static inline int64_t motors_deg_to_steps(float degrees) {
    int64_t steps;
    if (!motors_axis_deg_to_steps((double) degrees, &steps)) {
        return 0;
    }
    return steps;
}

/* Refresh the published position from the generator's authoritative counters. */
void motors_refresh_position(void);

/* ── Module-global state ─────────────────────────────────────────────────── */

extern MotorsState motors_state;

/* Latch a hardware fault and enter ERROR, logging the reason. */
void motors_enter_hardware_fault(const char *reason);
/* True while a hardware fault is latched. */
bool motors_has_hardware_fault(void);
/* Return to READY after a recoverable fault, when no hardware fault is latched. */
void motors_recover_to_ready(void);
/* Clear the latched hardware fault (host test harness only). */
void motors_reset_hardware_fault(void);
/* Mark the current ERROR as caused by power loss (recoverable). */
void motors_mark_power_fault(void);

extern TaskHandle_t motors_motion_task_handle;
