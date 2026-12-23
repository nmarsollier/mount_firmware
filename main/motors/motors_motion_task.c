/* Motors - motors_motion_task.c
 *
 * Motion entry points + the coordinator that closes each operation.
 *
 * The producer requests — go-to / home, tracking, MoveAxis and PulseGuide — land
 * here as direct functions that validate the request and publish the motion to
 * the GPTimer generator, which executes it autonomously.  A single coordinator
 * task owns the transitions back to a stable state: it finishes finite moves,
 * restores tracking, parks expired standalone guides and surfaces generator
 * faults.
 */

#include "motors_internal.h"

#include <math.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* =========================================================================
 * Constants and internal state
 * ========================================================================= */

static const char *TAG = "MOTORS_MOTION_TASK";

#define MOTION_TASK_STACK_WORDS 4096
#define MOTION_TASK_PRIORITY    23

/* Coordinator cadence when no notification arrives (guide expiry, rest). */
#define MOTION_COORDINATOR_POLL_MS 50
/* Conservative estimate of the maximum coordinator latency (s), used only for the preventive
 * braking margin.  Not a proven worst-case guarantee. */
#define CONTINUOUS_BRAKE_LATENCY_US 500000

/* Bounded window to confirm rest before publishing READY/PARKED/STOP. */
#define MOTION_REST_TIMEOUT_MS 200

TaskHandle_t motors_motion_task_handle = NULL;

/* TEMPORARY: wall-clock (µs) when the generator was last seen running; 0 while at
 * rest.  Used only by the stuck diagnostic. */
static int64_t s_running_since_us = 0;

/* Admitted continuous-session components.  Guarded by motors_state_lock so the asynchronous
 * fault path (which holds motors_state_lock, not the control mutex) can clear them atomically
 * with the ERROR latch, and so the STATE snapshot can read them coherently (E483). */
static float s_base_ra_dps, s_base_dec_dps;      /* admitted base velocities (deg/s) */
static float s_manual_ra_dps, s_manual_dec_dps;  /* admitted manual corrections (deg/s) */
static bool  s_continuous_active;                 /* a continuous session is admitted */
static bool  s_tracking_maintained;             /* D23: true = maintained, false = MoveAxis-initiated */
/* A pending mechanical-configuration switch: NONE while idle, else the target configuration to
 * switch to once the generator reaches rest.  FINE/HIGH alias CONTINUOUS_CONFIG_*. */
typedef enum {
    CONTINUOUS_TRANSITION_NONE = -1,
    CONTINUOUS_TRANSITION_FINE = CONTINUOUS_CONFIG_FINE,
    CONTINUOUS_TRANSITION_HIGH = CONTINUOUS_CONFIG_HIGH,
} continuous_transition_t;

static continuous_config_t s_active_motion_config;   /* verified physical configuration of the session */
static continuous_config_t s_tracking_motion_config = CONTINUOUS_CONFIG_FINE;  /* preceding tracking configuration (restore target) */
static continuous_transition_t s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;      /* pending switch target (NONE = idle) */
static continuous_policy_t s_continuous_policy = CONTINUOUS_POLICY_FINE;  /* startup policy (Fine default) */
static float s_ra_limited_target_dps, s_dec_limited_target_dps;   /* limited target velocity (saturated B+M) */
static bool  s_tracking_stop_in_progress;               /* a controlled session stop is in progress */
static bool  s_stop_requested;                    /* the STOP command requested a controlled stop */
/* Pending SlewAndTrack tracking intent (D17), established atomically with operation
 * admission and consumed by the coordinator after successful positioning.  Guarded by
 * motors_state_lock. */
static bool  s_slew_and_track_pending;
static float s_slew_and_track_ra_dps;
static float s_slew_and_track_dec_dps;
static bool  s_slew_fine_correction_pending;                      /* a residual Fine correction is pending after the High move */
static bool  s_slew_fine_correction_active;                       /* the residual Fine correction is currently executing */
static int64_t s_ra_slew_fine_destination_steps;                    /* definitive Fine-representable RA destination (invariant) */
static int64_t s_dec_slew_fine_destination_steps;                   /* definitive Fine-representable DEC destination (invariant) */

/* Renewable MoveAxis authorization (D24/D30), per axis.  Guarded by motors_state_lock, like
 * the admitted manual components.  `id == 0` means no renewable authorization. */
static motors_move_axis_auth_t s_move_axis_authorizations[2];         /* [AXIS_RA], [AXIS_DEC] */

/* Principal operation lifecycle (D33/E375), internal; wire projection deferred to MOUNT v3.
 * Guarded by motors_state_lock (E478), matching the asynchronous fault path's lock. */
static uint32_t s_operation_id;
static bool     s_positioning_completed;
static motors_termination_reason_t s_termination_reason;

/* PCNT01 measurement epoch: a monotonic counter bumped on any change to the continuous-session
 * components that the step-check diagnostic's validity predicate depends on (guide arm/expiry,
 * manual/base velocity changes).  Guarded by motors_state_lock, like the components it mirrors. */
static uint32_t s_measurement_epoch;

/* Bump the measurement epoch (assumes motors_state_lock is held). */
static void motors_measurement_epoch_bump_locked(void) {
    s_measurement_epoch++;
}

/* =========================================================================
 * Common motion helpers
 * ========================================================================= */

/* True when both axes are mathematically and electrically stopped. */
static bool generator_at_rest(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshot(AXIS_RA, &ra);
    gen_hw_axis_snapshot(AXIS_DEC, &dec);
    return !ra.running && !dec.running && !ra.pulse_high && !dec.pulse_high;
}

/* Wait (bounded) until the generator confirms both axes are at rest. */
bool motors_wait_generator_rest(void) {
    for (int i = 0; i < MOTION_REST_TIMEOUT_MS; i++) {
        if (generator_at_rest()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return false;
}

/* True when the mount is already in ERROR, so a rejection caused by a concurrent
 * fault is not escalated into a hardware fault. */
static bool mount_is_in_error(void) {
    bool error;
    portENTER_CRITICAL(&motors_state_lock);
    error = motors_status_is_error(motors_state.status);
    portEXIT_CRITICAL(&motors_state_lock);
    return error;
}

/* Load the configured axis limits into the generator. */
static void apply_generator_limits(void) {
    gen_hw_set_limits(AXIS_RA,
                      motors_deg_to_steps(motors_state.limits.ra_min),
                      motors_deg_to_steps(motors_state.limits.ra_max));
    gen_hw_set_limits(AXIS_DEC,
                      motors_deg_to_steps(motors_state.limits.dec_min),
                      motors_deg_to_steps(motors_state.limits.dec_max));
}

/* True when `value` is within the RA operational limits.  Reads the min/max
 * pair coherently, matching the locked writer in motors_limits.c. */
static bool motors_is_valid_ra(float value) {
    float ra_min, ra_max;
    portENTER_CRITICAL(&motors_state_lock);
    ra_min = motors_state.limits.ra_min;
    ra_max = motors_state.limits.ra_max;
    portEXIT_CRITICAL(&motors_state_lock);
    return value >= ra_min && value <= ra_max;
}

/* True when `value` is within the DEC operational limits. */
static bool motors_is_valid_dec(float value) {
    float dec_min, dec_max;
    portENTER_CRITICAL(&motors_state_lock);
    dec_min = motors_state.limits.dec_min;
    dec_max = motors_state.limits.dec_max;
    portEXIT_CRITICAL(&motors_state_lock);
    return value >= dec_min && value <= dec_max;
}

static int64_t round_to_multiple(int64_t v, int64_t m) {
    if (m <= 1) {
        return v;
    }
    int64_t mag = (v < 0) ? -v : v;
    int64_t q = mag / m;
    if ((mag % m) * 2 >= m) {
        q++;
    }
    int64_t res = q * m;
    return (v < 0) ? -res : res;
}

/* Snap a requested distance onto the active step grid, keeping the destination
 * inside the axis limits. */
static int64_t reachable_distance(int64_t distance, int64_t quantum,
                                  int64_t lo, int64_t hi, int64_t start) {
    if (quantum <= 1) {
        return distance;
    }
    int64_t snapped = round_to_multiple(distance, quantum);
    int64_t dest = start + snapped;
    if (dest > hi) {
        snapped = ((hi - start) / quantum) * quantum;
    } else if (dest < lo) {
        snapped = -(((start - lo) / quantum) * quantum);
    }
    return snapped;
}

/* Quantize a candidate PulseGuide velocity (deg/s) to Q28.36 steps/tick and return its
 * exact double deg/s, so the D22 admission uses the same velocity the generator will
 * execute (no float rounding at the pulse-budget boundary).  Returns false for non-finite
 * or unrepresentable input. */
static bool guide_quantize(float offset_dps, int64_t *guide_d1_out, double *timed_dps_out) {
    double h = gen_hw_tick_period();
    int64_t d1;
    if (!curve_q_from_double(motors_dps_to_steps_per_s((double) offset_dps) * h, &d1)) {
        return false;
    }
    *guide_d1_out = d1;
    *timed_dps_out = curve_q_to_double(d1) / h * motors_axis_deg_per_step();
    return true;
}

/* Plan a finite slew trajectory for one axis (no load, no budget check).  Zero
 * distance yields an empty trajectory (count == 0). */
static bool plan_finite_axis(int64_t distance, float v_max_dps,
                             curve_trajectory_t *traj) {
    traj->count = 0;
    if (distance == 0) {
        return true;
    }
    if (!motors_positive_finite(v_max_dps)) {
        return false;
    }
    /* Symmetric acceleration derived centrally from the effective maximum MoveAxis velocity and
     * the transition time (the single acceleration authority), shared by finite and continuous
     * motion. */
    const double accel = (double) motors_accel_dps2();
    if (accel <= 0.0) {
        return false;
    }
    double h = gen_hw_tick_period();
    return curve_plan_finite(distance,
                             motors_dps_to_steps_per_s(v_max_dps),
                             motors_dps_to_steps_per_s(accel),
                             motors_dps_to_steps_per_s(accel),
                             h, traj);
}

/* Peak pulse rate (Hz) of a planned trajectory at `quantum`; 0 for an empty one. */
static double trajectory_peak_step_hz(const curve_trajectory_t *traj, uint32_t quantum) {
    if (traj->count == 0) {
        return 0.0;
    }
    return curve_q_to_double(traj->v_peak_d1) / (gen_hw_tick_period() * (double) quantum);
}

/* Plan both axes of a finite move at `v_cap_dps` and validate the peak STEP frequency at
 * `quantum`.  Each axis's distance may be zero (a stationary axis yields an empty trajectory, so
 * `trajectory_peak_step_hz` reads a well-defined value).  Returns false on any planning or frequency failure;
 * the caller owns the error contract. */
static bool plan_and_validate_finite_motion(uint32_t quantum, float v_cap_dps,
                                 int64_t ra_distance, int64_t dec_distance,
                                 curve_trajectory_t *ra_traj, curve_trajectory_t *dec_traj) {
    if (!plan_finite_axis(ra_distance, v_cap_dps, ra_traj)
        || !plan_finite_axis(dec_distance, v_cap_dps, dec_traj)) {
        return false;
    }
    return trajectory_peak_step_hz(ra_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ
           && trajectory_peak_step_hz(dec_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ;
}

/* =========================================================================
 * Operation lifecycle
 * ========================================================================= */

/* Establish the principal operation identity and reset the positioning outcome (D33/E375),
 * assuming motors_state_lock is held.  All three lifecycle fields always describe the same
 * (newly admitted) operation: operation_id is written, positioning_completed is cleared, and the
 * termination outcome is FAULT when ERROR was already latched (an admitted-then-faulted
 * operation) or NONE otherwise (a clean admission). */
static void lifecycle_set_operation_locked(uint32_t operation_id) {
    s_operation_id = operation_id;
    s_positioning_completed = false;
    s_termination_reason = motors_status_is_error(motors_state.status)
                           ? MOTORS_TERM_FAULT : MOTORS_TERM_NONE;
}

/* Establish the principal operation identity and reset the positioning outcome (D33/E375),
 * under motors_state_lock.  A rejected admission never calls this. */
static void lifecycle_set_operation(uint32_t operation_id) {
    portENTER_CRITICAL(&motors_state_lock);
    lifecycle_set_operation_locked(operation_id);
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Mark the finite positioning phase completed, under motors_state_lock (E478). */
static void lifecycle_mark_positioning_completed(void) {
    portENTER_CRITICAL(&motors_state_lock);
    s_positioning_completed = true;
    portEXIT_CRITICAL(&motors_state_lock);
}

/* True while a finite positioning operation is active (admitted and not yet cancelled by a
 * stop or completed), assuming motors_state_lock is held.  A finite positioning is SLEWING
 * and not in a controlled stop (s_stop_requested). */
static bool finite_positioning_active_locked(void) {
    return motors_state.status == MOTORS_STATUS_SLEWING
           && !s_stop_requested;
}

/* Clear the pending SlewAndTrack intent, assuming motors_state_lock is held. */
void motors_slew_and_track_clear_locked(void) {
    s_slew_and_track_pending = false;
    s_slew_and_track_ra_dps = 0.0f;
    s_slew_and_track_dec_dps = 0.0f;
}

/* =========================================================================
 * Mechanical configuration
 * ========================================================================= */

/* MRES of a continuous configuration. */
static uint16_t continuous_config_mres(continuous_config_t config) {
    return config == CONTINUOUS_CONFIG_FINE
           ? mount_profile.fine_mres : mount_profile.high_mres;
}

static bool apply_motion_configuration(continuous_config_t config) {
    const uint16_t mres = continuous_config_mres(config);
    const uint16_t active = tmc2209_get_microsteps();

    if (active == 0) {
        motors_enter_hardware_fault("TMC resolution unverified");
        return false;
    }

    if (active != mres && tmc2209_set_microsteps(mres) != ESP_OK) {
        motors_enter_hardware_fault("Microstep switch failed");
        return false;
    }

    return motors_chop_apply(config == CONTINUOUS_CONFIG_FINE
                             ? TMC_CHOP_STEALTH
                             : TMC_CHOP_HYBRID);
}

static float continuous_config_ceiling(continuous_config_t config) {
    return config == CONTINUOUS_CONFIG_FINE
        ? motors_fine_max_velocity_dps()
        : motors_high_max_velocity_dps();
}

/* The configuration new motion is validated/saturated against: the pending switch target while a
 * transition is in flight, else the verified physical configuration.  Reads both fields under the
 * state lock (the asynchronous fault reset clears them together). */
static continuous_config_t continuous_admission_config(void) {
    continuous_config_t admission;
    portENTER_CRITICAL(&motors_state_lock);
    admission = (s_pending_motion_config == CONTINUOUS_TRANSITION_NONE)
                ? s_active_motion_config
                : (continuous_config_t) s_pending_motion_config;
    portEXIT_CRITICAL(&motors_state_lock);
    return admission;
}

/* =========================================================================
 * Velocity execution and preventive braking
 * ========================================================================= */

/* Rapid motion — the SpreadCycle speed regime, i.e. |velocity| above the nominal hybrid
 * threshold — uses a planned velocity-transition curve (accel, decel, reversal, controlled
 * stop).  Ordinary motion entirely within the StealthChop regime (fine tracking, fine
 * MoveAxis) uses a direct velocity update.  The instantaneous velocity is read from the
 * generator, so a hot replacement continues from the current velocity without stopping.
 */

/* Axis velocity (deg/s) at the nominal hybrid chopper threshold — the reference separating the
 * StealthChop (fine) and SpreadCycle (rapid) speed regimes.  Derived from the profile's
 * hybrid_threshold_rpm, never from an instantaneous chopper read or a new parameter. */
static double continuous_rapid_threshold_dps(void) {
    return MOTORS_DPS_PER_RPM * (double) mount_profile.hybrid_threshold_rpm
           / (double) mount_profile.gear_ratio;
}

/* Axis acceleration magnitude (deg/s^2), derived centrally from the effective maximum MoveAxis
 * velocity and the configured transition time. */
static double continuous_accel_dps2(void) {
    return (double) motors_accel_dps2();
}

/* Signed velocity (deg/s) to Q steps/tick. */
static bool continuous_velocity_to_d1(double dps, int64_t *d1) {
    return curve_q_from_double(motors_dps_to_steps_per_s(dps) * gen_hw_tick_period(), d1);
}

/* Second difference magnitude (Q steps/tick^2) for the profile acceleration. */
static bool continuous_accel_d2_mag(int64_t *d2_mag) {
    const double h = gen_hw_tick_period();
    return curve_q_from_double(motors_dps_to_steps_per_s(continuous_accel_dps2()) * h * h,
                               d2_mag);
}

/* A Q velocity (steps/tick) to deg/s. */
static double continuous_d1_to_dps(int64_t d1) {
    if (d1 == 0) {
        return 0.0;
    }
    return curve_q_to_double(d1) / gen_hw_tick_period() * motors_axis_deg_per_step();
}

/* Signed active timed-correction velocity (deg/s) from a snapshot; 0 when inactive.
 * Double-precision so the D22 admission never loses Q28.36 resolution at the
 * pulse-budget boundary. */
static double axis_guide_velocity_dps(const gen_axis_snapshot_t *snap) {
    if (snap->guide_d1 == 0) {
        return 0.0;
    }
    double steps_per_s = curve_q_to_double(snap->guide_d1) / gen_hw_tick_period();
    return steps_per_s * motors_axis_deg_per_step();
}

/* Instantaneous base velocity (deg/s) of one axis, from its generator snapshot (0 at rest),
 * recovered with the finite-difference half-acceleration term (velocity = d1 - d2/2). */
static double axis_executed_velocity_dps(const gen_axis_snapshot_t *snap) {
    return continuous_d1_to_dps(snap->d1 - snap->d2 / 2);
}

/* Clamp the velocity target so ordinary deceleration can stop within the remaining distance to
 * the operational limit in the direction of travel, minus a conservative stopping margin (future
 * control latency + pulse quantization), accounting for an admitted timed guide correction.  The
 * generator's final limit clamp remains the authoritative hard protection.  Applied to the TARGET
 * before publication, so the transition's terminal velocity is already braking-limited. */
static double limit_velocity_for_braking(int axis, double target_dps, double exec_dps, double accel_dps2) {
    if (accel_dps2 <= 0.0) {
        return target_dps;
    }
    gen_axis_snapshot_t snap;
    if (!gen_hw_axis_snapshot(axis, &snap)) {
        return target_dps;
    }
    double guide_dps = 0.0;
    if (snap.guide_active) {
        guide_dps = curve_q_to_double(snap.guide_d1) / gen_hw_tick_period()
                    * motors_axis_deg_per_step();
    }
    const double composed = target_dps + guide_dps;
    /* The actual composed motion (executed B+M plus the admitted guide) drives the braking
     * direction and the latency margin.  At rest the imminent motion direction is the target's —
     * a startup toward a nearby limit must still brake. */
    double motion = exec_dps + guide_dps;
    if (motion == 0.0) {
        motion = target_dps + guide_dps;
    }
    if (motion == 0.0) {
        return target_dps;
    }
    const double executed_deg = motors_axis_steps_to_deg(snap.executed);
    const double limit_deg = (motion > 0.0)
        ? (axis == AXIS_RA ? (double) motors_state.limits.ra_max
                           : (double) motors_state.limits.dec_max)
        : (axis == AXIS_RA ? (double) motors_state.limits.ra_min
                           : (double) motors_state.limits.dec_min);
    const double remaining_deg = (motion > 0.0)
        ? limit_deg - executed_deg : executed_deg - limit_deg;
    /* Conservative future-control-latency margin: a fixed latency estimate plus one pulse quantum. */
    const double latency_s = (double) CONTINUOUS_BRAKE_LATENCY_US / 1e6;
    const double deg_per_pulse = motors_axis_deg_per_step() * (double) motors_steps_per_pulse();
    const double margin_deg = fabs(motion) * latency_s + deg_per_pulse;
    const double effective = remaining_deg - margin_deg;
    if (effective <= 0.0) {
        return -guide_dps;   /* clamp the composed velocity to zero */
    }
    const double v_brake = sqrt(2.0 * accel_dps2 * effective);
    if (fabs(composed) <= v_brake) {
        return target_dps;
    }
    return (composed > 0.0 ? 1.0 : -1.0) * v_brake - guide_dps;
}

/* Publish one axis's continuous velocity: plan and install a transition curve when the motion is
 * rapid (the instantaneous or target velocity exceeds the hybrid threshold), else a direct
 * velocity update.  The instantaneous velocity is read from the generator, so a hot replacement
 * (startup, accel, decel, reversal, controlled stop, or replacing an active transition) continues
 * from the current velocity without stopping or reinitializing the generator.  Preventive braking
 * clamps the target before publication so ordinary deceleration can stop within the limits. */
static bool publish_axis_velocity(int axis, double target_dps) {
    gen_axis_snapshot_t snap;
    gen_hw_axis_snapshot(axis, &snap);
    const double v0_dps = axis_executed_velocity_dps(&snap);
    const double accel = continuous_accel_dps2();
    const double threshold = continuous_rapid_threshold_dps();
    const double braked = limit_velocity_for_braking(axis, target_dps, v0_dps, accel);

    /* Reflect the braking-limited target so STATE's limited-target velocity is the actual target the
     * transition is moving toward, not the pre-braking saturation target. */
    portENTER_CRITICAL(&motors_state_lock);
    if (axis == AXIS_RA) {
        s_ra_limited_target_dps = (float) braked;
    } else {
        s_dec_limited_target_dps = (float) braked;
    }
    portEXIT_CRITICAL(&motors_state_lock);

    const double h = gen_hw_tick_period();
    const uint32_t quantum = motors_steps_per_pulse();
    const bool rapid = fabs(v0_dps) > threshold || fabs(braked) > threshold;
    if (!rapid) {
        return gen_hw_load_velocity(axis, motors_dps_to_steps_per_s(braked), h, quantum);
    }

    int64_t v1_d1, d2_mag;
    if (!continuous_velocity_to_d1(braked, &v1_d1)
        || !continuous_accel_d2_mag(&d2_mag)) {
        return false;
    }
    /* Plan + install atomically inside the generator lock, from the instantaneous velocity, so the
     * replacement curve is continuous with the captured execution state. */
    return gen_hw_transition_to(axis, v1_d1, d2_mag, quantum);
}

/* Publish a single controlled deceleration to rest on both axes, then record the pending
 * configuration switch.  The coordinator applies the MRES/chopper change once the generator
 * confirms rest and then re-publishes the preserved base + manual components.  Returns without
 * waiting for rest (no blocking wait for the deceleration curve).  Control mutex held. */
static bool request_motion_config_switch(continuous_config_t target) {
    for (int axis = 0; axis < 2; axis++) {
        if (!publish_axis_velocity(axis, 0.0)) {
            if (!mount_is_in_error()) {
                motors_enter_hardware_fault("transition stop failed");
            }
            return false;
        }
    }
    portENTER_CRITICAL(&motors_state_lock);
    s_pending_motion_config = (continuous_transition_t) target;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

/* True when both axes have no remaining continuous motion: stopped, or running at zero
 * instantaneous velocity with no recoverable pending displacement.  A nonzero velocity (including
 * an unfinished stopping curve) keeps the predicate false. */
static bool axis_motion_done(const gen_axis_snapshot_t *snap) {
    if (!snap->running) {
        return true;
    }
    const int64_t velocity = snap->d1 - snap->d2 / 2;
    return velocity == 0
        && snap->pending_q < (int64_t) snap->quantum * CURVE_Q_ONE;
}

static bool generator_motion_done(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshots(&ra, &dec);
    return axis_motion_done(&ra) && axis_motion_done(&dec);
}

/* True when the STOP command should cancel with a controlled stop rather than the immediate
 * barrier: a running finite slew (its planned velocity is the High capability, i.e. rapid), or a running
 * rapid (SpreadCycle-regime) continuous velocity. */
bool motors_rapid_motion_active(void) {
    bool slewing;
    portENTER_CRITICAL(&motors_state_lock);
    slewing = (motors_state.status == MOTORS_STATUS_SLEWING);
    portEXIT_CRITICAL(&motors_state_lock);
    if (slewing) {
        return true;
    }
    const double threshold = continuous_rapid_threshold_dps();
    for (int axis = 0; axis < 2; axis++) {
        gen_axis_snapshot_t snap;
        gen_hw_axis_snapshot(axis, &snap);
        if (snap.running && fabs(axis_executed_velocity_dps(&snap)) > threshold) {
            return true;
        }
    }
    return false;
}

/* Install a controlled stop (the STOP command for rapid motion): a deceleration curve to zero on
 * every rapid axis and a direct zero velocity on fine axes, cancelling the active-operation
 * objective and marking the stop requested so the coordinator finalizes once the curves complete.
 * Returns without waiting for physical rest.  Returns false when any installation fails (a fault or
 * ERROR already latched) so the caller can fall back to the immediate protective stop.  The caller
 * holds the control mutex. */
bool motors_controlled_stop(void) {
    bool ok = true;
    const double threshold = continuous_rapid_threshold_dps();
    for (int axis = 0; axis < 2; axis++) {
        gen_axis_snapshot_t snap;
        gen_hw_axis_snapshot(axis, &snap);
        if (!snap.running) {
            continue;
        }
        if (fabs(axis_executed_velocity_dps(&snap)) > threshold) {
            int64_t d2_mag;
            if (continuous_accel_d2_mag(&d2_mag)) {
                ok = gen_hw_transition_to(axis, 0, d2_mag, motors_steps_per_pulse()) && ok;
            } else {
                ok = false;
            }
        } else {
            ok = gen_hw_load_velocity(axis, 0.0, gen_hw_tick_period(), motors_steps_per_pulse())
                 && ok;
        }
    }
    if (!ok) {
        return false;
    }
    portENTER_CRITICAL(&motors_state_lock);
    motors_slew_and_track_clear_locked();
    s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
    s_stop_requested = true;
    /* The controlled stop's terminal velocity is zero: clear the reported limited target so STATE
     * never shows the superseded target while the stopping trajectory executes. */
    s_ra_limited_target_dps = 0.0f;
    s_dec_limited_target_dps = 0.0f;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

/* Preventive braking throughout open-ended rapid motion: when an axis is running an open-ended
 * rapid velocity (no curve) and its braking distance v²/(2a) no longer fits within the remaining
 * operational-limit margin, install a braking curve to the braking-limited velocity.  Runs on the
 * coordinator cadence, so a constant rapid velocity approaching a limit is braked even without a
 * new velocity command.  This reuses the curve planner — it does not restore the incremental
 * limiter. */
static void continuous_braking_check(void) {
    if (!motors_control_lock()) {
        return;
    }
    const double accel = continuous_accel_dps2();
    const double threshold = continuous_rapid_threshold_dps();
    if (accel > 0.0) {
        for (int axis = 0; axis < 2; axis++) {
            gen_axis_snapshot_t snap;
            gen_hw_axis_snapshot(axis, &snap);
            /* Skip destination-constrained Slew trajectories (they plan their own deceleration),
             * but include open-ended motion and velocity-transition curves, so a rapid
             * acceleration toward a limit is braked and an admitted braking curve keeps being
             * monitored throughout its execution. */
            if (!snap.running || (snap.finite && !snap.transition)) {
                continue;
            }
            const double v_dps = axis_executed_velocity_dps(&snap);
            if (fabs(v_dps) <= threshold) {
                continue;   /* fine motion is excluded from transition planning */
            }
            /* The velocity to limit is the current velocity for open-ended motion, or the
             * transition's terminal velocity (a stop transition's terminal is 0 and is never
             * re-braked). */
            const double target_dps = snap.transition
                ? continuous_d1_to_dps(snap.transition_d1) : v_dps;
            const double braked = limit_velocity_for_braking(axis, target_dps, v_dps, accel);
            if (fabs(braked) < fabs(target_dps)) {
                int64_t v1_d1, d2_mag;
                if (continuous_velocity_to_d1(braked, &v1_d1)
                    && continuous_accel_d2_mag(&d2_mag)
                    && gen_hw_transition_to(axis, v1_d1, d2_mag, motors_steps_per_pulse())) {
                    /* Reflect the braking-limited target so STATE reports the actual target. */
                    portENTER_CRITICAL(&motors_state_lock);
                    if (axis == AXIS_RA) {
                        s_ra_limited_target_dps = (float) braked;
                    } else {
                        s_dec_limited_target_dps = (float) braked;
                    }
                    portEXIT_CRITICAL(&motors_state_lock);
                }
            }
        }
    }
    motors_control_unlock();
}

/* =========================================================================
 * Continuous motion session
 * ========================================================================= */

/* Saturate a requested manual velocity to the available composition capacity of the active
 * configuration (D-MA09-01): M_applied = clamp(M_requested, -L - B, L - B).  The magnitude is
 * never increased beyond the request; the result is zero only when the requested direction has
 * no remaining capacity (B is at the ceiling in that direction).
 *
 * The interval bounds are computed in double so the returned float stays inside the admissible
 * interval when the double-precision composition validator re-evaluates base + manual (R02): the
 * float cast may round outward, so the result is walked back with nextafterf to the nearest
 * representable value inside the interval. */
static float clamp_manual_velocity(float requested, float base, float ceiling) {
    const double lo = -(double) ceiling - (double) base;
    const double hi = (double) ceiling - (double) base;

    if ((double) requested < lo) {
        float m = (float) lo;
        while ((double) m < lo) {
            m = nextafterf(m, INFINITY);
        }
        return m;
    }
    if ((double) requested > hi) {
        float m = (float) hi;
        while ((double) m > hi) {
            m = nextafterf(m, -INFINITY);
        }
        return m;
    }
    return requested;
}

/* True when the four reachable combinations (B, B+M, B+P, B+M+P) all fit the given
 * resolution's pulse budget and stay within `ceiling`, using actual signed velocities (no
 * sum-of-absolute-values).  The sums are computed in double so a boundary combination is not
 * rounded through a float into an unsafe acceptance. */
static bool continuous_combinations_fit(float base, float manual, double timed,
                                        uint16_t mres, float ceiling) {
    if (mres == 0) {
        return false;
    }
    const double b = (double) base;
    const double m = (double) manual;
    const double combos[4] = {
        b,
        b + m,
        b + timed,
        b + m + timed,
    };
    for (int i = 0; i < 4; i++) {
        /* Active configuration velocity ceiling (E488): every combination's absolute
         * velocity must not exceed the selected configuration's ceiling, independently of
         * the pulse budget. */
        if (fabs(combos[i]) > (double) ceiling) {
            return false;
        }
        if (!motors_microsteps_fits(fabs(combos[i]), mres)) {
            return false;
        }
    }
    return true;
}

/* True when a (base, manual, zero-timed) candidate fits a configuration on both axes.  The
 * timed component is always zero before a session is established. */
static bool continuous_candidate_fits(float base_ra, float base_dec,
                                      float manual_ra, float manual_dec,
                                      continuous_config_t config) {
    const uint16_t mres = continuous_config_mres(config);
    const float ceiling = continuous_config_ceiling(config);
    return continuous_combinations_fit(base_ra, manual_ra, 0.0, mres, ceiling)
           && continuous_combinations_fit(base_dec, manual_dec, 0.0, mres, ceiling);
}

/* True when the candidate fits the configuration at BOTH the target velocity (base+manual) and
 * the instantaneous executed velocity (the ramp may still be between them), so an admissible
 * update or guide never lets the composed velocity exceed the ceiling during acceleration or
 * deceleration. */
static bool continuous_reachable_fits(float base, float manual, double timed,
                                      uint16_t mres, float ceiling, double exec) {
    return continuous_combinations_fit(base, manual, timed, mres, ceiling)
           && continuous_combinations_fit((float) exec, 0.0f, timed, mres, ceiling);
}

/* ── Unified continuous session ────────────────────────────────────────────
 *
 * One continuous-motion mechanism per axis composing signed base, manual and timed
 * velocities: effective = base + manual, with the timed correction owned by the generator
 * (guide).  MRES and chopper are fixed while a velocity is running and change only through an
 * explicit configuration switch at rest; hot base/manual updates only re-publish the effective
 * velocity (D15/D16/D22/D29).
 *
 * The motors layer retains the authoritative admitted base and manual components so each
 * can be updated independently without replacing the other.
 */

bool motors_continuous_begin(bool maintained, continuous_config_t config) {
    /* Apply the selected configuration's resolution and chopper mode (the startup validation
     * guarantees both resolutions are supported). */
    if (!apply_motion_configuration(config)) {
        return false;
    }
    apply_generator_limits();
    /* Session admission resets the authoritative components and marks the session (E483: the
     * components are guarded by motors_state_lock, and the ERROR check is atomic with the
     * establishment so a session is never admitted under a latched ERROR). */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    s_base_ra_dps = 0.0f;
    s_base_dec_dps = 0.0f;
    s_manual_ra_dps = 0.0f;
    s_manual_dec_dps = 0.0f;
    s_continuous_active = true;
    s_tracking_maintained = maintained;
    s_active_motion_config = config;
    s_tracking_motion_config = config;
    s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
    s_tracking_stop_in_progress = false;
    s_stop_requested = false;
    s_ra_limited_target_dps = 0.0f;
    s_dec_limited_target_dps = 0.0f;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

MotorResultCode motors_continuous_apply(float base_ra, float base_dec,
                                        float manual_ra, float manual_dec) {
    /* Refuse to publish a continuous velocity outside an admitted session (E483: read under
     * the state lock so the check is coherent with a concurrent fault cleanup). */
    bool active;
    continuous_config_t config;
    continuous_transition_t pending;
    portENTER_CRITICAL(&motors_state_lock);
    active = s_continuous_active;
    config = s_active_motion_config;
    pending = s_pending_motion_config;
    portEXIT_CRITICAL(&motors_state_lock);
    if (!active) {
        return MOTOR_ERR_NOT_READY;
    }
    if (!isfinite(base_ra) || !isfinite(base_dec)
        || !isfinite(manual_ra) || !isfinite(manual_dec)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    gen_axis_snapshot_t ra_snap, dec_snap;
    gen_hw_axis_snapshots(&ra_snap, &dec_snap);

    /* Admission config: the pending switch target while a transition is in flight, else the
     * verified physical config.  The intended (base+manual+timed) candidate always validates
     * against the admission config; the instantaneous executed velocity still belongs to the
     * physical config and is only re-validated when actually publishing (a decelerating axis may
     * still be above the pending Fine ceiling). */
    const continuous_config_t admission = (pending == CONTINUOUS_TRANSITION_NONE)
        ? config : (continuous_config_t) pending;
    const uint16_t mres = continuous_config_mres(admission);
    const float ceiling = continuous_config_ceiling(admission);
    const double timed_ra = axis_guide_velocity_dps(&ra_snap);
    const double timed_dec = axis_guide_velocity_dps(&dec_snap);
    if (pending == CONTINUOUS_TRANSITION_NONE) {
        const double exec_ra = axis_executed_velocity_dps(&ra_snap);
        const double exec_dec = axis_executed_velocity_dps(&dec_snap);
        if (!continuous_reachable_fits(base_ra, manual_ra, timed_ra, mres, ceiling, exec_ra)
            || !continuous_reachable_fits(base_dec, manual_dec, timed_dec, mres, ceiling, exec_dec)) {
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    } else {
        /* Pending switch: validate only the intended candidate against the pending config. */
        if (!continuous_combinations_fit(base_ra, manual_ra, timed_ra, mres, ceiling)
            || !continuous_combinations_fit(base_dec, manual_dec, timed_dec, mres, ceiling)) {
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    }

    /* Compute the effective velocity in double, the same representation the admission
     * check uses, so the published target matches the admitted velocity (E459). */
    const double eff_ra = (double) base_ra + (double) manual_ra;
    const double eff_dec = (double) base_dec + (double) manual_dec;

    /* Store the limited target and publish each axis only when actually publishing: while a
     * configuration switch is pending the generator is heading toward rest and the limited target
     * must remain zero (the deferred base/manual intention is preserved in its own fields).  A
     * rapid motion change installs a velocity-transition curve (startup, accel, decel, reversal,
     * controlled stop, or a hot replacement of an active curve), a fine one a direct velocity
     * update.  The instantaneous velocity is read from the generator, so a command renewal never
     * resets an in-progress transition.  A new publication supersedes a pending controlled stop
     * (the stop is re-marked by the stop entry point after its own publication). */
    if (pending == CONTINUOUS_TRANSITION_NONE) {
        portENTER_CRITICAL(&motors_state_lock);
        s_ra_limited_target_dps = (float) eff_ra;
        s_dec_limited_target_dps = (float) eff_dec;
        s_tracking_stop_in_progress = false;
        s_stop_requested = false;
        portEXIT_CRITICAL(&motors_state_lock);

        if (!publish_axis_velocity(AXIS_RA, eff_ra)
            || !publish_axis_velocity(AXIS_DEC, eff_dec)) {
            if (!mount_is_in_error()) {
                motors_enter_hardware_fault("continuous velocity load failed");
            }
            return MOTOR_ERR_HARDWARE_ERROR;
        }
    }

    /* Commit the authoritative components only after successful admission + publication, and
     * atomically with a concurrent fault cleanup (E483): if a fault cleared the session or
     * latched ERROR while the velocity was being published, the stale components are not
     * committed. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!s_continuous_active) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_NOT_READY;
    }
    s_base_ra_dps = base_ra;
    s_base_dec_dps = base_dec;
    s_manual_ra_dps = manual_ra;
    s_manual_dec_dps = manual_dec;
    motors_measurement_epoch_bump_locked();   /* base/manual changed: measurement conditions changed */
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Update the base velocity, re-saturating the already-applied manual component against the new
 * base (D-MA09-01 §8).  The applied manual is re-clamped to the new available capacity; it is
 * never automatically restored toward an earlier unsaturated value.  A component that saturates
 * to zero is cancelled and its authorization invalidated (D-MA09-02). */
MotorResultCode motors_continuous_set_base(float base_ra, float base_dec) {
    float manual_ra, manual_dec;
    continuous_config_t tracking_config;
    portENTER_CRITICAL(&motors_state_lock);
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    tracking_config = s_tracking_motion_config;
    portEXIT_CRITICAL(&motors_state_lock);

    /* The base (tracking) component keeps the tracking configuration's ceiling even during a
     * temporary manual promotion to High: a base update must never turn a temporary promotion
     * into a permanent configuration change.  The manual component saturates against the
     * admission configuration's ceiling. */
    const float base_ceiling = continuous_config_ceiling(tracking_config);
    const float manual_ceiling = continuous_config_ceiling(continuous_admission_config());

    const float b_ra = fmaxf(-base_ceiling, fminf(base_ceiling, base_ra));
    const float b_dec = fmaxf(-base_ceiling, fminf(base_ceiling, base_dec));
    const float m_ra = clamp_manual_velocity(manual_ra, b_ra, manual_ceiling);
    const float m_dec = clamp_manual_velocity(manual_dec, b_dec, manual_ceiling);

    /* Validate and apply the complete candidate (including any active timed component) before
     * any authorization change, so a rejected update preserves every authorization and its
     * original deadline (R01). */
    MotorResultCode rc = motors_continuous_apply(b_ra, b_dec, m_ra, m_dec);
    if (rc != MOTOR_OK) {
        return rc;
    }

    /* Only after a successful admission does a component saturated to zero have its
     * authorization invalidated (D-MA09-02). */
    if ((manual_ra != 0.0f && m_ra == 0.0f)
        || (manual_dec != 0.0f && m_dec == 0.0f)) {
        portENTER_CRITICAL(&motors_state_lock);
        if (manual_ra != 0.0f && m_ra == 0.0f) {
            s_move_axis_authorizations[AXIS_RA].id = 0;
            s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
        }
        if (manual_dec != 0.0f && m_dec == 0.0f) {
            s_move_axis_authorizations[AXIS_DEC].id = 0;
            s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }

    return MOTOR_OK;
}

/* Update the manual correction, preserving the admitted base velocity (D16). */
MotorResultCode motors_continuous_set_manual(float manual_ra, float manual_dec) {
    float base_ra, base_dec;
    portENTER_CRITICAL(&motors_state_lock);
    base_ra = s_base_ra_dps;
    base_dec = s_base_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);
    return motors_continuous_apply(base_ra, base_dec, manual_ra, manual_dec);
}

/* End the manual motion on the indicated axes: remove their manual components and invalidate their
 * authorizations.  When this ends the last manual on a maintained session that was temporarily
 * promoted from Fine, it begins the restoration (a single controlled deceleration to rest, then back
 * to Fine); otherwise it resumes the base velocity directly (or defers while a switch is in flight).
 * Control mutex held. */
static MotorResultCode continuous_end_manual(float new_manual_ra, float new_manual_dec,
                                             bool invalidate_ra, bool invalidate_dec) {
    bool maintained, phys_high, tracking_fine;
    float base_ra, base_dec;
    portENTER_CRITICAL(&motors_state_lock);
    maintained = s_tracking_maintained;
    phys_high = (s_active_motion_config == CONTINUOUS_CONFIG_HIGH);
    tracking_fine = (s_tracking_motion_config == CONTINUOUS_CONFIG_FINE);
    base_ra = s_base_ra_dps;
    base_dec = s_base_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    const bool restore = maintained && phys_high && tracking_fine
                         && new_manual_ra == 0.0f && new_manual_dec == 0.0f
                         && continuous_candidate_fits(base_ra, base_dec, 0.0f, 0.0f,
                                                      CONTINUOUS_CONFIG_FINE);

    MotorResultCode rc;
    if (restore) {
        /* Remove the manual components without resuming the base, then begin the restoration. */
        portENTER_CRITICAL(&motors_state_lock);
        s_manual_ra_dps = 0.0f;
        s_manual_dec_dps = 0.0f;
        portEXIT_CRITICAL(&motors_state_lock);
        if (!request_motion_config_switch(CONTINUOUS_CONFIG_FINE)) {
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        rc = MOTOR_OK;
    } else {
        rc = motors_continuous_set_manual(new_manual_ra, new_manual_dec);
        if (rc != MOTOR_OK) {
            return rc;   /* components + authorizations preserved on a failed removal */
        }
    }

    portENTER_CRITICAL(&motors_state_lock);
    if (invalidate_ra) {
        s_move_axis_authorizations[AXIS_RA].id = 0;
        s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
    }
    if (invalidate_dec) {
        s_move_axis_authorizations[AXIS_DEC].id = 0;
        s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return rc;
}

/* Clear the continuous-session components, assuming motors_state_lock is held.  Used by the
 * asynchronous fault path (which already holds motors_state_lock) and by the control-locked
 * reset below. */
void motors_continuous_reset_locked(void) {
    s_base_ra_dps = 0.0f;
    s_base_dec_dps = 0.0f;
    s_manual_ra_dps = 0.0f;
    s_manual_dec_dps = 0.0f;
    s_continuous_active = false;
    s_tracking_maintained = false;
    s_active_motion_config = CONTINUOUS_CONFIG_FINE;
    s_tracking_motion_config = CONTINUOUS_CONFIG_FINE;
    s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
    s_tracking_stop_in_progress = false;
    s_stop_requested = false;
    s_ra_limited_target_dps = 0.0f;
    s_dec_limited_target_dps = 0.0f;
    /* Session termination invalidates any renewable manual authorization (D24). */
    s_move_axis_authorizations[AXIS_RA].id = 0;
    s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
    s_move_axis_authorizations[AXIS_DEC].id = 0;
    s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
}

/* Clear the admitted continuous-session components and end the session (STOP / fault /
 * session termination).  Acquires motors_state_lock. */
void motors_continuous_reset(void) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_continuous_reset_locked();
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Admit a continuous session: wait for safe rest, select the fixed configuration and
 * publish the complete initial candidate (base + manual) in one atomic step — no intermediate
 * zero-base session (E478/E479).  `maintained` selects the D23 lifecycle and the initial
 * selection policy: a maintained (TRACKING) session selects Fine when the base velocities fit
 * Fine, else Dynamic when they fit Dynamic; a MoveAxis-initiated session always selects
 * Dynamic.  The complete initial candidate is validated against the selected configuration
 * before any configuration or movement side effect, so an ordinary rejected initial request
 * leaves the motor configuration, movement state and previously admitted components
 * untouched.  The caller holds the control mutex. */
MotorResultCode motors_continuous_start(bool maintained,
                                        float base_ra, float base_dec,
                                        float manual_ra, float manual_dec,
                                        uint32_t operation_id) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!isfinite(base_ra) || !isfinite(base_dec)
        || !isfinite(manual_ra) || !isfinite(manual_dec)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Initial configuration selection by the startup policy: the Fine policy starts in Fine when
     * the complete initial candidate (base + manual) fits Fine, else High; the High policy always
     * starts in High.  The timed component is always zero before establishment. */
    continuous_config_t config;
    if (s_continuous_policy == CONTINUOUS_POLICY_HIGH) {
        config = CONTINUOUS_CONFIG_HIGH;
    } else if (continuous_candidate_fits(base_ra, base_dec, manual_ra, manual_dec,
                                         CONTINUOUS_CONFIG_FINE)) {
        config = CONTINUOUS_CONFIG_FINE;
    } else {
        config = CONTINUOUS_CONFIG_HIGH;
    }

    /* Saturate the complete initial candidate (base + manual) to the selected configuration's
     * ceiling, so a valid velocity request exceeding the ceiling is limited, not rejected. */
    const float ceiling = continuous_config_ceiling(config);
    const float b_ra = fmaxf(-ceiling, fminf(ceiling, base_ra));
    const float b_dec = fmaxf(-ceiling, fminf(ceiling, base_dec));
    const float m_ra = clamp_manual_velocity(manual_ra, b_ra, ceiling);
    const float m_dec = clamp_manual_velocity(manual_dec, b_dec, ceiling);

    /* Safety net: the saturated candidate must fit (a malformed/overflowing candidate is
     * rejected before any configuration or movement side effect). */
    const uint16_t m = continuous_config_mres(config);
    if (!continuous_combinations_fit(b_ra, m_ra, 0.0, m, ceiling)
        || !continuous_combinations_fit(b_dec, m_dec, 0.0, m, ceiling)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    /* Do not replace an already-admitted continuous session or an active operation. */
    bool active;
    portENTER_CRITICAL(&motors_state_lock);
    active = s_continuous_active;
    portEXIT_CRITICAL(&motors_state_lock);
    if (active) {
        return MOTOR_ERR_BUSY;
    }
    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("continuous rest timeout");
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_continuous_begin(maintained, config)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* Publish the complete initial candidate (base + manual) in one step; it was already
     * validated above, so a failure here is a hardware fault, not an ordinary rejection.  A
     * failed publication resets the partially admitted session (E482). */
    MotorResultCode rc = motors_continuous_apply(b_ra, b_dec, m_ra, m_dec);
    if (rc != MOTOR_OK) {
        motors_continuous_reset();
        return rc;
    }
    portENTER_CRITICAL(&motors_state_lock);
    /* An intervening fault must not be reported as a successful admission. */
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_continuous_reset();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_state.status = MOTORS_STATUS_TRACKING;
    /* Commit the principal identity atomically with the admission (E478/E479): operation_id
     * 0 means the coordinator's composite tracking establishment, which never re-commits the
     * already-published composite identity. */
    if (operation_id != 0) {
        lifecycle_set_operation_locked(operation_id);
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Read-only configuration observability (tests/diagnostics): the active continuous
 * configuration, or -1 when no session is admitted. */
int motors_continuous_config(void) {
    int config = -1;
    portENTER_CRITICAL(&motors_state_lock);
    if (s_continuous_active) {
        config = (int) s_active_motion_config;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return config;
}

/* Read-only configuration observability (tests/diagnostics): the pending configuration-switch
 * target, or -1 when no switch is in flight. */
int motors_continuous_pending_target(void) {
    int target;
    portENTER_CRITICAL(&motors_state_lock);
    target = (int) s_pending_motion_config;
    portEXIT_CRITICAL(&motors_state_lock);
    return target;
}

#ifdef HOST_TEST
/* Host-test injection: expire every renewable manual authorization during the next configuration
 * switch (models a deadline elapsing while the TMC UART write is in flight). */
static bool s_host_expire_on_switch = false;
void motors_host_arm_expire_on_switch(void) { s_host_expire_on_switch = true; }

/* Host-test injection: record a limit finish during the next configuration-transition
 * finalization (models the ISR recording a limit after the coordinator's initial snapshots). */
static bool s_host_force_limit_in_resume = false;
void motors_host_force_limit_in_resume(void) { s_host_force_limit_in_resume = true; }

/* Host-test reset: clear both transition-finalization injections (host harness reset). */
void motors_host_reset_transition_injections(void) {
    s_host_expire_on_switch = false;
    s_host_force_limit_in_resume = false;
}
#endif

void motors_continuous_set_policy(continuous_policy_t policy) {
    /* The policy affects only the next session started from REST; it never directly reconfigures
     * an active session (a selector change does not promote or restore). */
    portENTER_CRITICAL(&motors_state_lock);
    s_continuous_policy = policy;
    portEXIT_CRITICAL(&motors_state_lock);
}

int motors_continuous_policy(void) {
    int policy;
    portENTER_CRITICAL(&motors_state_lock);
    policy = (int) s_continuous_policy;
    portEXIT_CRITICAL(&motors_state_lock);
    return policy;
}

/* Public startup-policy setter (wire value 0 = Fine, 1 = High).  A change never reconfigures an
 * active session — it only affects the next session started from REST. */
void motors_set_startup_policy(int policy) {
    motors_continuous_set_policy(policy == 1 ? CONTINUOUS_POLICY_HIGH : CONTINUOUS_POLICY_FINE);
}

#ifdef HOST_TEST
/* Host-test observability: the instantaneous executed continuous velocity (deg/s) of one axis,
 * read from the generator's authoritative velocity state. */
float motors_exec_velocity_dps(int axis) {
    gen_axis_snapshot_t snap;
    if (!gen_hw_axis_snapshot(axis, &snap)) {
        return 0.0f;
    }
    return (float) axis_executed_velocity_dps(&snap);
}
#endif

/* =========================================================================
 * MoveAxis and authorization
 * ========================================================================= */

/* Establish or replace a renewable manual correction on one axis and its authorization,
 * atomically (E463).  The manual component is admitted and published before the
 * authorization is established, so a rejected request leaves the previous authorization,
 * deadline, and components untouched.  Acquires the control mutex internally. */
MotorResultCode motors_move_axis_authorize(int axis, float velocity_dps, uint32_t auth_id) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    /* Malformed (non-finite) manual velocity is rejected.  The effective ceiling is the active
     * configuration's centralized capability (saturation in the admission path), not the legacy
     * max_manual_dps constant (removed in MA10 CP3). */
    if (!isfinite(velocity_dps)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    /* E466: a nonzero velocity through the authorized entry point requires a valid nonzero
     * authorization id; reject before any movement, session, configuration or authorization
     * side effect (D30). */
    if (velocity_dps != 0.0f && auth_id == 0) {
        return MOTOR_ERR_INVALID_AUTHORIZATION;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* PARKED blocks manual movement (D28); never establish motion from PARKED. */
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_PARKED;
    }
    /* E472: refuse during an active finite operation so a manual correction can never
     * overwrite a running finite positioning trajectory (D28). */
    bool positioning;
    portENTER_CRITICAL(&motors_state_lock);
    positioning = finite_positioning_active_locked();
    portEXIT_CRITICAL(&motors_state_lock);
    if (positioning) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    /* The candidate manual components: this axis's velocity, the other axis preserved. */
    float manual_ra, manual_dec;
    bool active;
    portENTER_CRITICAL(&motors_state_lock);
    manual_ra = (axis == AXIS_RA) ? velocity_dps : s_manual_ra_dps;
    manual_dec = (axis == AXIS_DEC) ? velocity_dps : s_manual_dec_dps;
    active = s_continuous_active;
    portEXIT_CRITICAL(&motors_state_lock);

    if (velocity_dps == 0.0f) {
        /* Cancellation: remove this axis's manual component first, then invalidate its
         * authorization (safe ordering, E469).  A redundant zero with no session is a
         * no-operation. */
        if (active) {
            MotorResultCode rc = continuous_end_manual(manual_ra, manual_dec,
                                                       axis == AXIS_RA, axis == AXIS_DEC);
            if (rc != MOTOR_OK) {
                /* The failure is a publication fault (already latched by
                 * motors_continuous_apply); the authorization is preserved, but the fault
                 * invalidates it. */
                motors_control_unlock();
                return rc;
            }
        } else {
            portENTER_CRITICAL(&motors_state_lock);
            s_move_axis_authorizations[axis].id = 0;
            s_move_axis_authorizations[axis].deadline_us = 0;
            portEXIT_CRITICAL(&motors_state_lock);
        }
        motors_control_unlock();
        return MOTOR_OK;
    }

    /* Non-zero: establish/replace the session and manual component first. */
    MotorResultCode rc;
    if (!active) {
        /* Atomic initial-session admission (ASTRO01.7.2): a rejected initial candidate is
         * rejected before any side effect, and no authorization is established.  A
         * MoveAxis-initiated session is a principal operation whose operation_id is the
         * originating MoveAxis transaction id (D30/D33); the identity is committed atomically
         * inside motors_continuous_start.  No guide can be active without a session. */
        rc = motors_continuous_start(false, 0.0f, 0.0f,
                                     manual_ra, manual_dec, auth_id);
    } else {
        /* MoveAxis priority: a valid nonzero manual correction cancels all active PulseGuide
         * components on both axes.  A new manual during an in-flight restoration cancels the
         * restoration (the new velocity hot-replaces the deceleration); a manual that no longer
         * fits Fine promotes the session to High, saturating at the High ceiling. */
        float base_ra, base_dec;
        portENTER_CRITICAL(&motors_state_lock);
        base_ra = s_base_ra_dps;
        base_dec = s_base_dec_dps;
        if (s_pending_motion_config == CONTINUOUS_TRANSITION_FINE) {
            s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;   /* cancel an in-flight restoration */
        }
        portEXIT_CRITICAL(&motors_state_lock);

        continuous_config_t admission = continuous_admission_config();
        bool promote = false;
        if (admission == CONTINUOUS_CONFIG_FINE
            && !continuous_candidate_fits(base_ra, base_dec, manual_ra, manual_dec,
                                          CONTINUOUS_CONFIG_FINE)) {
            admission = CONTINUOUS_CONFIG_HIGH;
            promote = true;
        }
        const float ceiling = continuous_config_ceiling(admission);

        /* M_applied = clamp(M_requested, -L - B, L - B), per axis.  The other axis's preserved
         * component is already saturated and passes through unchanged. */
        float m_ra = clamp_manual_velocity(manual_ra, base_ra, ceiling);
        float m_dec = clamp_manual_velocity(manual_dec, base_dec, ceiling);

        if ((manual_ra != 0.0f && m_ra == 0.0f)
            || (manual_dec != 0.0f && m_dec == 0.0f)) {
            /* Saturation to zero (D-MA09-02): a nonzero request whose direction has no remaining
             * capacity cancels that axis's manual component and invalidates its authorization —
             * the observable of an explicit zero request, without cancelling a timed correction
             * and without automatic restoration. */
            rc = motors_continuous_set_manual(m_ra, m_dec);
            if (rc != MOTOR_OK) {
                motors_control_unlock();
                return rc;
            }
            portENTER_CRITICAL(&motors_state_lock);
            if (manual_ra != 0.0f && m_ra == 0.0f) {
                s_move_axis_authorizations[AXIS_RA].id = 0;
                s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
            }
            if (manual_dec != 0.0f && m_dec == 0.0f) {
                s_move_axis_authorizations[AXIS_DEC].id = 0;
                s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
            }
            portEXIT_CRITICAL(&motors_state_lock);
            motors_control_unlock();
            return MOTOR_OK;
        }

        /* Validate the complete post-cancellation candidate (saturated manual, timed == 0)
         * BEFORE cancelling the guides, so an inadmissible candidate preserves the active timed
         * corrections (R03). */
        uint16_t mres = continuous_config_mres(admission);
        if (!continuous_combinations_fit(base_ra, m_ra, 0.0, mres, ceiling)
            || !continuous_combinations_fit(base_dec, m_dec, 0.0, mres, ceiling)) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }

        gen_hw_guide_cancel_all();
        if (promote) {
            /* Commit the intended manual components (publication deferred) and begin the
             * Fine->High switch: a single controlled deceleration to rest, then the coordinator
             * applies High and re-publishes. */
            portENTER_CRITICAL(&motors_state_lock);
            s_manual_ra_dps = m_ra;
            s_manual_dec_dps = m_dec;
            portEXIT_CRITICAL(&motors_state_lock);
            if (!request_motion_config_switch(CONTINUOUS_CONFIG_HIGH)) {
                motors_control_unlock();
                return MOTOR_ERR_HARDWARE_ERROR;
            }
            rc = MOTOR_OK;
        } else {
            rc = motors_continuous_set_manual(m_ra, m_dec);
        }
    }
    if (rc != MOTOR_OK) {
        motors_control_unlock();
        return rc;   /* rejected candidate: previous authorization, deadline, components preserved */
    }

    /* Establish/replace the authorization atomically with a final validity check (E483): a
     * fault that cleared the session between the manual publication and here must not be
     * followed by a stale authorization. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!s_continuous_active) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;
    }
    s_move_axis_authorizations[axis].id = auth_id;
    s_move_axis_authorizations[axis].deadline_us = esp_timer_get_time()
                               + (int64_t) MOTORS_MOVE_AXIS_AUTH_MS * 1000;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    return MOTOR_OK;
}

/* Renew one axis's authorization (D24/D30).  The validity interval is half-open: a renewal
 * is admitted only while `now < deadline`; at or after the deadline the authorization is
 * expired, regardless of whether the coordinator has processed the expiry.  Acquires the
 * control mutex internally. */
MotorResultCode motors_move_axis_renew(int axis, uint32_t auth_id) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    if (auth_id == 0) {
        motors_control_unlock();
        return MOTOR_OK;   /* no renewal */
    }

    /* A fault invalidates the renewable authorizations (D24): refuse a renewal while the
     * motors are in ERROR, so a stale authorization is never extended after a fault.  Read
     * the status under its own lock so the check is consistent with the fault's write. */
    bool error;
    portENTER_CRITICAL(&motors_state_lock);
    error = motors_status_is_error(motors_state.status);
    portEXIT_CRITICAL(&motors_state_lock);
    if (error) {
        motors_control_unlock();
        return MOTOR_ERR_INVALID_AUTHORIZATION;
    }

    /* Check the actual monotonic time, not just the stored id, so a matching id whose
     * deadline has elapsed is rejected even before the coordinator processes expiry (E460). */
    int64_t now = esp_timer_get_time();
    bool valid;
    portENTER_CRITICAL(&motors_state_lock);
    valid = (s_move_axis_authorizations[axis].id == auth_id && s_move_axis_authorizations[axis].deadline_us > now);
    if (valid) {
        /* Valid renewal: a new absolute deadline.  No velocity republish, no session restart,
         * no MRES/chopper change. */
        s_move_axis_authorizations[axis].deadline_us = now + (int64_t) MOTORS_MOVE_AXIS_AUTH_MS * 1000;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    motors_control_unlock();
    return valid ? MOTOR_OK : MOTOR_ERR_INVALID_AUTHORIZATION;
}

/* Remove the manual component of every expired renewable authorization (called by the
 * coordinator).  Each axis is treated independently; a nonzero manual component with no
 * renewable authorization (id == 0) is never expired (E461).  Acquires the control mutex
 * internally. */
void motors_move_axis_expire_check(void) {
    if (!motors_control_lock()) {
        return;
    }

    int64_t now = esp_timer_get_time();
    /* A nonzero manual component with no renewable authorization (id == 0) is never
     * expired (E461). */
    bool ra_expired, dec_expired;
    float new_manual_ra, new_manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    ra_expired = (s_move_axis_authorizations[AXIS_RA].id != 0
                  && s_move_axis_authorizations[AXIS_RA].deadline_us <= now
                  && s_manual_ra_dps != 0.0f);
    dec_expired = (s_move_axis_authorizations[AXIS_DEC].id != 0
                   && s_move_axis_authorizations[AXIS_DEC].deadline_us <= now
                   && s_manual_dec_dps != 0.0f);
    if (!ra_expired && !dec_expired) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }
    new_manual_ra = ra_expired ? 0.0f : s_manual_ra_dps;
    new_manual_dec = dec_expired ? 0.0f : s_manual_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Remove only the expired manual components in one candidate update, preserving the
     * other axis, both base components and any timed correction. */
    MotorResultCode rc = continuous_end_manual(new_manual_ra, new_manual_dec,
                                               ra_expired, dec_expired);
    if (rc != MOTOR_OK) {
        /* A failed expiry publication is never silently ignored (E464). */
        if (!mount_is_in_error()) {
            motors_enter_hardware_fault("authorization expiry publish failed");
        }
        motors_control_unlock();
        return;
    }

    motors_control_unlock();
}

/* Invalidate the renewable manual authorizations and remove only their associated manual
 * components, preserving unrelated manual components, authorized base tracking and timed
 * corrections (communication-session replacement).  Acquires the control mutex internally. */
void motors_invalidate_move_axis_authorizations(void) {
    if (!motors_control_lock()) {
        return;
    }

    /* Determine which axes actually hold renewable authorizations (E467). */
    bool ra_auth, dec_auth, active;
    float new_manual_ra, new_manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    ra_auth = (s_move_axis_authorizations[AXIS_RA].id != 0);
    dec_auth = (s_move_axis_authorizations[AXIS_DEC].id != 0);
    active = s_continuous_active;
    if (!ra_auth && !dec_auth) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;   /* no renewable authorization: a no-operation */
    }
    new_manual_ra = ra_auth ? 0.0f : s_manual_ra_dps;
    new_manual_dec = dec_auth ? 0.0f : s_manual_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Remove only the associated manual components (a single candidate update), then
     * invalidate their authorization records (safe ordering, E469). */
    if (active) {
        MotorResultCode rc = continuous_end_manual(new_manual_ra, new_manual_dec,
                                                   ra_auth, dec_auth);
        if (rc != MOTOR_OK) {
            if (!mount_is_in_error()) {
                motors_enter_hardware_fault("authorization invalidation publish failed");
            }
            motors_control_unlock();
            return;   /* authorization records preserved on a failed removal (fault latched) */
        }
    } else {
        portENTER_CRITICAL(&motors_state_lock);
        if (ra_auth) {
            s_move_axis_authorizations[AXIS_RA].id = 0;
            s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
        }
        if (dec_auth) {
            s_move_axis_authorizations[AXIS_DEC].id = 0;
            s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }

    motors_control_unlock();
}

#ifdef HOST_TEST
/* Read-only authorization observability. */
uint32_t motors_move_axis_auth_id(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return 0;
    }
    uint32_t id;
    portENTER_CRITICAL(&motors_state_lock);
    id = s_move_axis_authorizations[axis].id;
    portEXIT_CRITICAL(&motors_state_lock);
    return id;
}

int64_t motors_move_axis_auth_deadline(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return 0;
    }
    int64_t deadline_us;
    portENTER_CRITICAL(&motors_state_lock);
    deadline_us = s_move_axis_authorizations[axis].deadline_us;
    portEXIT_CRITICAL(&motors_state_lock);
    return deadline_us;
}

/* Host-test-only: mark one axis's renewable authorization as expired (deadline in the past) so
 * the coordinator's expiry check removes the manual component deterministically.  Not called
 * by production; exists to exercise the limit-vs-expiry ordering in the host suite. */
void motors_move_axis_auth_expire_now(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return;
    }
    portENTER_CRITICAL(&motors_state_lock);
    s_move_axis_authorizations[axis].deadline_us = 0;
    portEXIT_CRITICAL(&motors_state_lock);
}
#endif

/* =========================================================================
 * Finite positioning and Fine correction
 * ========================================================================= */

/* A finite move is a principal trajectory at the High resolution (hybrid chopper) followed, when
 * the High grid cannot reach the Fine-representable destination directly, by a residual correction
 * at the existing Fine configuration (StealthChop).
 */

/* Restore the state after a rejected slew admission (an infeasible request or a
 * planning failure, NOT a hardware fault): return to READY.  The finite positioning
 * already replaced the previous continuous session, so a rejected slew does not restore
 * tracking (SLEW_AND_TRACK is the tracking-preserving operation). */
static void slew_reject_cleanup(void) {
    portENTER_CRITICAL(&motors_state_lock);
    if (!motors_status_is_error(motors_state.status)) {
        motors_state.status = MOTORS_STATUS_READY;
    }
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Apply the residual Fine correction after the High finite move landed on the High grid.  The
 * correction reuses the existing Fine configuration (profile Fine MRES + StealthChop), so its
 * distance is a Fine-quantum multiple and it reaches the Fine-representable destination exactly.
 * `residual_ra`/`residual_dec` are the residual distances (canonical steps) to the destination.
 * The caller holds the control mutex and the generator is at rest. */
static bool apply_fine_correction(int64_t residual_ra, int64_t residual_dec) {
    const uint32_t quantum = (uint32_t) MOTORS_AXIS_CANONICAL_MICROSTEPS
                             / (uint32_t) mount_profile.fine_mres;
    const float v_corr = motors_fine_max_velocity_dps();
    if (!motors_positive_finite(v_corr)) {
        return false;
    }
    if (!apply_motion_configuration(CONTINUOUS_CONFIG_FINE)) {
        return false;
    }

    curve_trajectory_t ra_traj, dec_traj;
    if (!plan_and_validate_finite_motion(quantum, v_corr, residual_ra, residual_dec, &ra_traj, &dec_traj)) {
        return false;
    }
    if (residual_ra != 0
        && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, quantum)) {
        return false;
    }
    if (residual_dec != 0
        && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, quantum)) {
        return false;
    }
    return true;
}

/* Move both axes to an absolute target — the go-to / home path.  Tracking is paused for the
 * move and restored afterwards.  The caller holds the control mutex. */
static MotorResultCode start_finite_positioning(float ra_target_deg, float dec_target_deg) {
    /* Reset the residual-correction state; recomputed below from the Fine-representable
     * destination. */
    s_slew_fine_correction_pending = false;
    s_slew_fine_correction_active = false;
    s_ra_slew_fine_destination_steps = 0;
    s_dec_slew_fine_destination_steps = 0;

    /* Atomically check for a pending limit termination before stopping the
     * generator: a finite positioning must not erase a limit the coordinator has
     * yet to process (D18/K.3.137).  Defer to the coordinator's limit branch. */
    if (gen_hw_stop_check_limit()) {
        return MOTOR_ERR_BUSY;
    }

    /* A finite positioning is exclusive and does not pause a tracking session
     * (the gateway selects SLEW_AND_TRACK when tracking must be preserved).  A
     * concurrent ERROR must not be overwritten. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_state.status = MOTORS_STATUS_SLEWING;
    portEXIT_CRITICAL(&motors_state_lock);

    /* The generator was already stopped by gen_hw_stop_check_limit above. */
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("slew rest timeout");
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* Finite positioning replaces the previous continuous session (base, manual, renewable
     * authorizations).  The generator stop above already cancelled the timed guides. */
    motors_continuous_reset();

    motors_refresh_position();

    int64_t ra_target = motors_deg_to_steps(ra_target_deg);
    int64_t dec_target = motors_deg_to_steps(dec_target_deg);
    int64_t ra_lo = motors_deg_to_steps(motors_state.limits.ra_min);
    int64_t ra_hi = motors_deg_to_steps(motors_state.limits.ra_max);
    int64_t dec_lo = motors_deg_to_steps(motors_state.limits.dec_min);
    int64_t dec_hi = motors_deg_to_steps(motors_state.limits.dec_max);
    if (ra_target < ra_lo) ra_target = ra_lo;
    if (ra_target > ra_hi) ra_target = ra_hi;
    if (dec_target < dec_lo) dec_target = dec_lo;
    if (dec_target > dec_hi) dec_target = dec_hi;

    int64_t ra_start = motors_state.ra_steps;
    int64_t dec_start = motors_state.dec_steps;

    /* The final destination is Fine-representable: quantize the requested target onto the Fine
     * grid (256 / fine_mres), clamped to the axis limits.  The principal High move then reaches the
     * nearest High-grid position, and a residual Fine correction closes the remaining Fine-quantum
     * displacement (below). */
    const int64_t fine_q = (int64_t) MOTORS_AXIS_CANONICAL_MICROSTEPS
                           / (int64_t) mount_profile.fine_mres;
    ra_target = ra_start + reachable_distance(ra_target - ra_start, fine_q,
                                              ra_lo, ra_hi, ra_start);
    dec_target = dec_start + reachable_distance(dec_target - dec_start, fine_q,
                                                dec_lo, dec_hi, dec_start);

    /* The definitive Fine-representable destination, established at admission and invariant across
     * the principal and residual phases.  The residual is recomputed from the refreshed executed
     * position after the principal move (see the coordinator). */
    s_ra_slew_fine_destination_steps = ra_target;
    s_dec_slew_fine_destination_steps = dec_target;

    int64_t ra_dist_raw = ra_target - ra_start;
    int64_t dec_dist_raw = dec_target - dec_start;

    /* High configuration (MA10): the principal finite move — accel, cruise and decel — runs at
     * the profile High MRES with hybrid chopper.  Its destination is quantized onto the High grid
     * (quantum below); the residual Fine correction then refines the reached position to the
     * Fine-representable destination. */
    const float speed_cap = motors_high_max_velocity_dps();
    const uint32_t quantum = (uint32_t) MOTORS_AXIS_CANONICAL_MICROSTEPS
                             / (uint32_t) mount_profile.high_mres;

    /* Plan the principal trajectories (after destination quantization) at the fixed High
     * resolution. */
    curve_trajectory_t ra_traj, dec_traj;
    const int64_t ra_dist = reachable_distance(ra_dist_raw, (int64_t) quantum,
                                               ra_lo, ra_hi, ra_start);
    const int64_t dec_dist = reachable_distance(dec_dist_raw, (int64_t) quantum,
                                                dec_lo, dec_hi, dec_start);

    /* Predicted residual for admission (a nonzero value marks a pending correction); the actual
     * residual is recomputed from the authoritative executed position after the principal move. */
    s_slew_fine_correction_pending = ((ra_target - (ra_start + ra_dist)) != 0
                      || (dec_target - (dec_start + dec_dist)) != 0);

    if (!plan_and_validate_finite_motion(quantum, speed_cap, ra_dist, dec_dist, &ra_traj, &dec_traj)) {
        ESP_LOGE(TAG, "slew plan/verification failed at the fixed High resolution");
        slew_reject_cleanup();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    if (!apply_motion_configuration(CONTINUOUS_CONFIG_HIGH)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    if ((ra_dist != 0 && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, quantum))
        || (dec_dist != 0 && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, quantum))) {
        if (!mount_is_in_error()) {
            motors_enter_hardware_fault("slew trajectory load failed");
        }
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    /* Admitted signed cruise reference (E370/E376): the direction of the planned displacement
     * signs the cruise velocity; a non-moving axis reports 0 (DEF-07 sign-loss fix). */
    motors_state.ra_speed = (ra_dist < 0) ? -speed_cap : ((ra_dist > 0) ? speed_cap : 0.0f);
    motors_state.dec_speed = (dec_dist < 0) ? -speed_cap : ((dec_dist > 0) ? speed_cap : 0.0f);
    portEXIT_CRITICAL(&motors_state_lock);

    /* A new principal finite operation owns the lifecycle, established only after successful
     * publication so an ordinary rejected request preserves the preceding identity/outcome
     * (E479/E480). */
    lifecycle_set_operation(0);

    return MOTOR_OK;
}

/* Validate the SlewAndTrack/tracking candidate (D29/D22) against the fixed configurations,
 * before any movement or configuration side effect.  A candidate is admissible when it fits
 * Fine or Dynamic on both axes. */
static bool tracking_params_valid(float ra_dps, float dec_dps) {
    /* A valid continuous velocity request is finite; the ceiling is applied by the saturation
     * path, never rejected here (MA10 CP3). */
    return isfinite(ra_dps) && isfinite(dec_dps);
}

/* Admit the complete SlewAndTrack operation (D17): validate the mechanical destination and
 * the explicitly requested tracking candidate before any side effect, run the finite
 * positioning, and record the pending tracking intent for the coordinator to establish after
 * successful definitive verification. */
MotorResultCode motors_slew_and_track(float ra_axis_deg, float dec_axis_deg,
                                      float tracking_ra_dps, float tracking_dec_dps,
                                      uint32_t operation_id) {
    /* Pure argument validation (no mutable state) may precede the control mutex (E479). */
    if (!tracking_params_valid(tracking_ra_dps, tracking_dec_dps)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* State-dependent admission is validated under the control mutex so it is valid at the
     * point of successful admission (E479). */
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_PARKED;
    }
    /* SLEW_AND_TRACK admits from REST or TRACKING (maintained, MoveAxis-initiated, manual,
     * guiding); a finite operation already in progress (SLEWING) is rejected without disturbing it. */
    if (motors_state.status == MOTORS_STATUS_SLEWING) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    /* DEF-01: position uncertainty refuses normal movement (SAFE-002). */
    if (motors_state.position_uncertain) {
        motors_control_unlock();
        return MOTOR_ERR_POSITION_UNCERTAIN;
    }
    /* Validate the destination against the current operational limits under the mutex. */
    if (!motors_is_valid_ra(ra_axis_deg) || !motors_is_valid_dec(dec_axis_deg)) {
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Run the finite positioning (admission + primary publication), with the firmware-owned
     * positioning speed (E474: no gateway-controlled finite speed).  start_finite_positioning resets the
     * lifecycle for this new principal operation. */
    MotorResultCode rc = start_finite_positioning(ra_axis_deg, dec_axis_deg);
    if (rc != MOTOR_OK) {
        motors_control_unlock();
        return rc;
    }

    /* Commit the principal operation identity immediately after successful admission, before
     * the fault re-check, so an asynchronous fault between admission and identity cannot leave
     * operation_id stale (E478/E479).  The corrected lifecycle_set_operation writes all three
     * fields under state_lock, so a fault latched in the window yields termination FAULT with
     * this operation's identity. */
    lifecycle_set_operation(operation_id);

    /* Check ERROR and establish the pending tracking intent in one state_lock section, so an
     * asynchronous fault that invalidated the operation after primary publication cannot be
     * followed by a stale pending intent or a lifecycle reset to NONE (E477/E479).  The fixed
     * configuration selection is firmware-owned. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_has_hardware_fault() || motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    s_slew_and_track_pending = true;
    s_slew_and_track_ra_dps = tracking_ra_dps;
    s_slew_and_track_dec_dps = tracking_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    return MOTOR_OK;
}

/* Admit the absolute mechanical finite positioning operation (SLEW_TO, D14/E358): the
 * firmware owns the finite velocity (the High capability); `operation_id` is the originating
 * transaction id (D33).  Reuses the shared finite body under a single control-mutex
 * acquisition. */
MotorResultCode motors_slew_to(float ra_axis_deg, float dec_axis_deg, uint32_t operation_id) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_PARKED;
    }
    /* SLEW_TO admits from REST or TRACKING (maintained, MoveAxis-initiated, manual, guiding);
     * a finite operation already in progress (SLEWING) is rejected without disturbing it. */
    if (motors_state.status == MOTORS_STATUS_SLEWING) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    if (motors_state.position_uncertain) {
        motors_control_unlock();
        return MOTOR_ERR_POSITION_UNCERTAIN;
    }
    if (!motors_is_valid_ra(ra_axis_deg) || !motors_is_valid_dec(dec_axis_deg)) {
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    MotorResultCode rc = start_finite_positioning(ra_axis_deg, dec_axis_deg);
    if (rc != MOTOR_OK) {
        motors_control_unlock();
        return rc;
    }
    /* Commit the principal operation identity immediately after successful admission, before
     * the fault re-check (E478/E479), so a fault in the window cannot leave operation_id
     * stale; the corrected lifecycle_set_operation yields FAULT with this identity. */
    lifecycle_set_operation(operation_id);
    if (motors_has_hardware_fault() || motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    motors_control_unlock();
    return MOTOR_OK;
}

/* =========================================================================
 * Tracking
 * ========================================================================= */

/* Establish the explicitly requested maintained tracking session (D17/D29).  The caller
 * holds the control mutex; the generator is already at rest after finite positioning.  The
 * session is established and the base velocity published in one atomic step (E478/E479: no
 * intermediate zero-base session); `operation_id` 0 means the coordinator's composite
 * tracking establishment (the composite identity was already committed). */
static bool tracking_establish(float ra_dps, float dec_dps,
                               uint32_t operation_id) {
    if (motors_continuous_start(true, ra_dps, dec_dps, 0.0f, 0.0f,
                                operation_id) != MOTOR_OK) {
        return false;
    }
    /* Re-check ERROR before publishing the legacy reference velocities (E478/E479): a fault
     * after the admission must not leave ra_speed/dec_speed stale beside ERROR. */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    motors_state.ra_speed = ra_dps;
    motors_state.dec_speed = dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

/* Admit or update a maintained continuous tracking session (unified TRACKING): the complete
 * candidate (signed base velocities) is validated before any side effect.  From
 * REST it establishes a new maintained session; from TRACKING it establishes/updates the base
 * velocities while preserving the admitted manual and timed components.  `operation_id` is the
 * originating transaction id (D33). */
MotorResultCode motors_tracking_start(float ra_dps, float dec_dps,
                                      uint32_t operation_id) {
    if (!tracking_params_valid(ra_dps, dec_dps)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_PARKED;
    }
    /* Unified tracking admits from REST or TRACKING; a finite op (SLEWING) is rejected. */
    if (motors_state.status != MOTORS_STATUS_READY
        && motors_state.status != MOTORS_STATUS_TRACKING) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    if (motors_state.position_uncertain) {
        motors_control_unlock();
        return MOTOR_ERR_POSITION_UNCERTAIN;
    }

    MotorResultCode rc;
    if (motors_state.status == MOTORS_STATUS_TRACKING) {
        /* Update the base velocities, preserving the manual and timed components.  A base update
         * never changes the configuration: the base is saturated to the tracking configuration's
         * ceiling (in motors_continuous_set_base), never promoted or demoted. */
        rc = motors_continuous_set_base(ra_dps, dec_dps);
        if (rc == MOTOR_OK) {
            /* Promote a MoveAxis-initiated session to maintained atomically with a final
             * validity check (E483): the fault path takes only motors_state_lock, so a fault
             * that reset the session between the base publication and here must not leave a
             * stale maintained flag (both readers of s_tracking_maintained mask it with
             * s_continuous_active, so this closes the window rather than adding a new lock). */
            portENTER_CRITICAL(&motors_state_lock);
            if (motors_status_is_error(motors_state.status)) {
                portEXIT_CRITICAL(&motors_state_lock);
                motors_control_unlock();
                return MOTOR_ERR_HARDWARE_ERROR;
            }
            if (!s_continuous_active) {
                portEXIT_CRITICAL(&motors_state_lock);
                motors_control_unlock();
                return MOTOR_ERR_NOT_READY;
            }
            s_tracking_maintained = true;
            portEXIT_CRITICAL(&motors_state_lock);
        }
    } else {
        /* REST: the identity is committed atomically with the admission inside
         * motors_continuous_start (via tracking_establish). */
        if (!tracking_establish(ra_dps, dec_dps, operation_id)) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        rc = MOTOR_OK;
    }

    motors_control_unlock();
    return rc;
}

/* Terminate the active tracking session (TRACKING_STOP, D20): stop, confirm rest, close
 * the entire continuous session (base, manual, timed and renewable authorizations) and
 * return to REST.  REST and PARKED are successful no-ops (PARKED preserved); SLEWING
 * (including a pending SlewAndTrack continuation) and ERROR are rejected. */
MotorResultCode motors_tracking_stop(void) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* ERROR is rejected and the fault preserved. */
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* PARKED is a successful no-op preserving PARKED. */
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_OK;
    }
    /* SLEWING is rejected (a pending SlewAndTrack continuation must never report success
     * while it may still start tracking). */
    if (motors_state.status == MOTORS_STATUS_SLEWING) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    /* REST is a successful no-op. */
    if (motors_state.status != MOTORS_STATUS_TRACKING) {
        motors_control_unlock();
        return MOTOR_OK;
    }
    /* Ordinary session termination: install a controlled stop — a rapid deceleration curve to
     * zero (rapid motion) or a direct zero velocity (fine motion) — and mark the session as
     * stopping.  A pending configuration transition is cancelled first, so the stop hot-replaces
     * its in-flight deceleration.  The coordinator finalizes the session once the stop completes,
     * so this call returns without waiting for physical rest. */
    portENTER_CRITICAL(&motors_state_lock);
    s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
    portEXIT_CRITICAL(&motors_state_lock);
    if (motors_continuous_apply(0.0f, 0.0f, 0.0f, 0.0f) != MOTOR_OK) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    portENTER_CRITICAL(&motors_state_lock);
    s_tracking_stop_in_progress = true;
    portEXIT_CRITICAL(&motors_state_lock);
    motors_control_unlock();
    return MOTOR_OK;
}

/* =========================================================================
 * State snapshots and diagnostics
 * ========================================================================= */

/* One coherent motors-level snapshot for the STATE response (E483).  The generator, the
 * continuous-session components and the published state + lifecycle are read in a single
 * pass under the existing locks; the caller serializes the returned copy afterwards (no lock
 * is held across serialization). */
bool motors_state_snapshot(motors_state_snapshot_t *out) {
    if (out == NULL) {
        return false;
    }
    /* Capture the generator, the continuous components and the published state + lifecycle
     * under a single state-lock boundary (nested under the control mutex), so the fault path —
     * which holds state_lock then the generator's s_lock — cannot interleave between them
     * (E483).  Lock order: control → state → generator. */
    if (!motors_control_lock()) {
        return false;   /* cannot capture the continuous components coherently */
    }

    gen_axis_snapshot_t ra, dec;
    float base_ra, base_dec, man_ra, man_dec;
    bool cont_active, maintained;
    MotorsStatus status;
    bool uncertain;
    float ra_speed, dec_speed;
    uint32_t op_id;
    bool pos_done;
    motors_termination_reason_t term;
    float target_ra, target_dec;
    int policy, config;
    bool stopping;
    bool fine_active;
    uint32_t measurement_epoch;

    portENTER_CRITICAL(&motors_state_lock);
    gen_hw_axis_snapshots(&ra, &dec);   /* generator s_lock, nested under state_lock */
    base_ra = s_base_ra_dps;
    base_dec = s_base_dec_dps;
    man_ra = s_manual_ra_dps;
    man_dec = s_manual_dec_dps;
    cont_active = s_continuous_active;
    maintained = s_tracking_maintained;
    status = motors_state.status;
    uncertain = motors_state.position_uncertain;
    ra_speed = motors_state.ra_speed;
    dec_speed = motors_state.dec_speed;
    op_id = s_operation_id;
    pos_done = s_positioning_completed;
    term = s_termination_reason;
    target_ra = s_ra_limited_target_dps;
    target_dec = s_dec_limited_target_dps;
    policy = (int) s_continuous_policy;
    stopping = s_stop_requested;
    fine_active = s_slew_fine_correction_active;
    measurement_epoch = s_measurement_epoch;
    /* The active mechanical configuration is the configuration of the currently executing motion:
     * the continuous session's config, High for the principal finite slew and Fine for the residual
     * correction, or none while at rest.  It is distinct from the startup policy and from the
     * electrical chopper regime. */
    if (cont_active) {
        config = (int) s_active_motion_config;
    } else if (status == MOTORS_STATUS_SLEWING) {
        config = fine_active ? (int) CONTINUOUS_CONFIG_FINE : (int) CONTINUOUS_CONFIG_HIGH;
    } else {
        config = 2;   /* none */
    }
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();

    out->status = status;
    out->ra_steps = ra.executed;
    out->dec_steps = dec.executed;
    out->position_uncertain = uncertain;
    out->tracking_maintained = cont_active && maintained;
    out->move_axis_ra_active = man_ra != 0.0f;
    out->move_axis_dec_active = man_dec != 0.0f;
    out->pulse_guide_ra_active = ra.guide_active;
    out->pulse_guide_dec_active = dec.guide_active;
    out->at_home = !uncertain && ra.executed == 0 && dec.executed == 0;
    out->power = motors_has_power();   /* atomic bool */
    out->operation_id = op_id;
    out->positioning_completed = pos_done;
    out->termination_reason = term;

    if (cont_active && status == MOTORS_STATUS_TRACKING) {
        out->ra_velocity_dps = (float)((double) base_ra + (double) man_ra
                                       + axis_guide_velocity_dps(&ra));
        out->dec_velocity_dps = (float)((double) base_dec + (double) man_dec
                                        + axis_guide_velocity_dps(&dec));
    } else if (status == MOTORS_STATUS_SLEWING) {
        /* Finite positioning: the admitted signed cruise reference (E370/E376). */
        out->ra_velocity_dps = ra_speed;
        out->dec_velocity_dps = dec_speed;
    } else {
        out->ra_velocity_dps = 0.0f;
        out->dec_velocity_dps = 0.0f;
    }

    /* MA10 Fine/High reporting: the selected startup policy, the active configuration, the
     * limited target velocity and the instantaneous executed velocity. */
    out->selected_policy = policy;
    out->active_config = config;

    /* Limited target velocity: where the executing motion is heading (signed).  For a continuous
     * session it is the saturated base+manual target (already braking-limited at admission); for a
     * finite slew it is the signed cruise reference; after a controlled STOP admission it is zero
     * (the stopping trajectory has terminal velocity zero); otherwise zero.  It is NOT the original
     * client request (the firmware saturates immediately and does not retain it). */
    if (stopping) {
        out->ra_limited_dps = 0.0f;
        out->dec_limited_dps = 0.0f;
    } else if (cont_active && status == MOTORS_STATUS_TRACKING) {
        out->ra_limited_dps = target_ra;
        out->dec_limited_dps = target_dec;
    } else if (status == MOTORS_STATUS_SLEWING) {
        out->ra_limited_dps = ra_speed;
        out->dec_limited_dps = dec_speed;
    } else {
        out->ra_limited_dps = 0.0f;
        out->dec_limited_dps = 0.0f;
    }

    /* Executed velocity: the generator's instantaneous commanded velocity (the continuous base
     * component, after any transition including braking), meaningful for every motion type.  This
     * is a commanded generator reference, never measured physical motor velocity. */
    out->ra_exec_dps = (float) axis_executed_velocity_dps(&ra);
    out->dec_exec_dps = (float) axis_executed_velocity_dps(&dec);
    out->measurement_epoch = measurement_epoch;
    return true;
}

/* ── Principal operation lifecycle (D33/E375) ─────────────────────────────── */

/* The lifecycle state is guarded by motors_state_lock (E478), matching the asynchronous
 * fault path's lock.  Accessors take the spinlock briefly. */
uint32_t motors_operation_id(void) {
    portENTER_CRITICAL(&motors_state_lock);
    uint32_t id = s_operation_id;
    portEXIT_CRITICAL(&motors_state_lock);
    return id;
}

bool motors_positioning_completed(void) {
    portENTER_CRITICAL(&motors_state_lock);
    bool done = s_positioning_completed;
    portEXIT_CRITICAL(&motors_state_lock);
    return done;
}

motors_termination_reason_t motors_termination_reason(void) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_termination_reason_t reason = s_termination_reason;
    portEXIT_CRITICAL(&motors_state_lock);
    return reason;
}

/* Record a principal-operation termination reason under motors_state_lock.  The first
 * termination event owns the outcome: an ordinary STOPPED/LIMIT/COMPLETED publication must
 * not overwrite a FAULT that already invalidated the operation, and a later safety observation
 * must not rewrite an already-completed outcome (E478/E382). */
/* Record a principal-operation termination reason, assuming motors_state_lock is held.  The
 * first termination event owns the outcome: an ordinary STOPPED/LIMIT/COMPLETED publication must
 * not overwrite a FAULT that already invalidated the operation, and a later safety observation
 * must not rewrite an already-completed outcome (E478/E382). */
void motors_mark_termination_reason_locked(motors_termination_reason_t reason) {
    if (s_termination_reason == MOTORS_TERM_NONE) {
        s_termination_reason = reason;
    }
}

void motors_mark_termination_reason(motors_termination_reason_t reason) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_mark_termination_reason_locked(reason);
    portEXIT_CRITICAL(&motors_state_lock);
}

/* =========================================================================
 * PulseGuide
 * ========================================================================= */

/* Arm a PulseGuide correction on one axis (RA 0 / DEC 1).  Requires an active maintained
 * TRACKING session and no manual component on either axis (D28/§12). */
MotorResultCode motors_pulse_guide_start(int axis, float offset_dps, uint32_t duration_ms) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (!isfinite(offset_dps)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_PARKED;
    }
    /* PulseGuide requires maintained tracking and no active manual component on either
     * axis (D28/§12): rejected with INVALID_STATE, never deferred or queued, and the
     * rejection preserves every existing motion component. */
    bool maintained;
    continuous_config_t config;
    float manual_ra, manual_dec;
    bool pending;
    portENTER_CRITICAL(&motors_state_lock);
    maintained = s_tracking_maintained;
    config = s_active_motion_config;
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    pending = (s_pending_motion_config != CONTINUOUS_TRANSITION_NONE);
    portEXIT_CRITICAL(&motors_state_lock);
    if (!maintained || manual_ra != 0.0f || manual_dec != 0.0f) {
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;   /* projects to INVALID_STATE */
    }
    /* A configuration transition in flight means the generator is mid-deceleration; a timed guide
     * correction cannot compose with it and must never trigger a configuration change. */
    if (pending) {
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;
    }
    double h = gen_hw_tick_period();

    /* Quantize the candidate correction first, so the admission check below uses the
     * exact velocity the generator will execute (no float rounding at the boundary). */
    int64_t guide_d1;
    double timed_dps;
    if (!guide_quantize(offset_dps, &guide_d1, &timed_dps)) {
        motors_control_unlock();
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    int64_t duration_ticks = (int64_t) llround((double) duration_ms / 1000.0 / h);

    /* The guide runs inside the established continuous session (PulseGuide requires
     * maintained tracking) and never changes its configuration or MRES (MRES-002).  Reuse
     * the active session resolution and ceiling; never re-select from stored guide rates or
     * the incoming guide velocity. */
    gen_axis_snapshot_t snap;
    gen_hw_axis_snapshot(axis, &snap);
    uint16_t guide_mres = motors_microsteps_active();
    const float guide_ceiling = continuous_config_ceiling(config);

    /* Budget check BEFORE publishing anything: validate the four reachable
     * combinations (B, B+M, B+P, B+M+P) with the candidate timed correction.  A rejected
     * candidate leaves the existing correction and its remaining duration untouched. */
    {
        float base = (axis == AXIS_RA) ? s_base_ra_dps : s_base_dec_dps;
        float manual = (axis == AXIS_RA) ? s_manual_ra_dps : s_manual_dec_dps;
        float exec = (float) axis_executed_velocity_dps(&snap);
        if (!continuous_combinations_fit(base, manual, timed_dps, guide_mres, guide_ceiling)
            || !continuous_combinations_fit(exec, 0.0f, timed_dps, guide_mres, guide_ceiling)) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    }

    /* Publish only after the viability checks pass: start an idle axis at zero velocity to carry
     * the pulse.  The guide never changes the session's MRES or chopper configuration (MRES-002 /
     * MA10): it reuses the already-active resolution and chopper. */
    if (!snap.running) {
        if (!gen_hw_load_velocity(axis, 0.0, h, motors_steps_per_pulse())) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
    }

    if (!gen_hw_guide(axis, guide_d1, duration_ticks)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.guide_truncated = false;
    motors_measurement_epoch_bump_locked();   /* a guide started: measurement conditions changed */
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    if (motors_motion_task_handle) {
        xTaskNotifyGive(motors_motion_task_handle);   /* park the guide once it expires */
    }
    return MOTOR_OK;
}

/* =========================================================================
 * Coordinator and task lifecycle
 * ========================================================================= */

/* Remove the manual component of every expired renewable authorization, assuming
 * motors_state_lock is held (no control-mutex acquisition). */
static void continuous_expire_cleanup_locked(int64_t now) {
    if (s_move_axis_authorizations[AXIS_RA].id != 0 && s_move_axis_authorizations[AXIS_RA].deadline_us <= now) {
        s_manual_ra_dps = 0.0f;
        s_move_axis_authorizations[AXIS_RA].id = 0;
        s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
    }
    if (s_move_axis_authorizations[AXIS_DEC].id != 0 && s_move_axis_authorizations[AXIS_DEC].deadline_us <= now) {
        s_manual_dec_dps = 0.0f;
        s_move_axis_authorizations[AXIS_DEC].id = 0;
        s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
    }
}

/* Apply `target`'s resolution/chopper at confirmed rest and commit it as the verified physical
 * configuration, only after the hardware switch succeeds and the session/fault state revalidates.
 * Returns false on a latched fault (the fault path has already reset the session).  Control mutex
 * held, generator at rest. */
static bool switch_motion_config_at_rest(continuous_config_t target) {
    if (!apply_motion_configuration(target)) {
        return false;
    }
#ifdef HOST_TEST
    if (s_host_expire_on_switch) {
        s_host_expire_on_switch = false;
        portENTER_CRITICAL(&motors_state_lock);
        s_move_axis_authorizations[AXIS_RA].deadline_us = 0;
        s_move_axis_authorizations[AXIS_DEC].deadline_us = 0;
        portEXIT_CRITICAL(&motors_state_lock);
    }
#endif
    apply_generator_limits();
    portENTER_CRITICAL(&motors_state_lock);
    const bool ok = !motors_status_is_error(motors_state.status) && s_continuous_active;
    if (ok) {
        s_active_motion_config = target;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return ok;
}

/* Return a finished operation to READY and restore tracking — the coordinator
 * owns these transitions for both discrete operations and the MoveAxis session. */
static void coordinator_finalize_motion(void) {
    if (!motors_control_lock()) {
        return;
    }

    /* Park idle axes whose standalone guide has expired. */
    if (motors_state.status == MOTORS_STATUS_READY) {
        for (int axis = 0; axis < 2; axis++) {
            gen_axis_snapshot_t snap;
            gen_hw_axis_snapshot(axis, &snap);
            if (snap.running && !snap.finite && !snap.guide_active
                && snap.pending_q < CURVE_Q_ONE) {
                gen_hw_stop_axis(axis);
            }
        }
    }

    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshot(AXIS_RA, &ra);
    gen_hw_axis_snapshot(AXIS_DEC, &dec);

    /* A non-finite axis (MoveAxis or tracking) stopped at the limit: stop both
     * axes and return the mount to READY. */
    if ((!ra.finite && ra.finish == GEN_FINISH_LIMIT)
        || (!dec.finite && dec.finish == GEN_FINISH_LIMIT)) {
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            /* The generator did not confirm rest after the limit stop: latch a
             * fault rather than publishing READY over a still-moving axis. */
            motors_enter_hardware_fault("limit stop: rest timeout");
            motors_control_unlock();
            return;
        }

        /* The continuous session ended at the limit. */
        motors_continuous_reset();
        motors_mark_termination_reason(MOTORS_TERM_LIMIT);

        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);

        motors_control_unlock();
        return;
    }

    /* An unexpected limit termination during a finite move cancels the whole
     * operation immediately (D18): stop the other axis too rather than waiting for
     * it to finish independently, and return to READY with no tracking restore.  A
     * normal completion at an admitted representable boundary destination finishes
     * with GEN_FINISH_DESTINATION and is unaffected. */
    if ((ra.finite && ra.finish == GEN_FINISH_LIMIT)
        || (dec.finite && dec.finish == GEN_FINISH_LIMIT)) {
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("limit termination: rest timeout");
            motors_control_unlock();
            return;
        }
        motors_continuous_reset();
        portENTER_CRITICAL(&motors_state_lock);
        motors_slew_and_track_clear_locked();
        motors_mark_termination_reason_locked(MOTORS_TERM_LIMIT);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    /* D23: a MoveAxis-initiated (non-maintained) continuous session ends once its last
     * correction (manual + timed) has ended, after a confirmed safe stop.  A maintained
     * session with a temporary zero effective velocity must NOT terminate, so this branch
     * is guarded by !s_tracking_maintained.  The session is always created with a manual
     * correction, so this fires only once that correction was released and any surviving
     * timed correction has expired. */
    if (s_continuous_active && !s_tracking_maintained
        && s_manual_ra_dps == 0.0f && s_manual_dec_dps == 0.0f
        && !ra.guide_active && !dec.guide_active) {
        /* Ordinary session completion: wait for the controlled stop (a rapid deceleration curve
         * or a settled fine zero velocity) before the final stop, so the mechanical configuration
         * stays active until generator rest. */
        if (!generator_motion_done()) {
            motors_control_unlock();
            return;   /* the coordinator polls again; the generator finishes the stop */
        }
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("session end: rest timeout");
            motors_control_unlock();
            return;
        }
        motors_continuous_reset();
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    /* Controlled STOP of a maintained session (TRACKING_STOP): the stopping curve was installed
     * at admission and this returns only once the generator has decelerated to rest.  A limit
     * termination pending on either axis is handled by the branches above (which run first). */
    if (s_tracking_stop_in_progress) {
        if (!generator_motion_done()) {
            motors_control_unlock();
            return;   /* the coordinator polls again; the generator finishes the stop */
        }
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("tracking stop rest timeout");
            motors_control_unlock();
            return;
        }
        motors_continuous_reset();
        motors_mark_termination_reason(MOTORS_TERM_STOPPED);
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    /* Controlled STOP (the STOP command during rapid motion): finalize once the stopping curves
     * have decelerated the axes to rest.  A limit finish is handled by the branches above, which
     * run first. */
    if (s_stop_requested) {
        if (!generator_motion_done()) {
            motors_control_unlock();
            return;   /* the coordinator polls again; the generator finishes the stop */
        }
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("controlled stop rest timeout");
            motors_control_unlock();
            return;
        }
        motors_continuous_reset();
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        s_stop_requested = false;
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    /* Configuration transition resume: the generator has decelerated to rest under a pending
     * switch.  Apply the MRES/chopper change at confirmed rest, then re-publish the preserved
     * base + manual components.  Runs after the limit/stop/session-end branches above, all of
     * which reset the session (and clear the pending switch), so a protective termination is
     * never followed by a switch-and-resume. */
    continuous_transition_t transition_pending;
    portENTER_CRITICAL(&motors_state_lock);
    transition_pending = s_pending_motion_config;
    portEXIT_CRITICAL(&motors_state_lock);

    if (transition_pending != CONTINUOUS_TRANSITION_NONE) {
        if (!generator_motion_done()) {
            motors_control_unlock();
            return;   /* still decelerating; poll again */
        }
#ifdef HOST_TEST
        if (s_host_force_limit_in_resume) {
            s_host_force_limit_in_resume = false;
            gen_hw_force_limit_finish(AXIS_RA);
        }
#endif
        /* Stop the still-moving axes while preserving any limit the ISR recorded after the initial
         * snapshots (LIMIT precedence): a pending limit must not be followed by a configuration
         * switch or a resume — the next poll's limit branch finalizes it. */
        if (gen_hw_stop_preserve_limit()) {
            motors_control_unlock();
            return;
        }
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("transition rest timeout");
            motors_control_unlock();
            return;
        }

        continuous_config_t target;
        bool switching;
        portENTER_CRITICAL(&motors_state_lock);
        /* Revalidate session + fault state: a fault that reset the session during the deceleration
         * must not be followed by a resume. */
        if (motors_status_is_error(motors_state.status) || !s_continuous_active) {
            s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
            portEXIT_CRITICAL(&motors_state_lock);
            motors_control_unlock();
            return;
        }
        continuous_expire_cleanup_locked(esp_timer_get_time());
        /* A promotion whose manual has already expired no longer needs High: cancel the switch and
         * resume at the current (Fine) configuration. */
        target = (continuous_config_t) s_pending_motion_config;
        if (target == CONTINUOUS_CONFIG_HIGH
            && s_manual_ra_dps == 0.0f && s_manual_dec_dps == 0.0f) {
            target = s_active_motion_config;
        }
        switching = (target != s_active_motion_config);
        s_pending_motion_config = CONTINUOUS_TRANSITION_NONE;
        portEXIT_CRITICAL(&motors_state_lock);

        /* Apply the switch (if any) and commit the physical configuration only after a successful
         * hardware switch + session/fault revalidation. */
        if (switching && !switch_motion_config_at_rest(target)) {
            motors_control_unlock();
            return;   /* hardware fault already latched; the fault path reset the session */
        }

        /* Revalidate authorization deadlines after the (possibly blocking) TMC switch, remove any
         * expired manual component, and resume with the resulting components — never stale copies
         * captured before the switch. */
        float base_ra, base_dec, man_ra, man_dec;
        bool restore;
        portENTER_CRITICAL(&motors_state_lock);
        bool clean = !motors_status_is_error(motors_state.status) && s_continuous_active;
        continuous_expire_cleanup_locked(esp_timer_get_time());
        base_ra = s_base_ra_dps;
        base_dec = s_base_dec_dps;
        man_ra = s_manual_ra_dps;
        man_dec = s_manual_dec_dps;
        /* A promotion whose manual expired during the switch must restore the tracking
         * configuration rather than resume at High with no manual. */
        restore = (s_active_motion_config == CONTINUOUS_CONFIG_HIGH
                   && s_tracking_motion_config == CONTINUOUS_CONFIG_FINE
                   && man_ra == 0.0f && man_dec == 0.0f);
        portEXIT_CRITICAL(&motors_state_lock);

        if (!clean) {
            motors_control_unlock();
            return;
        }

        if (restore) {
            /* Still at rest: switch back to the tracking configuration before resuming. */
            if (!switch_motion_config_at_rest(CONTINUOUS_CONFIG_FINE)) {
                motors_control_unlock();
                return;
            }
        }

        if (motors_continuous_apply(base_ra, base_dec, man_ra, man_dec) != MOTOR_OK) {
            if (!mount_is_in_error()) {
                motors_enter_hardware_fault("transition resume failed");
            }
        }
        motors_control_unlock();
        return;
    }

    if (ra.running || dec.running) {
        /* TEMPORARY stuck detection: a finite trajectory should never stay running
         * this long.  Log the generator state once per minute of continuous
         * running so a stuck axis can be diagnosed on hardware.  Remove after the
         * root cause is fixed. */
        if (s_running_since_us == 0) {
            s_running_since_us = (int64_t) esp_timer_get_time();
        } else if ((int64_t) esp_timer_get_time() - s_running_since_us
                   > 60LL * 1000000LL) {
            ESP_LOGW(TAG,
                     "generator stuck: ra(run=%d fin=%d pulse=%d finish=%d "
                     "exec=%lld pend=%lld seg=%d/%d t=%lld/%lld q=%u "
                     "orig=%lld dest=%lld) "
                     "dec(run=%d fin=%d pulse=%d finish=%d "
                     "exec=%lld pend=%lld seg=%d/%d t=%lld/%lld q=%u "
                     "orig=%lld dest=%lld)",
                     (int) ra.running, (int) ra.finite, (int) ra.pulse_high,
                     (int) ra.finish, (long long) ra.executed,
                     (long long) (ra.pending_q / CURVE_Q_ONE),
                     (int) ra.seg, (int) ra.count, (long long) ra.t,
                     (long long) ra.n_total, (unsigned) ra.quantum,
                     (long long) (ra.origin_q / CURVE_Q_ONE),
                     (long long) (ra.dest_q / CURVE_Q_ONE),
                     (int) dec.running, (int) dec.finite, (int) dec.pulse_high,
                     (int) dec.finish, (long long) dec.executed,
                     (long long) (dec.pending_q / CURVE_Q_ONE),
                     (int) dec.seg, (int) dec.count, (long long) dec.t,
                     (long long) dec.n_total, (unsigned) dec.quantum,
                     (long long) (dec.origin_q / CURVE_Q_ONE),
                     (long long) (dec.dest_q / CURVE_Q_ONE));
            s_running_since_us = (int64_t) esp_timer_get_time();
        }
        motors_control_unlock();
        return;   /* still in flight */
    }

    /* Both axes at rest: the continuous-running window closes. */
    s_running_since_us = 0;

    bool active;
    bool pending;
    float track_ra, track_dec;
    portENTER_CRITICAL(&motors_state_lock);
    active = finite_positioning_active_locked();
    pending = s_slew_and_track_pending;
    track_ra = s_slew_and_track_ra_dps;
    track_dec = s_slew_and_track_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Finite-operation completion only: the generator has reached the High-grid
     * destination it was loaded with, and its executed counter is the single source
     * of the actual position.  A STOP, fault or limit termination already cleared
     * `active`, and a MoveAxis session completion never sets it, so neither runs the
     * completion path below.  A finite move is corrected by a residual Fine move to the
     * Fine-representable destination (see apply_fine_correction). */

    /* Residual Fine correction: after the High principal move landed on the High grid, correct it
     * to the Fine-representable destination at the existing Fine configuration.  The residual is
     * recomputed from the authoritative refreshed executed position (not the admission prediction).
     * Gated by `active` so an aborted operation (whose STOP/limit/fault path cleared `active`)
     * never triggers a stale correction. */
    if (active && s_slew_fine_correction_pending) {
        s_slew_fine_correction_pending = false;
        motors_refresh_position();
        int64_t residual_ra = s_ra_slew_fine_destination_steps - motors_state.ra_steps;
        int64_t residual_dec = s_dec_slew_fine_destination_steps - motors_state.dec_steps;
        if (residual_ra != 0 || residual_dec != 0) {
            if (!apply_fine_correction(residual_ra, residual_dec)) {
                motors_enter_hardware_fault("fine correction failed");
            } else {
                portENTER_CRITICAL(&motors_state_lock);
                s_slew_fine_correction_active = true;   /* report Fine during the residual correction */
                portEXIT_CRITICAL(&motors_state_lock);
            }
            motors_control_unlock();
            return;
        }
        /* No residual remains: fall through to finalization without a correction. */
    }

    /* The finite operation (principal + residual correction) is complete: clear the pending
     * SlewAndTrack intent and the correction indicator so the snapshot reports the
     * post-completion configuration. */
    portENTER_CRITICAL(&motors_state_lock);
    motors_slew_and_track_clear_locked();
    s_slew_fine_correction_active = false;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Definitive-destination verification: after successful final positioning the executed
     * position must match the admitted Fine-representable destination.  A mismatch is a fault,
     * never a fabricated successful completion (the counters are the single source of truth). */
    if (active) {
        motors_refresh_position();
        if (motors_state.ra_steps != s_ra_slew_fine_destination_steps || motors_state.dec_steps != s_dec_slew_fine_destination_steps) {
            motors_enter_hardware_fault("finite destination verification failed");
            motors_control_unlock();
            return;
        }
    }

    if (active && pending) {
        /* Establish the explicitly requested maintained tracking session (D17).  The
         * positioning-completed outcome is published only after the full composite succeeds
         * (E477); a failure is a fault, never an ordinary success, and leaves
         * positioning_completed false. */
        if (tracking_establish(track_ra, track_dec, 0)) {
            lifecycle_mark_positioning_completed();
        } else if (!mount_is_in_error()) {
            motors_enter_hardware_fault("SlewAndTrack tracking establish failed");
        }
    } else if (active) {
        /* Finite operation with no tracking to restore → READY (normal completion). */
        lifecycle_mark_positioning_completed();
        motors_mark_termination_reason(MOTORS_TERM_COMPLETED);
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }

    motors_control_unlock();
}

/* The coordinator loop: surface generator faults and finish operations as the
 * generator notifies or the poll elapses. */
static void motors_motion_task_run(void *arg) {
    (void) arg;

    gen_hw_set_notify_task(xTaskGetCurrentTaskHandle());

    while (true) {
        if (gen_hw_fault()) {
            gen_hw_log_fault();
            motors_enter_hardware_fault("generator fault");
        }

        /* Remove the manual component of any expired renewable authorization before
         * finalization, so the D23 branch sees the post-expiry correction state. */
        motors_move_axis_expire_check();

        /* Install a braking curve for any open-ended rapid motion approaching a limit. */
        continuous_braking_check();

        /* Finish operations and park expired guides; may block briefly against a
         * concurrent request. */
        coordinator_finalize_motion();

        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MOTION_COORDINATOR_POLL_MS));
    }
}

/* Stop the generator immediately (the STOP/PARK abort) and wake the coordinator. */
void motors_motion_stop(void) {
    gen_hw_stop();
    if (motors_motion_task_handle) {
        xTaskNotifyGive(motors_motion_task_handle);
    }
}

/* Create the coordinator task. */
esp_err_t motors_motion_task_init(void) {
    if (xTaskCreatePinnedToCore(
        motors_motion_task_run,
        "motors_motion",
        MOTION_TASK_STACK_WORDS,
        NULL,
        MOTION_TASK_PRIORITY,
        &motors_motion_task_handle,
        1) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create motion task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
