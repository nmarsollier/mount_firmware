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

static const char *TAG = "MOTORS_MOTION_TASK";

#define MOTION_TASK_STACK_WORDS 4096
#define MOTION_TASK_PRIORITY    23

/* Coordinator cadence when no notification arrives (guide expiry, rest). */
#define MOTION_COORDINATOR_POLL_MS 50

/* Bounded window to confirm rest before publishing READY/PARKED/STOP. */
#define MOTION_REST_TIMEOUT_MS 200

TaskHandle_t motors_motion_task_handle = NULL;

/* TEMPORARY: wall-clock (µs) when the generator was last seen running; 0 while at
 * rest.  Used only by the stuck diagnostic. */
static int64_t s_running_since_us = 0;

/* =========================================================================
 * Common helpers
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
static bool motors_error_latched(void) {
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
    *timed_dps_out = curve_q_to_double(d1) / h * axis_deg_per_step();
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
    if (v_max_dps <= 0.0f || !isfinite(v_max_dps)) {
        return false;
    }
    double h = gen_hw_tick_period();
    return curve_plan_finite(distance,
                             motors_dps_to_steps_per_s(v_max_dps),
                             motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2),
                             motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2),
                             h, traj);
}

/* Peak pulse rate (Hz) of a planned trajectory at `quantum`; 0 for an empty one. */
static double traj_peak_hz(const curve_trajectory_t *traj, uint32_t quantum) {
    if (traj->count == 0) {
        return 0.0;
    }
    return curve_q_to_double(traj->v_peak_d1) / (gen_hw_tick_period() * (double) quantum);
}

/* ── Generalized fine positioning ──────────────────────────────────────────
 *
 * A finite move has two phases: a primary displacement at the speed-policy
 * resolution, then a fine correction at the finest resolution (MRES 128,
 * quantum 2) that removes the residual between the primary's landing point and
 * the definitive destination.  The definitive destination is fixed at admission
 * — the closest representable position to the clamped target, on the
 * finest-resolution grid anchored at the actual executed start — and stays
 * invariant for the whole operation.  The correction is internal to the finite
 * move: no separate command and no exact-position flag.  HOME (target 0,0)
 * reaches the exact canonical origin through the same mechanism.
 */
typedef enum {
    FINE_NONE,      /* the primary already reached the definitive destination */
    FINE_PUBLISHED, /* the fine correction was published */
    FINE_FAILED,    /* the correction could not be planned/configured/published */
} FineResult;

static int64_t s_fine_def_ra;   /* definitive destination (fixed at admission) */
static int64_t s_fine_def_dec;
static bool    s_fine_armed;    /* primary published; fine correction pending */

/* Publish the fine correction at the finest resolution, moving the residual
 * between the executed (primary) position and the definitive destination.  The
 * destination is the invariant admitted at admission; it is never re-derived
 * from the executed position here. */
static FineResult fine_correction_publish(void) {
    motors_refresh_position();
    int64_t ra_res = s_fine_def_ra - motors_state.ra_steps;
    int64_t dec_res = s_fine_def_dec - motors_state.dec_steps;
    if (ra_res == 0 && dec_res == 0) {
        return FINE_NONE;
    }

    const uint16_t fine_m = MOTORS_MAX_MICROSTEPS;                 /* 128 */
    const int64_t  fine_q = (int64_t)(AXIS_CANONICAL_MICROSTEPS / fine_m);  /* 2 */

    /* Size the correction velocity from the normal pulse budget with the same
     * ~10% headroom the refined HOME used, then cap it at the profile's mechanical
     * slew ceiling: the finest resolution has the highest pulse rate per deg/s, so
     * the correction never runs at the absolute budget nor above max_slew_dps. */
    float fine_v = (float)(0.9 * (double) GEN_NORMAL_PULSE_HZ
                           * (double) mount_profile.full_step_deg
                           / ((double) mount_profile.gear_ratio * (double) fine_m));
    if (fine_v > mount_profile.max_slew_dps) {
        fine_v = mount_profile.max_slew_dps;
    }

    curve_trajectory_t ra_traj, dec_traj;
    bool planned = false;
    int attempts = 0;
    while (attempts++ < 4) {
        if (!plan_finite_axis(ra_res, fine_v, &ra_traj)
            || !plan_finite_axis(dec_res, fine_v, &dec_traj)) {
            return FINE_FAILED;
        }
        if (traj_peak_hz(&ra_traj, (uint32_t) fine_q)
                <= 0.9 * (double) GEN_NORMAL_PULSE_HZ
            && traj_peak_hz(&dec_traj, (uint32_t) fine_q)
                <= 0.9 * (double) GEN_NORMAL_PULSE_HZ) {
            planned = true;
            break;
        }
        fine_v *= 0.98f;   /* absorb planner tick quantization only */
    }
    if (!planned) {
        return FINE_FAILED;
    }
    if (!motors_microsteps_apply(fine_m)) {
        return FINE_FAILED;
    }
    if ((ra_res != 0 && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, (uint32_t) fine_q))
        || (dec_res != 0 && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, (uint32_t) fine_q))) {
        motors_enter_hardware_fault("fine correction trajectory load failed");
        return FINE_FAILED;
    }
    return FINE_PUBLISHED;
}

/* ── Unified continuous session ────────────────────────────────────────────
 *
 * One continuous-motion mechanism per axis composing signed base, manual and timed
 * velocities: effective = base + manual, with the timed correction owned by the generator
 * (guide).  MRES and chopper are fixed for the session; hot base/manual updates only
 * re-publish the effective velocity (D15/D16/D22/D29).
 *
 * The motors layer retains the authoritative admitted base and manual components so each
 * can be updated independently without replacing the other.
 */

/* Admitted continuous-session components.  Guarded by motors_state_lock so the asynchronous
 * fault path (which holds motors_state_lock, not the control mutex) can clear them atomically
 * with the ERROR latch, and so the STATE snapshot can read them coherently (E483). */
static float s_base_ra_dps, s_base_dec_dps;      /* admitted base velocities (deg/s) */
static float s_manual_ra_dps, s_manual_dec_dps;  /* admitted manual corrections (deg/s) */
static bool  s_continuous_active;                 /* a continuous session is admitted */
static bool  s_continuous_maintained;             /* D23: true = maintained, false = MoveAxis-initiated */

/* Renewable MoveAxis authorization (D24/D30), per axis.  Guarded by motors_state_lock, like
 * the admitted manual components.  `id == 0` means no renewable authorization. */
static motors_move_axis_auth_t s_auth[2];         /* [AXIS_RA], [AXIS_DEC] */

/* Principal operation lifecycle (D33/E375), internal; wire projection deferred to MOUNT v3.
 * Guarded by motors_state_lock (E478), matching the asynchronous fault path's lock. */
static uint32_t s_operation_id;
static bool     s_positioning_completed;
static motors_termination_reason_t s_termination_reason;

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

/* Signed active timed-correction velocity (deg/s) from a snapshot; 0 when inactive.
 * Double-precision so the D22 admission never loses Q28.36 resolution at the
 * pulse-budget boundary. */
static double continuous_timed_dps(const gen_axis_snapshot_t *snap) {
    if (snap->guide_d1 == 0) {
        return 0.0;
    }
    double steps_per_s = curve_q_to_double(snap->guide_d1) / gen_hw_tick_period();
    return steps_per_s * axis_deg_per_step();
}

/* True when the four reachable combinations (B, B+M, B+P, B+M+P) all fit the given
 * resolution's pulse budget, using actual signed velocities (no sum-of-absolute-values).
 * The sums are computed in double so a boundary combination is not rounded through a
 * float into an unsafe acceptance. */
static bool continuous_combinations_fit(float base, float manual, double timed,
                                        uint16_t mres) {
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
        /* Mechanical continuous ceiling (E488): every combination's absolute velocity must
         * not exceed the profile's admitted continuous ceiling, independently of the pulse
         * budget. */
        if (fabs(combos[i]) > (double) mount_profile.max_continuous_dps) {
            return false;
        }
        if (!motors_microsteps_fits(fabs(combos[i]), mres)) {
            return false;
        }
    }
    return true;
}

bool motors_continuous_begin(bool maintained) {
    /* Profile-owned dimensioning: the MRES is selected from mount_profile.continuous_mres_dps. */
    uint16_t m = motors_microsteps_select(mount_profile.continuous_mres_dps);
    if (m == 0) {
        ESP_LOGE(TAG, "continuous resolution infeasible");
        return false;
    }
    if (!motors_microsteps_apply(m) || !motors_chop_apply(TMC_CHOP_STEALTH)) {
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
    s_continuous_maintained = maintained;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

MotorResultCode motors_continuous_apply(float base_ra, float base_dec,
                                        float manual_ra, float manual_dec) {
    /* Refuse to publish a continuous velocity outside an admitted session (E483: read under
     * the state lock so the check is coherent with a concurrent fault cleanup). */
    bool active;
    portENTER_CRITICAL(&motors_state_lock);
    active = s_continuous_active;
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

    uint16_t mres = motors_microsteps_active();
    /* Validate the complete candidate before changing any accepted component. */
    if (!continuous_combinations_fit(base_ra, manual_ra, continuous_timed_dps(&ra_snap), mres)
        || !continuous_combinations_fit(base_dec, manual_dec, continuous_timed_dps(&dec_snap), mres)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Compute the effective velocity in double, the same representation the admission
     * check uses, so the published velocity matches the admitted velocity (E459). */
    const double eff_ra = (double) base_ra + (double) manual_ra;
    const double eff_dec = (double) base_dec + (double) manual_dec;

    double h = gen_hw_tick_period();
    uint32_t quantum = motors_steps_per_pulse();
    if (!gen_hw_load_velocity(AXIS_RA, motors_dps_to_steps_per_s(eff_ra), h, quantum)
        || !gen_hw_load_velocity(AXIS_DEC, motors_dps_to_steps_per_s(eff_dec), h, quantum)) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("continuous velocity load failed");
        }
        return MOTOR_ERR_HARDWARE_ERROR;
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
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Update the base velocity, preserving the admitted manual correction (D16). */
MotorResultCode motors_continuous_set_base(float base_ra, float base_dec) {
    float manual_ra, manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);
    return motors_continuous_apply(base_ra, base_dec, manual_ra, manual_dec);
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

/* Clear the continuous-session components, assuming motors_state_lock is held.  Used by the
 * asynchronous fault path (which already holds motors_state_lock) and by the control-locked
 * reset below. */
void motors_continuous_reset_locked(void) {
    s_base_ra_dps = 0.0f;
    s_base_dec_dps = 0.0f;
    s_manual_ra_dps = 0.0f;
    s_manual_dec_dps = 0.0f;
    s_continuous_active = false;
    s_continuous_maintained = false;
    /* Session termination invalidates any renewable manual authorization (D24). */
    s_auth[AXIS_RA].id = 0;
    s_auth[AXIS_RA].deadline_us = 0;
    s_auth[AXIS_DEC].id = 0;
    s_auth[AXIS_DEC].deadline_us = 0;
}

/* Clear the admitted continuous-session components and end the session (STOP / fault /
 * session termination).  Acquires motors_state_lock. */
void motors_continuous_reset(void) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_continuous_reset_locked();
    portEXIT_CRITICAL(&motors_state_lock);
}

/* ── Renewable MoveAxis authorization (D24/D30) ──────────────────────────── */

/* Establish or replace a renewable manual correction on one axis and its authorization,
 * atomically (E463).  The manual component is admitted and published before the
 * authorization is established, so a rejected request leaves the previous authorization,
 * deadline, and components untouched.  Acquires the control mutex internally. */
MotorResultCode motors_move_axis_authorize(int axis, float velocity_dps, uint32_t auth_id) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* PARKED blocks manual movement (D28); never establish motion from PARKED. */
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    /* E522: enforce the MoveAxis functional ceiling (mount_profile.max_manual_dps) before any
     * admission or publication side effect.  It is distinct from the profile's mechanical
     * continuous ceiling (max_continuous_dps) and the MRES dimensioning speed
     * (mount_profile.continuous_mres_dps); a manual correction above the ceiling is rejected, never
     * silently clamped, and never replaces an already-admitted correction or authorization.
     * The boundary is inclusive (±mount_profile.max_manual_dps admitted); cancellation
     * (velocity 0) is always admissible. */
    if (!isfinite(velocity_dps)
        || velocity_dps > mount_profile.max_manual_dps
        || velocity_dps < -mount_profile.max_manual_dps) {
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
    /* E472: refuse during an active finite operation so a manual correction can never
     * overwrite a running finite positioning trajectory (D28). */
    if (motors_active_op) {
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
            MotorResultCode rc = motors_continuous_set_manual(manual_ra, manual_dec);
            if (rc != MOTOR_OK) {
                /* The failure is a publication fault (already latched by
                 * motors_continuous_apply); the authorization is preserved, but the fault
                 * invalidates it. */
                motors_control_unlock();
                return rc;
            }
        }
        portENTER_CRITICAL(&motors_state_lock);
        s_auth[axis].id = 0;
        s_auth[axis].deadline_us = 0;
        portEXIT_CRITICAL(&motors_state_lock);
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
         * components on both axes.  Validate the complete post-cancellation candidate
         * (timed == 0) BEFORE any side effect, so a rejected request preserves the guides. */
        float base_ra, base_dec;
        portENTER_CRITICAL(&motors_state_lock);
        base_ra = s_base_ra_dps;
        base_dec = s_base_dec_dps;
        portEXIT_CRITICAL(&motors_state_lock);
        uint16_t mres = motors_microsteps_active();
        if (mres == 0
            || !continuous_combinations_fit(base_ra, manual_ra, 0.0, mres)
            || !continuous_combinations_fit(base_dec, manual_dec, 0.0, mres)) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }
        gen_hw_guide_cancel_all();
        rc = motors_continuous_set_manual(manual_ra, manual_dec);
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
    s_auth[axis].id = auth_id;
    s_auth[axis].deadline_us = esp_timer_get_time()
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
    valid = (s_auth[axis].id == auth_id && s_auth[axis].deadline_us > now);
    if (valid) {
        /* Valid renewal: a new absolute deadline.  No velocity republish, no session restart,
         * no MRES/chopper change. */
        s_auth[axis].deadline_us = now + (int64_t) MOTORS_MOVE_AXIS_AUTH_MS * 1000;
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
    ra_expired = (s_auth[AXIS_RA].id != 0
                  && s_auth[AXIS_RA].deadline_us <= now
                  && s_manual_ra_dps != 0.0f);
    dec_expired = (s_auth[AXIS_DEC].id != 0
                   && s_auth[AXIS_DEC].deadline_us <= now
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
    MotorResultCode rc = motors_continuous_set_manual(new_manual_ra, new_manual_dec);
    if (rc != MOTOR_OK) {
        /* A failed expiry publication is never silently ignored (E464). */
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("authorization expiry publish failed");
        }
        motors_control_unlock();
        return;
    }

    /* Invalidate the expired authorizations only after a successful removal. */
    portENTER_CRITICAL(&motors_state_lock);
    if (ra_expired) {
        s_auth[AXIS_RA].id = 0;
        s_auth[AXIS_RA].deadline_us = 0;
    }
    if (dec_expired) {
        s_auth[AXIS_DEC].id = 0;
        s_auth[AXIS_DEC].deadline_us = 0;
    }
    portEXIT_CRITICAL(&motors_state_lock);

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
    ra_auth = (s_auth[AXIS_RA].id != 0);
    dec_auth = (s_auth[AXIS_DEC].id != 0);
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
        MotorResultCode rc = motors_continuous_set_manual(new_manual_ra, new_manual_dec);
        if (rc != MOTOR_OK) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("authorization invalidation publish failed");
            }
            motors_control_unlock();
            return;   /* authorization records preserved on a failed removal (fault latched) */
        }
    }

    portENTER_CRITICAL(&motors_state_lock);
    if (ra_auth) {
        s_auth[AXIS_RA].id = 0;
        s_auth[AXIS_RA].deadline_us = 0;
    }
    if (dec_auth) {
        s_auth[AXIS_DEC].id = 0;
        s_auth[AXIS_DEC].deadline_us = 0;
    }
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
}

/* Read-only authorization observability (tests/diagnostics). */
uint32_t motors_move_axis_auth_id(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return 0;
    }
    uint32_t id;
    portENTER_CRITICAL(&motors_state_lock);
    id = s_auth[axis].id;
    portEXIT_CRITICAL(&motors_state_lock);
    return id;
}

int64_t motors_move_axis_auth_deadline(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return 0;
    }
    int64_t deadline_us;
    portENTER_CRITICAL(&motors_state_lock);
    deadline_us = s_auth[axis].deadline_us;
    portEXIT_CRITICAL(&motors_state_lock);
    return deadline_us;
}

#ifdef HOST_TEST
/* Host-test-only: mark one axis's renewable authorization as expired (deadline in the past) so
 * the coordinator's expiry check removes the manual component deterministically.  Not called
 * by production; exists to exercise the limit-vs-expiry ordering in the host suite. */
void motors_move_axis_auth_expire_now(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return;
    }
    portENTER_CRITICAL(&motors_state_lock);
    s_auth[axis].deadline_us = 0;
    portEXIT_CRITICAL(&motors_state_lock);
}
#endif

/* Admit a continuous session: wait for safe rest, select the profile-owned resolution and
 * publish the complete initial candidate (base + manual) in one atomic step — no intermediate
 * zero-base session (E478/E479).  `maintained` selects the D23 lifecycle.  The complete
 * initial candidate is validated against the dimensioning-selected resolution before any
 * configuration or movement side effect, so an ordinary rejected initial request leaves the
 * motor configuration, movement state and previously admitted components untouched.  The
 * caller holds the control mutex. */
MotorResultCode motors_continuous_start(bool maintained,
                                        float base_ra, float base_dec,
                                        float manual_ra, float manual_dec,
                                        uint32_t operation_id) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    uint16_t m = motors_microsteps_select(mount_profile.continuous_mres_dps);
    if (m == 0) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    /* Validate the complete initial candidate (base + manual) against the
     * dimensioning-selected resolution BEFORE any configuration or movement side
     * effect (E456).  A rejected initial request preserves the motor configuration, the
     * movement state and any previously admitted components. */
    if (!isfinite(base_ra) || !isfinite(base_dec)
        || !isfinite(manual_ra) || !isfinite(manual_dec)
        || !continuous_combinations_fit(base_ra, manual_ra, 0.0, m)
        || !continuous_combinations_fit(base_dec, manual_dec, 0.0, m)) {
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
    if (!motors_motion_admit(true, false)) {
        return MOTOR_ERR_BUSY;
    }
    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("continuous rest timeout");
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_continuous_begin(maintained)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* Publish the complete initial candidate (base + manual) in one step; it was already
     * validated above, so a failure here is a hardware fault, not an ordinary rejection.  A
     * failed publication resets the partially admitted session (E482). */
    MotorResultCode rc = motors_continuous_apply(base_ra, base_dec, manual_ra, manual_dec);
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
    motors_state.tracking = TRACKING_NONE;
    /* Commit the principal identity atomically with the admission (E478/E479): operation_id
     * 0 means the coordinator's composite tracking establishment, which never re-commits the
     * already-published composite identity. */
    if (operation_id != 0) {
        lifecycle_set_operation_locked(operation_id);
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Select and apply the tracking resolution (profile-owned dimensioning) with
 * StealthChop.  Returns false on an infeasible resolution or a failed driver switch. */
static bool tracking_begin(TrackingMode mode) {
    (void) mode;
    return motors_continuous_begin(true);
}

/* Start the tracking velocity on RA and mark the mount as tracking. */
static bool tracking_publish(TrackingMode mode) {
    float rate = motors_get_tracking_speed(mode);
    if (motors_continuous_apply(rate, 0.0f, 0.0f, 0.0f) != MOTOR_OK) {
        return false;
    }
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        /* A concurrent ERROR must not be overwritten. */
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    motors_state.ra_speed = rate;
    motors_state.dec_speed = 0.0f;
    motors_state.status = MOTORS_STATUS_TRACKING;
    motors_state.tracking = mode;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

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

/* =========================================================================
 * Direct motion functions
 * ========================================================================= */

/* Restore the state after a rejected slew admission (an infeasible request or a
 * planning failure, NOT a hardware fault): clear the active-operation marker and
 * resume the paused tracking (or return to READY).  The driver resolution was not
 * yet touched, so the tracking resolution is still the active one. */
static void slew_reject_restore(TrackingMode resume) {
    portENTER_CRITICAL(&motors_admission_lock);
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_admission_lock);

    if (resume != TRACKING_NONE) {
        if (!tracking_begin(resume) || !tracking_publish(resume)) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("tracking restore failed");
            }
        }
    } else {
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }
}

/* Move both axes to an absolute or relative target — the go-to, axis-move and
 * home path.  Tracking is paused for the move and restored afterwards.  The
 * caller holds the control mutex. */
static MotorResultCode slew_body(float ra_target_deg, float dec_target_deg,
                                 float ra_speed, float dec_speed,
                                 bool relative, float ra_delta, float dec_delta) {
    /* A go-to is exclusive and requires an open admission gate. */
    if (!motors_motion_admit(true, true)) {
        return MOTOR_ERR_BUSY;
    }

    /* Atomically check for a pending limit termination before pausing tracking or stopping:
     * a finite positioning must not erase a limit the coordinator has yet to process (D18/K.3.137).
     * Defer to the coordinator's limit branch instead. */
    if (gen_hw_stop_check_limit()) {
        portENTER_CRITICAL(&motors_admission_lock);
        motors_active_op = false;
        motors_resume_tracking = TRACKING_NONE;
        portEXIT_CRITICAL(&motors_admission_lock);
        return MOTOR_ERR_BUSY;
    }

    /* Pause tracking, remembering the mode to restore once the move completes.
     * A concurrent ERROR must not be overwritten. */
    TrackingMode resume = TRACKING_NONE;
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_state.status == MOTORS_STATUS_TRACKING
        && motors_state.tracking != TRACKING_NONE) {
        resume = motors_state.tracking;
    }
    motors_state.status = MOTORS_STATUS_SLEWING;
    motors_state.tracking = TRACKING_NONE;
    portEXIT_CRITICAL(&motors_state_lock);
    portENTER_CRITICAL(&motors_admission_lock);
    motors_resume_tracking = resume;
    portEXIT_CRITICAL(&motors_admission_lock);

    /* The generator was already stopped by gen_hw_stop_check_limit above. */
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("slew rest timeout");
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* Finite positioning replaces the previous continuous session (base, manual, renewable
     * authorizations).  The generator stop above already cancelled the timed guides. */
    motors_continuous_reset();

    motors_refresh_position();

    int64_t ra_target, dec_target;
    if (relative) {
        ra_target = motors_state.ra_steps + motors_deg_to_steps(ra_delta);
        dec_target = motors_state.dec_steps + motors_deg_to_steps(dec_delta);
    } else {
        ra_target = motors_deg_to_steps(ra_target_deg);
        dec_target = motors_deg_to_steps(dec_target_deg);
    }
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
    int64_t ra_dist_raw = ra_target - ra_start;
    int64_t dec_dist_raw = dec_target - dec_start;

    /* Exact HOME: the canonical origin (0,0) must be reachable exactly.  An odd
     * displacement (an odd starting position) cannot reach zero with the
     * supported pulse quanta (finest quantum 2), so it is rejected rather than
     * approximated. */
    if (ra_target == 0 && dec_target == 0
        && ((ra_dist_raw & 1) != 0 || (dec_dist_raw & 1) != 0)) {
        ESP_LOGE(TAG, "HOME origin not representable at the finest resolution");
        slew_reject_restore(resume);
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    int64_t ra_abs = (ra_dist_raw < 0) ? -ra_dist_raw : ra_dist_raw;
    int64_t dec_abs = (dec_dist_raw < 0) ? -dec_dist_raw : dec_dist_raw;

    /* Chopper mode follows the mechanical policy (SpreadCycle for large slews,
     * StealthChop otherwise), independently of the resolution.  HOME shares this
     * policy with every other Slew move. */
    bool spread = (fmaxf(motors_steps_to_deg(ra_abs),
                         motors_steps_to_deg(dec_abs))
                   > mount_profile.slew.gentle_distance_deg);

    /* The resolution is selected from the peak velocity each axis actually
     * reaches, common to both axes: a short triangular move peaks below the
     * cruise ceiling, so it can use a finer resolution.  Exact positioning is
     * completed afterwards by the internal fine correction, not by refining the
     * primary move's resolution. */
    float speed_cap = mount_profile.max_slew_dps;
    float ra_v = fminf(ra_speed, speed_cap);
    float dec_v = fminf(dec_speed, speed_cap);

    const double steps_per_deg = (double) AXIS_CANONICAL_MICROSTEPS
                                 * (double) mount_profile.gear_ratio
                                 / (double) mount_profile.full_step_deg;
    const double accel = motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2);
    const double decel = motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2);
    const double ra_peak = curve_peak_velocity(ra_dist_raw,
                                               motors_dps_to_steps_per_s(ra_v),
                                               accel, decel);
    const double dec_peak = curve_peak_velocity(dec_dist_raw,
                                                motors_dps_to_steps_per_s(dec_v),
                                                accel, decel);
    uint16_t m = motors_microsteps_select((float) (fmax(ra_peak, dec_peak) / steps_per_deg));
    if (m == 0) {
        ESP_LOGE(TAG, "slew resolution infeasible at minimum microsteps");
        slew_reject_restore(resume);
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Plan both definitive trajectories (after destination quantization) and
     * verify the peak pulse rate fits the budget before publishing either.  A
     * coarser resolution is retried when the definitive peak exceeds the budget. */
    curve_trajectory_t ra_traj, dec_traj;
    uint32_t quantum = 0;
    int64_t ra_dist = 0, dec_dist = 0;
    bool planned = false;
    int attempts = 0;
    while (m >= MOTORS_MIN_MICROSTEPS && attempts++ < 8) {
        quantum = (uint32_t) AXIS_CANONICAL_MICROSTEPS / (uint32_t) m;
        ra_dist = reachable_distance(ra_dist_raw, (int64_t) quantum,
                                     ra_lo, ra_hi, ra_start);
        dec_dist = reachable_distance(dec_dist_raw, (int64_t) quantum,
                                      dec_lo, dec_hi, dec_start);
        if (!plan_finite_axis(ra_dist, ra_v, &ra_traj)
            || !plan_finite_axis(dec_dist, dec_v, &dec_traj)) {
            break;
        }
        if (traj_peak_hz(&ra_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ
            && traj_peak_hz(&dec_traj, quantum) <= (double) GEN_NORMAL_PULSE_HZ) {
            planned = true;
            break;
        }
        if (m > MOTORS_MIN_MICROSTEPS) {
            m /= 2;          /* coarser resolution to fit the definitive peak */
        } else {
            break;
        }
    }
    if (!planned) {
        /* A mathematical impossibility detected before touching the drivers or
         * publishing any trajectory is a rejected request, not a hardware fault. */
        ESP_LOGE(TAG, "slew plan/verification failed at minimum microsteps");
        slew_reject_restore(resume);
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    if (!motors_microsteps_apply(m)
        || !motors_chop_apply(spread ? TMC_CHOP_SPREAD : TMC_CHOP_STEALTH)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    /* Definitive destination (fixed at admission): the closest representable
     * position to the clamped target on the finest-resolution grid anchored at the
     * actual executed start, clamped to the operational limits.  It stays
     * invariant for the whole operation: the fine correction targets it and the
     * final verification compares the executed position against it. */
    const int64_t fine_q = (int64_t)(AXIS_CANONICAL_MICROSTEPS / MOTORS_MAX_MICROSTEPS);
    s_fine_def_ra = ra_start + reachable_distance(ra_dist_raw, fine_q,
                                                  ra_lo, ra_hi, ra_start);
    s_fine_def_dec = dec_start + reachable_distance(dec_dist_raw, fine_q,
                                                    dec_lo, dec_hi, dec_start);
    s_fine_armed = true;

    if ((ra_dist != 0 && !gen_hw_load_trajectory(AXIS_RA, &ra_traj, quantum))
        || (dec_dist != 0 && !gen_hw_load_trajectory(AXIS_DEC, &dec_traj, quantum))) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("slew trajectory load failed");
        }
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    /* Admitted signed cruise reference (E370/E376): the direction of the planned displacement
     * signs the cruise velocity; a non-moving axis reports 0 (DEF-07 sign-loss fix). */
    motors_state.ra_speed = (ra_dist < 0) ? -ra_v : ((ra_dist > 0) ? ra_v : 0.0f);
    motors_state.dec_speed = (dec_dist < 0) ? -dec_v : ((dec_dist > 0) ? dec_v : 0.0f);
    portEXIT_CRITICAL(&motors_state_lock);

    /* A new principal finite operation owns the lifecycle, established only after successful
     * publication so an ordinary rejected request preserves the preceding identity/outcome
     * (E479/E480). */
    lifecycle_set_operation(0);

    return MOTOR_OK;
}

/* Move both axes to an absolute or relative target — the go-to, axis-move and home path.
 * Tracking is paused for the move and restored afterwards. */
MotorResultCode motors_motion_slew(float ra_target_deg, float dec_target_deg,
                                   float ra_speed, float dec_speed,
                                   bool relative, float ra_delta, float dec_delta) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    MotorResultCode rc = slew_body(ra_target_deg, dec_target_deg, ra_speed, dec_speed,
                                   relative, ra_delta, dec_delta);
    motors_control_unlock();
    return rc;
}

/* Validate the SlewAndTrack/tracking candidate (D29/D22) against the firmware-owned
 * dimensioning-selected resolution, before any movement or configuration side effect. */
static bool tracking_params_valid(float ra_dps, float dec_dps) {
    uint16_t m = motors_microsteps_select(mount_profile.continuous_mres_dps);
    if (m == 0) {
        return false;
    }
    if (!isfinite(ra_dps) || !isfinite(dec_dps)) {
        return false;
    }
    return continuous_combinations_fit(ra_dps, 0.0f, 0.0, m)
           && continuous_combinations_fit(dec_dps, 0.0f, 0.0, m);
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
     * positioning speed (E474: no gateway-controlled finite speed).  slew_body resets the
     * lifecycle for this new principal operation. */
    MotorResultCode rc = slew_body(ra_axis_deg, dec_axis_deg,
                                   mount_profile.max_slew_dps, mount_profile.max_slew_dps,
                                   false, 0.0f, 0.0f);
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

    /* An asynchronous fault that invalidated the operation after primary publication must not
     * be followed by stale pending intent or a lifecycle reset to NONE (E477/E479). */
    if (motors_has_hardware_fault() || motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* Establish the pending tracking intent atomically with the successful admission (only
     * when no fault intervened).  The dimensioning velocity is profile-owned. */
    portENTER_CRITICAL(&motors_admission_lock);
    motors_slew_and_track_pending = true;
    motors_slew_and_track_ra_dps = tracking_ra_dps;
    motors_slew_and_track_dec_dps = tracking_dec_dps;
    portEXIT_CRITICAL(&motors_admission_lock);

    motors_control_unlock();
    return MOTOR_OK;
}

/* Admit the absolute mechanical finite positioning operation (SLEW_TO, D14/E358): the
 * firmware owns the finite velocity (`max_slew_dps`); `operation_id` is the originating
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

    MotorResultCode rc = slew_body(ra_axis_deg, dec_axis_deg,
                                   mount_profile.max_slew_dps, mount_profile.max_slew_dps,
                                   false, 0.0f, 0.0f);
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

/* Admit or update a maintained continuous tracking session (unified TRACKING): the complete
 * candidate (dimensioning + signed base velocities) is validated before any side effect.  From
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
        /* Update the base velocities, preserving the manual and timed components; the complete
         * candidate is validated atomically before any committed change. */
        rc = motors_continuous_set_base(ra_dps, dec_dps);
        if (rc == MOTOR_OK) {
            /* Promote a MoveAxis-initiated session to maintained atomically with a final
             * validity check (E483): the fault path takes only motors_state_lock, so a fault
             * that reset the session between the base publication and here must not leave a
             * stale maintained flag (both readers of s_continuous_maintained mask it with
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
            s_continuous_maintained = true;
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
    /* TRACKING: defer to the coordinator when a limit termination is already pending, so
     * an ordinary stop never erases it (K.3.137).  The still-moving axes are stopped now,
     * preserving the limited axis's finish. */
    if (gen_hw_stop_preserve_limit()) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("tracking stop rest timeout");
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_continuous_reset();
    motors_mark_termination_reason(MOTORS_TERM_STOPPED);
    portENTER_CRITICAL(&motors_state_lock);
    if (!motors_status_is_error(motors_state.status)) {
        motors_state.status = MOTORS_STATUS_READY;
        motors_state.tracking = TRACKING_NONE;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    motors_control_unlock();
    return MOTOR_OK;
}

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

    portENTER_CRITICAL(&motors_state_lock);
    gen_hw_axis_snapshots(&ra, &dec);   /* generator s_lock, nested under state_lock */
    base_ra = s_base_ra_dps;
    base_dec = s_base_dec_dps;
    man_ra = s_manual_ra_dps;
    man_dec = s_manual_dec_dps;
    cont_active = s_continuous_active;
    maintained = s_continuous_maintained;
    status = motors_state.status;
    uncertain = motors_state.position_uncertain;
    ra_speed = motors_state.ra_speed;
    dec_speed = motors_state.dec_speed;
    op_id = s_operation_id;
    pos_done = s_positioning_completed;
    term = s_termination_reason;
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
                                       + continuous_timed_dps(&ra));
        out->dec_velocity_dps = (float)((double) base_dec + (double) man_dec
                                        + continuous_timed_dps(&dec));
    } else if (status == MOTORS_STATUS_SLEWING) {
        /* Finite positioning: the admitted signed cruise reference (E370/E376). */
        out->ra_velocity_dps = ra_speed;
        out->dec_velocity_dps = dec_speed;
    } else {
        out->ra_velocity_dps = 0.0f;
        out->dec_velocity_dps = 0.0f;
    }
    return true;
}

/* ── Principal operation lifecycle observability (D33/E375) ───────────────── */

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

/* Start or stop continuous tracking. */
MotorResultCode motors_motion_tracking(TrackingMode mode) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    gen_hw_stop();
    if (!motors_wait_generator_rest()) {
        motors_enter_hardware_fault("tracking rest timeout");
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!tracking_begin(mode)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    if (!tracking_publish(mode)) {
        if (!motors_error_latched()) {
            motors_enter_hardware_fault("tracking publish failed");
        }
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    /* A new principal tracking session owns the lifecycle (no v2 transaction id, E480). */
    lifecycle_set_operation(0);

    motors_control_unlock();
    return MOTOR_OK;
}

/* Apply a MoveAxis setpoint: open a manual session (pausing tracking) and
 * publish the velocity to the generator. */
static MotorResultCode move_axis_apply(float ra_speed, float dec_speed, bool new_session) {
    if (new_session) {
        TrackingMode saved = TRACKING_NONE;
        portENTER_CRITICAL(&motors_state_lock);
        if (motors_status_is_error(motors_state.status)) {
            /* A concurrent ERROR must not be overwritten. */
            portEXIT_CRITICAL(&motors_state_lock);
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        if (motors_state.status == MOTORS_STATUS_TRACKING
            && motors_state.tracking != TRACKING_NONE) {
            saved = motors_state.tracking;
        }
        motors_state.status = MOTORS_STATUS_SLEWING;
        motors_state.tracking = TRACKING_NONE;
        portEXIT_CRITICAL(&motors_state_lock);
        if (saved != TRACKING_NONE) {
            portENTER_CRITICAL(&motors_admission_lock);
            if (motors_manual_move) {
                motors_saved_tracking = saved;
            }
            portEXIT_CRITICAL(&motors_admission_lock);
        }
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("move axis rest timeout");
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        /* The manual session's resolution is selected from the profile-owned continuous
         * dimensioning speed (mount_profile.continuous_mres_dps), so any admissible setpoint
         * (up to the mount_profile.max_manual_dps functional limit) never needs a mid-session
         * reconfiguration.  This is a MoveAxis-initiated (non-maintained) session per D23. */
        if (!motors_continuous_begin(false)) {
            return MOTOR_ERR_HARDWARE_ERROR;
        }
    }

    MotorResultCode rc = motors_continuous_apply(0.0f, 0.0f, ra_speed, dec_speed);
    if (rc != MOTOR_OK) {
        return rc;
    }

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_speed = fabsf(ra_speed);
    motors_state.dec_speed = fabsf(dec_speed);
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
}

/* Drive both axes continuously at manual rates (MoveAxis / joystick). */
MotorResultCode motors_motion_move_axis(float ra_speed, float dec_speed) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    bool new_session;
    portENTER_CRITICAL(&motors_admission_lock);
    new_session = !motors_manual_move;
    motors_manual_setpoint_under_lock(ra_speed, dec_speed);
    portEXIT_CRITICAL(&motors_admission_lock);

    MotorResultCode rc = move_axis_apply(ra_speed, dec_speed, new_session);
    motors_control_unlock();
    return rc;
}

/* Drive a single axis continuously, preserving the other axis's rate. */
MotorResultCode motors_motion_move_axis_rate(int axis, float rate) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_motion_admit(true, false)) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }

    /* Read the other axis, modify this one and decide (finish / update / open)
     * as one atomic step. */
    bool new_session = false;
    bool finalize = false;
    TrackingMode restore = TRACKING_NONE;
    float ra_new, dec_new;
    portENTER_CRITICAL(&motors_admission_lock);
    {
        float other = motors_manual_move
                      ? ((axis == 0) ? motors_move_axis_dec_dps : motors_move_axis_ra_dps)
                      : 0.0f;
        ra_new = (axis == 0) ? rate : other;
        dec_new = (axis == 1) ? rate : other;

        if (ra_new == 0.0f && dec_new == 0.0f) {
            if (motors_manual_move) {
                finalize = true;
                motors_manual_invalidate_locked(&restore);
            }
            /* else: redundant zero with no session — a no-op. */
        } else {
            new_session = !motors_manual_move;
            motors_manual_setpoint_under_lock(ra_new, dec_new);
        }
    }
    portEXIT_CRITICAL(&motors_admission_lock);

    if (finalize) {
        /* Both axes stopped — finish the manual session. */
        MotorResultCode rc = motors_manual_finish(restore);
        motors_control_unlock();
        return rc;
    }

    if (ra_new == 0.0f && dec_new == 0.0f) {
        /* Redundant zero with no session: do not cancel tracking or guiding. */
        motors_control_unlock();
        return MOTOR_OK;
    }

    MotorResultCode rc = move_axis_apply(ra_new, dec_new, new_session);
    motors_control_unlock();
    return rc;
}

/* Apply a short PulseGuide correction on one axis. */
MotorResultCode motors_motion_guide(int axis, float offset_dps, uint32_t duration_ms) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (!isfinite(offset_dps)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* PulseGuide requires maintained tracking and no active manual component on either
     * axis (D28/§12): rejected with INVALID_STATE, never deferred or queued, and the
     * rejection preserves every existing motion component. */
    bool maintained;
    float manual_ra, manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    maintained = s_continuous_maintained;
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);
    if (!maintained || manual_ra != 0.0f || manual_dec != 0.0f) {
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;   /* projects to INVALID_STATE */
    }
    /* A guide is refused while another operation is active, so the microstep
     * resolution is never switched mid-operation. */
    if (!motors_guide_admit()) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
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

    /* The resolution that will carry this guide: a freshly selected one when both
     * axes are idle, otherwise the one already active (an in-flight correction on
     * the other axis is never interrupted by a reconfiguration). */
    gen_axis_snapshot_t snap;
    gen_hw_axis_snapshot(axis, &snap);
    uint16_t guide_mres;
    if (!snap.running) {
        gen_axis_snapshot_t other;
        gen_hw_axis_snapshot(axis ^ 1, &other);
        if (!other.running) {
            MotorsGuideRates guides = motors_get_guide_rates();
            guide_mres = motors_microsteps_select(fmaxf(guides.ra, guides.dec));
        } else {
            guide_mres = motors_microsteps_active();
        }
    } else {
        guide_mres = motors_microsteps_active();
    }

    /* Budget check BEFORE publishing anything: validate the four reachable
     * combinations (B, B+M, B+P, B+M+P) with the candidate timed correction.  A rejected
     * candidate leaves the existing correction and its remaining duration untouched. */
    {
        float base = (axis == AXIS_RA) ? s_base_ra_dps : s_base_dec_dps;
        float manual = (axis == AXIS_RA) ? s_manual_ra_dps : s_manual_dec_dps;
        if (!continuous_combinations_fit(base, manual, timed_dps, guide_mres)) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    }

    /* Publish only after the viability checks pass: select the resolution (a
     * no-op when already active) and start an idle axis at zero velocity to
     * carry the pulse.  A rejected guide never touches the generator. */
    if (!snap.running) {
        if (!motors_microsteps_apply(guide_mres)
            || !motors_chop_apply(TMC_CHOP_STEALTH)) {
            motors_control_unlock();
            return MOTOR_ERR_HARDWARE_ERROR;
        }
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
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
    if (motors_motion_task_handle) {
        xTaskNotifyGive(motors_motion_task_handle);   /* park the guide once it expires */
    }
    return MOTOR_OK;
}

/* =========================================================================
 * Coordinator
 * ========================================================================= */

/* Return a finished operation to READY and restore tracking — the coordinator
 * owns these transitions for both discrete operations and the MoveAxis session. */
static void coordinator_finalize(void) {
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
     * axes and return the mount to READY, restoring any saved tracking. */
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

        TrackingMode restore = TRACKING_NONE;
        portENTER_CRITICAL(&motors_admission_lock);
        if (motors_manual_move) {
            motors_manual_invalidate_locked(&restore);
        }
        portEXIT_CRITICAL(&motors_admission_lock);

        /* The continuous session ended at the limit; tracking restore (if any)
         * re-commits the base. */
        motors_continuous_reset();
        motors_mark_termination_reason(MOTORS_TERM_LIMIT);

        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);

        if (restore != TRACKING_NONE) {
            if (!tracking_begin(restore) || !tracking_publish(restore)) {
                if (!motors_error_latched()) {
                    motors_enter_hardware_fault("tracking restore failed");
                }
            }
        }

        motors_control_unlock();
        return;
    }

    /* An unexpected limit termination during a finite move cancels the whole
     * operation immediately (D18): stop the other axis too rather than waiting for
     * it to finish independently, drop the pending fine correction, and return to
     * READY with no tracking restore.  A normal completion at an admitted
     * representable boundary destination finishes with GEN_FINISH_DESTINATION and
     * is unaffected. */
    if ((ra.finite && ra.finish == GEN_FINISH_LIMIT)
        || (dec.finite && dec.finish == GEN_FINISH_LIMIT)) {
        gen_hw_stop();
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("limit termination: rest timeout");
            motors_control_unlock();
            return;
        }
        s_fine_armed = false;
        motors_continuous_reset();
        portENTER_CRITICAL(&motors_admission_lock);
        motors_active_op = false;
        motors_resume_tracking = TRACKING_NONE;
        motors_slew_and_track_pending = false;
        motors_slew_and_track_ra_dps = 0.0f;
        motors_slew_and_track_dec_dps = 0.0f;
        portEXIT_CRITICAL(&motors_admission_lock);
        motors_mark_termination_reason(MOTORS_TERM_LIMIT);
        portENTER_CRITICAL(&motors_state_lock);
        if (!motors_status_is_error(motors_state.status)) {
            motors_state.status = MOTORS_STATUS_READY;
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);
        motors_control_unlock();
        return;
    }

    /* D23: a MoveAxis-initiated (non-maintained) continuous session ends once its last
     * correction (manual + timed) has ended, after a confirmed safe stop.  A maintained
     * session with a temporary zero effective velocity must NOT terminate, so this branch
     * is guarded by !s_continuous_maintained.  The session is always created with a manual
     * correction, so this fires only once that correction was released and any surviving
     * timed correction has expired. */
    if (s_continuous_active && !s_continuous_maintained
        && s_manual_ra_dps == 0.0f && s_manual_dec_dps == 0.0f
        && !ra.guide_active && !dec.guide_active) {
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
            motors_state.tracking = TRACKING_NONE;
        }
        portEXIT_CRITICAL(&motors_state_lock);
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
    TrackingMode resume;
    bool pending;
    float track_ra, track_dec;
    portENTER_CRITICAL(&motors_admission_lock);
    active = motors_active_op;
    resume = motors_resume_tracking;
    pending = motors_slew_and_track_pending;
    track_ra = motors_slew_and_track_ra_dps;
    track_dec = motors_slew_and_track_dec_dps;
    portEXIT_CRITICAL(&motors_admission_lock);

    /* Finite-operation completion only: publish the fine correction and verify the
     * executed position against the definitive destination.  A STOP, fault or limit
     * termination already cleared `active` (the executed position may legitimately
     * differ from the destination), and a MoveAxis session completion never sets it,
     * so neither runs a fine correction nor a position verification. */
    if (active) {
        if (s_fine_armed) {
            s_fine_armed = false;
            FineResult fr = fine_correction_publish();
            if (fr == FINE_PUBLISHED) {
                motors_control_unlock();
                return;   /* fine correction now running; the coordinator is re-notified */
            }
            if (fr == FINE_FAILED) {
                /* Failed fine correction is failed positioning, never success.  A
                 * hardware step that failed has already latched the fault; a planning
                 * or configuration failure latches it here.  No tracking restore. */
                if (!motors_error_latched()) {
                    motors_enter_hardware_fault("fine correction failed");
                }
                motors_control_unlock();
                return;
            }
            /* FINE_NONE: the primary already reached the definitive destination. */
        }

        /* Final verification against the definitive destination, only after a normal
         * completion.  A mismatch is a fault, never a silent success. */
        motors_refresh_position();
        if (motors_state.ra_steps != s_fine_def_ra
            || motors_state.dec_steps != s_fine_def_dec) {
            motors_enter_hardware_fault("final position verification failed");
            motors_control_unlock();
            return;
        }
    } else {
        /* A cancelled finite move or a MoveAxis session: drop any stale
         * fine-correction state; the tracking restore below still runs. */
        s_fine_armed = false;
    }

    portENTER_CRITICAL(&motors_admission_lock);
    motors_active_op = false;
    motors_resume_tracking = TRACKING_NONE;
    motors_slew_and_track_pending = false;
    motors_slew_and_track_ra_dps = 0.0f;
    motors_slew_and_track_dec_dps = 0.0f;
    portEXIT_CRITICAL(&motors_admission_lock);

    if (active && pending) {
        /* Establish the explicitly requested maintained tracking session (D17).  The
         * positioning-completed outcome is published only after the full composite succeeds
         * (E477); a failure is a fault, never an ordinary success, and leaves
         * positioning_completed false. */
        if (tracking_establish(track_ra, track_dec, 0)) {
            lifecycle_mark_positioning_completed();
        } else if (!motors_error_latched()) {
            motors_enter_hardware_fault("SlewAndTrack tracking establish failed");
        }
    } else if (resume != TRACKING_NONE) {
        /* Legacy finite op with a saved tracking mode: the finite positioning completed. */
        lifecycle_mark_positioning_completed();
        /* Restore tracking after the operation.  A failure here is a fault, never a silent
         * success. */
        if (!tracking_begin(resume) || !tracking_publish(resume)) {
            if (!motors_error_latched()) {
                motors_enter_hardware_fault("tracking restore failed");
            }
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

        /* Finish operations and park expired guides; may block briefly against a
         * concurrent request. */
        coordinator_finalize();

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
