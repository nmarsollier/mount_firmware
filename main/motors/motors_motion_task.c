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

    /* Fixed Fine configuration (MA09 CP5): the profile Fine MRES and StealthChop. */
    const uint16_t fine_m = mount_profile.fine_mres;
    const int64_t  fine_q = (int64_t)(MOTORS_AXIS_CANONICAL_MICROSTEPS / fine_m);

    /* Size the correction velocity from the normal pulse budget with the same ~10% headroom the
     * refined HOME used, then cap it at the Fine velocity ceiling (fine_max_dps). */
    float fine_v = (float)(0.9 * (double) GEN_NORMAL_PULSE_HZ
                           * (double) mount_profile.full_step_deg
                           / ((double) mount_profile.gear_ratio * (double) fine_m));
    if (fine_v > mount_profile.fine_max_dps) {
        fine_v = mount_profile.fine_max_dps;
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
    if (!motors_microsteps_apply(fine_m)
        || !motors_chop_apply(TMC_CHOP_STEALTH)) {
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
static continuous_config_t s_continuous_config;   /* MA09: fixed configuration of the session */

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
    return steps_per_s * motors_axis_deg_per_step();
}

/* MRES and maximum effective velocity of a continuous configuration.  The Dynamic ceiling
 * reuses mount_profile.max_continuous_dps (single source of truth); only the Fine ceiling has
 * its own field. */
static uint16_t continuous_config_mres(continuous_config_t config) {
    return config == CONTINUOUS_CONFIG_FINE
           ? mount_profile.fine_mres : mount_profile.dynamic_mres;
}
static float continuous_config_ceiling(continuous_config_t config) {
    return config == CONTINUOUS_CONFIG_FINE
           ? mount_profile.fine_max_dps : mount_profile.max_continuous_dps;
}

/* Saturate a requested manual velocity to the available composition capacity of the active
 * configuration (D-MA09-01): M_applied = clamp(M_requested, -L - B, L - B).  The magnitude is
 * never increased beyond the request; the result is zero only when the requested direction has
 * no remaining capacity (B is at the ceiling in that direction).
 *
 * The interval bounds are computed in double so the returned float stays inside the admissible
 * interval when the double-precision composition validator re-evaluates base + manual (R02): the
 * float cast may round outward, so the result is walked back with nextafterf to the nearest
 * representable value inside the interval. */
static float manual_saturate(float requested, float base, float ceiling) {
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

/* True when a (base, manual, zero-timed) candidate fits a configuration on both axes.  The
 * timed component is always zero before a session is established. */
static bool continuous_candidate_fits(float base_ra, float base_dec,
                                      float manual_ra, float manual_dec,
                                      continuous_config_t config);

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

static bool continuous_candidate_fits(float base_ra, float base_dec,
                                      float manual_ra, float manual_dec,
                                      continuous_config_t config) {
    const uint16_t mres = continuous_config_mres(config);
    const float ceiling = continuous_config_ceiling(config);
    return continuous_combinations_fit(base_ra, manual_ra, 0.0, mres, ceiling)
           && continuous_combinations_fit(base_dec, manual_dec, 0.0, mres, ceiling);
}

bool motors_continuous_begin(bool maintained, continuous_config_t config) {
    /* Apply the fixed configuration's resolution (the CP1 validation guarantees it is a
     * supported MRES) and StealthChop. */
    if (!motors_microsteps_apply(continuous_config_mres(config))
        || !motors_chop_apply(TMC_CHOP_STEALTH)) {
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
    s_continuous_config = config;
    portEXIT_CRITICAL(&motors_state_lock);
    return true;
}

MotorResultCode motors_continuous_apply(float base_ra, float base_dec,
                                        float manual_ra, float manual_dec) {
    /* Refuse to publish a continuous velocity outside an admitted session (E483: read under
     * the state lock so the check is coherent with a concurrent fault cleanup). */
    bool active;
    continuous_config_t config;
    portENTER_CRITICAL(&motors_state_lock);
    active = s_continuous_active;
    config = s_continuous_config;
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
    const float ceiling = continuous_config_ceiling(config);
    /* Validate the complete candidate before changing any accepted component. */
    if (!continuous_combinations_fit(base_ra, manual_ra, continuous_timed_dps(&ra_snap), mres, ceiling)
        || !continuous_combinations_fit(base_dec, manual_dec, continuous_timed_dps(&dec_snap), mres, ceiling)) {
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

/* Update the base velocity, re-saturating the already-applied manual component against the new
 * base (D-MA09-01 §8).  The applied manual is re-clamped to the new available capacity; it is
 * never automatically restored toward an earlier unsaturated value.  A component that saturates
 * to zero is cancelled and its authorization invalidated (D-MA09-02). */
MotorResultCode motors_continuous_set_base(float base_ra, float base_dec) {
    float manual_ra, manual_dec;
    continuous_config_t config;
    portENTER_CRITICAL(&motors_state_lock);
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    config = s_continuous_config;
    portEXIT_CRITICAL(&motors_state_lock);
    const float ceiling = continuous_config_ceiling(config);

    float m_ra = manual_ra;
    float m_dec = manual_dec;
    /* Re-saturate only when the new base still fits the active ceiling; a base that exceeds it
     * is left for motors_continuous_apply to reject (promotion is CP4). */
    if (base_ra >= -ceiling && base_ra <= ceiling) {
        m_ra = manual_saturate(manual_ra, base_ra, ceiling);
    }
    if (base_dec >= -ceiling && base_dec <= ceiling) {
        m_dec = manual_saturate(manual_dec, base_dec, ceiling);
    }

    /* Validate and apply the complete candidate (including any active timed component) before
     * any authorization change, so a rejected update preserves every authorization and its
     * original deadline (R01). */
    MotorResultCode rc = motors_continuous_apply(base_ra, base_dec, m_ra, m_dec);
    if (rc != MOTOR_OK) {
        return rc;
    }

    /* Only after a successful admission does a component saturated to zero have its
     * authorization invalidated (D-MA09-02). */
    if ((manual_ra != 0.0f && m_ra == 0.0f)
        || (manual_dec != 0.0f && m_dec == 0.0f)) {
        portENTER_CRITICAL(&motors_state_lock);
        if (manual_ra != 0.0f && m_ra == 0.0f) {
            s_auth[AXIS_RA].id = 0;
            s_auth[AXIS_RA].deadline_us = 0;
        }
        if (manual_dec != 0.0f && m_dec == 0.0f) {
            s_auth[AXIS_DEC].id = 0;
            s_auth[AXIS_DEC].deadline_us = 0;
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
    s_continuous_config = CONTINUOUS_CONFIG_FINE;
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

/* Read-only configuration observability (tests/diagnostics): the active continuous
 * configuration, or -1 when no session is admitted. */
int motors_continuous_config(void) {
    int config = -1;
    portENTER_CRITICAL(&motors_state_lock);
    if (s_continuous_active) {
        config = (int) s_continuous_config;
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return config;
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
     * continuous ceiling (max_continuous_dps); a manual correction above the ceiling is rejected,
     * never silently clamped, and never replaces an already-admitted correction or authorization.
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
         * components on both axes.  Saturate the manual component against the active
         * configuration ceiling (D-MA09-01), then cancel guides and apply the saturated
         * component. */
        float base_ra, base_dec;
        continuous_config_t config;
        portENTER_CRITICAL(&motors_state_lock);
        base_ra = s_base_ra_dps;
        base_dec = s_base_dec_dps;
        config = s_continuous_config;
        portEXIT_CRITICAL(&motors_state_lock);
        const float ceiling = continuous_config_ceiling(config);

        /* M_applied = clamp(M_requested, -L - B, L - B), per axis.  The other axis's preserved
         * component is already saturated and passes through unchanged. */
        float m_ra = manual_saturate(manual_ra, base_ra, ceiling);
        float m_dec = manual_saturate(manual_dec, base_dec, ceiling);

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
                s_auth[AXIS_RA].id = 0;
                s_auth[AXIS_RA].deadline_us = 0;
            }
            if (manual_dec != 0.0f && m_dec == 0.0f) {
                s_auth[AXIS_DEC].id = 0;
                s_auth[AXIS_DEC].deadline_us = 0;
            }
            portEXIT_CRITICAL(&motors_state_lock);
            motors_control_unlock();
            return MOTOR_OK;
        }

        /* Validate the complete post-cancellation candidate (saturated manual, timed == 0)
         * BEFORE cancelling the guides, so an inadmissible candidate preserves the active timed
         * corrections (R03).  The saturation already bounds base+manual by the ceiling, but this
         * keeps the guide-cancellation guard independent of that guarantee. */
        uint16_t mres = motors_microsteps_active();
        if (!continuous_combinations_fit(base_ra, m_ra, 0.0, mres, ceiling)
            || !continuous_combinations_fit(base_dec, m_dec, 0.0, mres, ceiling)) {
            motors_control_unlock();
            return MOTOR_ERR_OUT_OF_RANGE;
        }

        gen_hw_guide_cancel_all();
        rc = motors_continuous_set_manual(m_ra, m_dec);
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

    /* Initial configuration selection.  A maintained session chooses the finest fixed
     * configuration that admits the signed base velocities on both axes; the manual
     * component is zero at establishment, so the timed component is always zero here. */
    continuous_config_t config;
    if (maintained) {
        if (continuous_candidate_fits(base_ra, base_dec, 0.0f, 0.0f,
                                      CONTINUOUS_CONFIG_FINE)) {
            config = CONTINUOUS_CONFIG_FINE;
        } else if (continuous_candidate_fits(base_ra, base_dec, 0.0f, 0.0f,
                                             CONTINUOUS_CONFIG_DYNAMIC)) {
            config = CONTINUOUS_CONFIG_DYNAMIC;
        } else {
            return MOTOR_ERR_OUT_OF_RANGE;
        }
    } else {
        /* Standalone MoveAxis: the fixed Dynamic configuration (manual saturation is CP3). */
        config = CONTINUOUS_CONFIG_DYNAMIC;
    }

    /* Validate the complete initial candidate (base + manual) against the selected
     * configuration BEFORE any configuration or movement side effect (E456).  A rejected
     * initial request preserves the motor configuration, the movement state and any
     * previously admitted components. */
    const uint16_t m = continuous_config_mres(config);
    const float ceiling = continuous_config_ceiling(config);
    if (!continuous_combinations_fit(base_ra, manual_ra, 0.0, m, ceiling)
        || !continuous_combinations_fit(base_dec, manual_dec, 0.0, m, ceiling)) {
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
    if (!motors_continuous_begin(maintained, config)) {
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
    /* Commit the principal identity atomically with the admission (E478/E479): operation_id
     * 0 means the coordinator's composite tracking establishment, which never re-commits the
     * already-published composite identity. */
    if (operation_id != 0) {
        lifecycle_set_operation_locked(operation_id);
    }
    portEXIT_CRITICAL(&motors_state_lock);
    return MOTOR_OK;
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
 * return to READY.  The finite positioning already replaced the previous
 * continuous session, so a rejected slew does not restore tracking (SLEW_AND_TRACK
 * is the tracking-preserving operation). */
static void slew_reject_cleanup(void) {
    portENTER_CRITICAL(&motors_admission_lock);
    motors_active_op = false;
    portEXIT_CRITICAL(&motors_admission_lock);
    portENTER_CRITICAL(&motors_state_lock);
    if (!motors_status_is_error(motors_state.status)) {
        motors_state.status = MOTORS_STATUS_READY;
    }
    portEXIT_CRITICAL(&motors_state_lock);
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

    /* Atomically check for a pending limit termination before stopping the
     * generator: a finite positioning must not erase a limit the coordinator has
     * yet to process (D18/K.3.137).  Defer to the coordinator's limit branch. */
    if (gen_hw_stop_check_limit()) {
        portENTER_CRITICAL(&motors_admission_lock);
        motors_active_op = false;
        portEXIT_CRITICAL(&motors_admission_lock);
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
        slew_reject_cleanup();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Fixed Slew configuration (MA09 CP5): SpreadCycle at the profile-defined Slew MRES,
     * independent of displacement or trajectory peak. */
    const float speed_cap = mount_profile.max_slew_dps;
    const float ra_v = fminf(ra_speed, speed_cap);
    const float dec_v = fminf(dec_speed, speed_cap);
    const uint16_t m = mount_profile.slew_mres;
    const uint32_t quantum = (uint32_t) MOTORS_AXIS_CANONICAL_MICROSTEPS / (uint32_t) m;

    /* Plan both definitive trajectories (after destination quantization) at the fixed Slew
     * resolution.  The CP1 validation guarantees the Slew MRES fits the pulse budget at
     * max_slew_dps, so the planned peak is always within budget. */
    curve_trajectory_t ra_traj, dec_traj;
    const int64_t ra_dist = reachable_distance(ra_dist_raw, (int64_t) quantum,
                                               ra_lo, ra_hi, ra_start);
    const int64_t dec_dist = reachable_distance(dec_dist_raw, (int64_t) quantum,
                                                dec_lo, dec_hi, dec_start);
    if (!plan_finite_axis(ra_dist, ra_v, &ra_traj)
        || !plan_finite_axis(dec_dist, dec_v, &dec_traj)) {
        slew_reject_cleanup();
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (traj_peak_hz(&ra_traj, quantum) > (double) GEN_NORMAL_PULSE_HZ
        || traj_peak_hz(&dec_traj, quantum) > (double) GEN_NORMAL_PULSE_HZ) {
        ESP_LOGE(TAG, "slew plan/verification failed at the fixed Slew resolution");
        slew_reject_cleanup();
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    if (!motors_microsteps_apply(m)
        || !motors_chop_apply(TMC_CHOP_SPREAD)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    apply_generator_limits();

    /* Definitive destination (fixed at admission): the closest representable
     * position to the clamped target on the finest-resolution grid anchored at the
     * actual executed start, clamped to the operational limits.  It stays
     * invariant for the whole operation: the fine correction targets it and the
     * final verification compares the executed position against it. */
    const int64_t fine_q = (int64_t)(MOTORS_AXIS_CANONICAL_MICROSTEPS / MOTORS_MAX_MICROSTEPS);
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

/* Validate the SlewAndTrack/tracking candidate (D29/D22) against the fixed configurations,
 * before any movement or configuration side effect.  A candidate is admissible when it fits
 * Fine or Dynamic on both axes. */
static bool tracking_params_valid(float ra_dps, float dec_dps) {
    if (!isfinite(ra_dps) || !isfinite(dec_dps)) {
        return false;
    }
    return continuous_candidate_fits(ra_dps, dec_dps, 0.0f, 0.0f, CONTINUOUS_CONFIG_FINE)
           || continuous_candidate_fits(ra_dps, dec_dps, 0.0f, 0.0f, CONTINUOUS_CONFIG_DYNAMIC);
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
     * when no fault intervened).  The fixed configuration selection is firmware-owned. */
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

/* Perform a safe Fine-to-Dynamic promotion (D-MA09-01 §11).  The complete Dynamic candidate is
 * validated before any side effect; an active timed correction blocks promotion (D-MA09-03).  The
 * generator is quiesced only when the MRES actually changes (Monturita promotes logically without
 * an electrical reconfiguration), preserving the executed canonical position; StealthChop is
 * preserved.  The caller holds the control mutex and has verified the base fits Dynamic but not
 * Fine. */
MotorResultCode motors_continuous_promote(float base_ra, float base_dec) {
    /* D-MA09-03: an active timed correction blocks promotion (reject before any side effect). */
    gen_axis_snapshot_t ra_snap, dec_snap;
    gen_hw_axis_snapshots(&ra_snap, &dec_snap);
    if (ra_snap.guide_active || dec_snap.guide_active) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Re-saturate the already-applied manual component against the Dynamic configuration,
     * never restoring a previously saturated magnitude. */
    float manual_ra, manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    manual_ra = s_manual_ra_dps;
    manual_dec = s_manual_dec_dps;
    portEXIT_CRITICAL(&motors_state_lock);

    const float ceiling = mount_profile.max_continuous_dps;
    const uint16_t mres = mount_profile.dynamic_mres;
    float m_ra = manual_saturate(manual_ra, base_ra, ceiling);
    float m_dec = manual_saturate(manual_dec, base_dec, ceiling);

    /* Validate the complete Dynamic candidate before any side effect (CP3-R atomicity). */
    if (!continuous_combinations_fit(base_ra, m_ra, 0.0, mres, ceiling)
        || !continuous_combinations_fit(base_dec, m_dec, 0.0, mres, ceiling)) {
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    /* Quiesce the generator only when the MRES changes (the executed canonical position is
     * preserved; the sub-quantum fractional residual is dropped — the documented transition
     * interruption).  Use the limit-preserving stop so a pending LIMIT termination recorded by
     * the ISR is never erased by the reconfiguration; when a limit is pending, defer to the
     * coordinator's limit branch rather than resume over a session that must terminate. */
    if (mres != motors_microsteps_active()) {
        if (gen_hw_stop_check_limit()) {
            return MOTOR_ERR_BUSY;
        }
        if (!motors_wait_generator_rest()) {
            motors_enter_hardware_fault("promotion rest timeout");
            return MOTOR_ERR_HARDWARE_ERROR;
        }
        if (!motors_microsteps_apply(mres)) {
            return MOTOR_ERR_HARDWARE_ERROR;
        }
    }

    /* Mark the session Dynamic, atomically re-checking validity (a fault or STOP during the
     * transition must never resume motion over a terminated session). */
    portENTER_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(motors_state.status)) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!s_continuous_active || s_continuous_config != CONTINUOUS_CONFIG_FINE) {
        portEXIT_CRITICAL(&motors_state_lock);
        return MOTOR_ERR_NOT_READY;
    }
    s_continuous_config = CONTINUOUS_CONFIG_DYNAMIC;
    portEXIT_CRITICAL(&motors_state_lock);

    /* Before resuming, remove any manual component that either re-saturated to zero or whose
     * renewable authorization expired during the transition (R01): the coordinator's expiry path
     * is serialized behind this control mutex, so the expiry is applied inline here, and a
     * deadline is never extended because reconfiguration consumed time. */
    {
        const int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&motors_state_lock);
        if (manual_ra != 0.0f
            && (m_ra == 0.0f
                || (s_auth[AXIS_RA].id != 0 && s_auth[AXIS_RA].deadline_us <= now))) {
            m_ra = 0.0f;
            s_auth[AXIS_RA].id = 0;
            s_auth[AXIS_RA].deadline_us = 0;
        }
        if (manual_dec != 0.0f
            && (m_dec == 0.0f
                || (s_auth[AXIS_DEC].id != 0 && s_auth[AXIS_DEC].deadline_us <= now))) {
            m_dec = 0.0f;
            s_auth[AXIS_DEC].id = 0;
            s_auth[AXIS_DEC].deadline_us = 0;
        }
        portEXIT_CRITICAL(&motors_state_lock);
    }

    /* Resume with the admitted Dynamic base + (possibly expiry-adjusted) manual. */
    return motors_continuous_apply(base_ra, base_dec, m_ra, m_dec);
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
        /* Update the base velocities, preserving the manual and timed components; the complete
         * candidate is validated atomically before any committed change.  A base that no longer
         * fits Fine triggers a safe Fine-to-Dynamic promotion (D-MA09-01 §11); manual composition
         * pressure alone never promotes. */
        continuous_config_t config;
        portENTER_CRITICAL(&motors_state_lock);
        config = s_continuous_config;
        portEXIT_CRITICAL(&motors_state_lock);

        if (config == CONTINUOUS_CONFIG_FINE
            && !continuous_candidate_fits(ra_dps, dec_dps, 0.0f, 0.0f,
                                          CONTINUOUS_CONFIG_FINE)) {
            rc = motors_continuous_promote(ra_dps, dec_dps);
        } else {
            rc = motors_continuous_set_base(ra_dps, dec_dps);
        }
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
    continuous_config_t config;
    float manual_ra, manual_dec;
    portENTER_CRITICAL(&motors_state_lock);
    maintained = s_continuous_maintained;
    config = s_continuous_config;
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

    /* The guide runs inside the established continuous session (PulseGuide requires
     * maintained tracking), whose configuration and MRES were selected once at session
     * establishment and stay fixed for the whole session (MRES-002).  Reuse the active
     * session resolution and ceiling; never re-select from stored guide rates or the
     * incoming guide velocity. */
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
        if (!continuous_combinations_fit(base, manual, timed_dps, guide_mres, guide_ceiling)) {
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
        motors_slew_and_track_pending = false;
        motors_slew_and_track_ra_dps = 0.0f;
        motors_slew_and_track_dec_dps = 0.0f;
        portEXIT_CRITICAL(&motors_admission_lock);
        motors_mark_termination_reason(MOTORS_TERM_LIMIT);
        portENTER_CRITICAL(&motors_state_lock);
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
    bool pending;
    float track_ra, track_dec;
    portENTER_CRITICAL(&motors_admission_lock);
    active = motors_active_op;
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
