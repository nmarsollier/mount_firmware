#pragma once

#include "motors.h"

#include "motion/axis_units.h"

#include "motors_step_generator_hw.h"
#include "tmc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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

/* Tracking mode to restore when the active discrete operation completes. */
extern volatile TrackingMode motors_resume_tracking;

/* Pending SlewAndTrack tracking intent (D17), established atomically with operation
 * admission and consumed by the coordinator after successful positioning.  Guarded by
 * motors_admission_lock. */
extern volatile bool  motors_slew_and_track_pending;
extern volatile float motors_slew_and_track_ra_dps;
extern volatile float motors_slew_and_track_dec_dps;
extern volatile float motors_slew_and_track_max_dps;

/* MoveAxis continuous-move setpoint (signed deg/s). */
extern volatile float motors_move_axis_ra_dps;
extern volatile float motors_move_axis_dec_dps;

/* Manual-session state. */
extern volatile bool motors_manual_move;
extern TrackingMode motors_saved_tracking;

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

/* ── Direct motion functions (called by the producers) ───────────────────── */

/* Start a discrete operation (GoTo / relative / HOME): pause tracking, select
 * the resolution, plan and publish the primary finite trajectories.  Exact
 * positioning is completed afterwards by an internal fine correction at the
 * finest resolution.  Exclusive, and refused while admission is closed. */
MotorResultCode motors_motion_slew(float ra_target_deg, float dec_target_deg,
                                   float ra_speed, float dec_speed,
                                   bool relative, float ra_delta, float dec_delta);

/* Start or stop continuous tracking.  Refused while admission is closed or a
 * discrete operation is active. */
MotorResultCode motors_motion_tracking(TrackingMode mode);

/* Open a manual session (or update the active setpoint) and publish the velocity
 * to the generator.  Refused while admission is closed or a discrete operation
 * is active. */
MotorResultCode motors_motion_move_axis(float ra_speed, float dec_speed);

/* Single-axis MoveAxis update: atomically read-modify-write one setpoint while
 * preserving the other, then publish. */
MotorResultCode motors_motion_move_axis_rate(int axis, float rate);

/* Arm a PulseGuide correction on one axis.  Independent of the other axis and of
 * tracking.  Refused while admission is closed. */
MotorResultCode motors_motion_guide(int axis, float offset_dps, uint32_t duration_ms);

/* ── Unified continuous session ──────────────────────────────────────────── */

/* Select and apply the continuous-session resolution (from the dimensioning speed) and
 * StealthChop, apply the generator limits, and mark the session admitted.  `maintained`
 * selects the D23 lifecycle: a maintained session survives a temporary zero effective
 * velocity, a MoveAxis-initiated session ends once its last correction ends.  The
 * resolution is fixed for the session; the authoritative base and manual components are
 * reset.  The caller holds the control mutex. */
bool motors_continuous_begin(float max_expected_dps, bool maintained);

/* Admit a continuous session: validate the dimensioning input (a non-finite, negative or
 * infeasible value is rejected before any side effect), wait for safe rest, select the
 * resolution and publish the TRACKING state.  `maintained` selects the D23 lifecycle and
 * `manual_ra`/`manual_dec` is the initial manual correction (zero for a maintained session).
 * The complete initial candidate is validated against the dimensioning-selected resolution
 * before any configuration or movement side effect, so an ordinary rejected initial request
 * leaves the motor configuration, movement state and previously admitted components
 * untouched.  Refused while another session or a discrete operation is active.  The caller
 * holds the control mutex. */
MotorResultCode motors_continuous_start(float max_expected_dps, bool maintained,
                                        float manual_ra, float manual_dec);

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
 * session termination). */
void motors_continuous_reset(void);

/* ── Renewable MoveAxis authorization (D24/D30) ──────────────────────────── */

/* Per-axis MoveAxis authorization.  `id` is the originating transaction id (0 = no
 * renewable authorization); `deadline_us` is the monotonic deadline (µs) after which the
 * authorization has expired.  Guarded by the control mutex. */
typedef struct {
    uint32_t id;
    int64_t deadline_us;
} motors_move_axis_auth_t;

/* Establish or replace a renewable manual correction on one axis and its authorization,
 * atomically (E463).  A nonzero velocity requires a nonzero authorization id (E466); it
 * admits and publishes the manual component first, then establishes the authorization; a
 * rejected request leaves the previous manual components, authorizations, deadlines,
 * base/timed components, session and configuration untouched.  A zero velocity cancels the
 * correction and invalidates only that axis's authorization (safe ordering, E469),
 * preserving the other axis.  Acquires the control mutex internally. */
MotorResultCode motors_move_axis_authorize(int axis, float velocity_dps, uint32_t auth_id);

/* Renew one axis's authorization (D24/D30).  `auth_id == 0` is a no-operation returning
 * OK.  A nonzero id that does not match the admitted authorization, or whose deadline has
 * already elapsed (half-open validity interval), or while the motors are in ERROR, returns
 * INVALID_AUTHORIZATION and changes nothing.  A valid renewal sets a new absolute deadline
 * of `now + MOTORS_MOVE_AXIS_AUTH_MS` ms without republishing velocity, restarting motion
 * or changing MRES/chopper.  Acquires the control mutex internally. */
MotorResultCode motors_move_axis_renew(int axis, uint32_t auth_id);

/* Remove the manual component of every expired renewable authorization (called by the
 * coordinator).  Each axis is treated independently: only the expired axis's manual
 * component is removed; the other axis's manual and authorization, both base components and
 * any timed correction are preserved.  A nonzero manual component with no renewable
 * authorization (id == 0) is never treated as expired (E461).  Acquires the control mutex
 * internally. */
void motors_move_axis_expire_check(void);

/* Invalidate the renewable manual authorizations and remove only their associated manual
 * components, preserving unrelated manual components, authorized base tracking and timed
 * corrections (communication-session replacement).  When neither axis holds a renewable
 * authorization this is a no-operation (E467).  The firmware owns this invalidation; it
 * does not depend on a later gateway STOP.  Acquires the control mutex internally. */
void motors_invalidate_move_axis_authorizations(void);

/* Read-only authorization observability (tests/diagnostics); each acquires the control
 * mutex briefly. */
uint32_t motors_move_axis_auth_id(int axis);
int64_t motors_move_axis_auth_deadline(int axis);

/* ── SlewAndTrack composite (D17) ─────────────────────────────────────────── */

/* Principal-operation termination reason (D33/E375), internal; wire projection deferred. */
typedef enum {
    MOTORS_TERM_NONE = 0,
    MOTORS_TERM_COMPLETED,
    MOTORS_TERM_STOPPED,
    MOTORS_TERM_LIMIT,
    MOTORS_TERM_FAULT,
} motors_termination_reason_t;

/* Admit the complete SlewAndTrack operation: absolute mechanical destination (D14) plus the
 * explicitly requested maintained tracking parameters (D29).  Validates the finite
 * destination and the tracking candidate before any movement or configuration side effect,
 * runs the finite positioning, and — on successful definitive verification — establishes the
 * maintained tracking session locally (no gateway round trip).  A rejected request preserves
 * the previously admitted operation.  `operation_id` is the originating transaction id (D33),
 * distinct from a renewable MoveAxis authorization id.  Acquires the control mutex
 * internally. */
MotorResultCode motors_slew_and_track(float ra_axis_deg, float dec_axis_deg,
                                      float tracking_ra_dps, float tracking_dec_dps,
                                      float max_expected_dps, uint32_t operation_id);

/* Read-only lifecycle observability (tests/diagnostics); the lifecycle state is guarded by
 * motors_state_lock (E478). */
uint32_t motors_operation_id(void);
bool motors_positioning_completed(void);
motors_termination_reason_t motors_termination_reason(void);

/* Record a principal-operation termination reason (STOPPED/LIMIT/FAULT/COMPLETED), guarded by
 * motors_state_lock.  The first termination event owns the outcome: an ordinary non-FAULT
 * publication does not overwrite a FAULT that already invalidated the operation, and a later
 * safety observation does not rewrite an already-completed outcome (E478/E382). */
void motors_mark_termination_reason(motors_termination_reason_t reason);

/* ── MoveAxis session helpers ────────────────────────────────────────────── */

/* Record the MoveAxis setpoint and mark the manual session open. */
bool motors_manual_setpoint_under_lock(float ra_speed, float dec_speed);
/* Capture the tracking to restore and invalidate the manual session. */
void motors_manual_invalidate_locked(TrackingMode *restore);
/* Stop the manual session, confirm rest and restore tracking. */
MotorResultCode motors_manual_finish(TrackingMode restore);
/* Restore a saved tracking mode and wake the coordinator. */
void motors_tracking_restore(TrackingMode mode);

/* ── STOP ────────────────────────────────────────────────────────────────── */

/* Stop the generator immediately and wake the coordinator. */
void motors_motion_stop(void);
/* Close admission, abort motion and wait for confirmed rest. */
MotorResultCode motors_stop_and_wait(void);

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

/* Degrees per canonical microstep. */
static inline float motors_get_deg_per_microstep(void) {
    return (float) axis_deg_per_step();
}

/* Angular rate in deg/s to canonical steps per second. */
static inline double motors_dps_to_steps_per_s(double dps) {
    return dps * (double) AXIS_CANONICAL_MICROSTEPS
           * (double) mount_profile.gear_ratio
           / (double) mount_profile.full_step_deg;
}

/* ── Microstep resolution ────────────────────────────────────────────────── */

/* Canonical steps represented by one emitted pulse at the active resolution. */
uint32_t motors_steps_per_pulse(void);

/* Select the largest physical resolution whose STEP rate fits the generator's
 * normal pulse budget for `max_speed_dps` (deg/s).  Returns 0 when even the
 * minimum resolution is infeasible.  Pure and called outside the ISR. */
uint16_t motors_microsteps_select(float max_speed_dps);

/* True when the physical STEP rate for `max_speed_dps` (deg/s) at `microsteps` stays
 * within the generator's normal pulse budget.  Double-precision so an admission boundary
 * comparison is never shifted by float rounding of a composed velocity.  The single
 * source of truth for the pulse-budget formula, shared with motors_microsteps_select. */
bool motors_microsteps_fits(double max_speed_dps, uint16_t microsteps);

/* Apply a microstep resolution to both drivers (no-op when already verified). */
bool motors_microsteps_apply(uint16_t microsteps);

/* Apply a chopper mode to both drivers (no-op when already verified). */
bool motors_chop_apply(TmcChopMode mode);

/* ── Position ────────────────────────────────────────────────────────────── */

/* Convert degrees to a canonical microstep counter. */
static inline int64_t motors_deg_to_steps(float degrees) {
    int64_t steps;
    if (!axis_deg_to_steps((double) degrees, &steps)) {
        return 0;
    }
    return steps;
}

/* Refresh the published position from the generator's authoritative counters. */
void motors_refresh_position(void);

/* ── Limits validation ───────────────────────────────────────────────────── */

/* True when `value` is within the RA operational limits. */
bool motors_is_valid_ra(float value);
/* True when `value` is within the DEC operational limits. */
bool motors_is_valid_dec(float value);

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

/* Angular speed on RA for a tracking mode. */
float motors_get_tracking_speed(TrackingMode mode);

extern TaskHandle_t motors_motion_task_handle;
