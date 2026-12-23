/* Host harness — drives the production mount/motors code (direct motion
 * functions, the GPTimer step generator) with RTOS/timer/time mocked, and
 * exposes a small C API the Python tests call through ctypes.
 *
 * The production motion task runs in its own pthread (motors_motion_task_init);
 * the generator mock records every STEP pulse so tests can observe the actual
 * transmissions rather than trusting the firmware's position counters.
 */
#include <stdint.h>
#include <stdbool.h>

#include "motors.h"
#include "motors_internal.h"
#include "stepcheck.h"
#include "stepcheck_internal.h"
#include "host_internal.h"
#include "esp_timer.h"

/* ── Module globals normally defined by motors_init.c ── */

MotorsState motors_state = {
    .ra_steps = 0,
    .dec_steps = 0,
    .status = MOTORS_STATUS_READY,
    .ra_speed = 0.0f,
    .dec_speed = 0.0f,
    .guiding = false,
};

portMUX_TYPE motors_state_lock = portMUX_INITIALIZER_UNLOCKED;

/* ── Harness API ── */

static const float HOST_RA_MIN  = -100.0f;
static const float HOST_RA_MAX  = 100.0f;
static const float HOST_DEC_MIN = -150.0f;
static const float HOST_DEC_MAX = 150.0f;

static bool s_host_initialized = false;

void host_init(void) {
    /* Idempotent: each test class constructs its own Harness, which calls
     * host_init again.  The production motion task and the generator are
     * process-global — a second init would leak the first task (a dangling
     * thread) and corrupt the step counts the baseline test measures.  Initialise
     * once, reuse for every class. */
    if (s_host_initialized) {
        return;
    }
    s_host_initialized = true;

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.limits.ra_min  = HOST_RA_MIN;
    motors_state.limits.ra_max  = HOST_RA_MAX;
    motors_state.limits.dec_min = HOST_DEC_MIN;
    motors_state.limits.dec_max = HOST_DEC_MAX;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_init();
    gen_hw_init();
    motors_motion_task_init();
    motors_wait_generator_rest();
    /* PCNT01 diagnostic (configures the PCNT mock; no-op when disabled). */
    (void) stepcheck_init();
}

void host_reset(void) {
    /* Serialise the reset against the coordinator.  Every function below takes only the
     * state or generator lock, never the control mutex, so this cannot recurse. */
    if (!motors_control_lock()) {
        return;
    }
    portENTER_CRITICAL(&motors_state_lock);
    motors_slew_and_track_clear_locked();
    portEXIT_CRITICAL(&motors_state_lock);
    motors_continuous_reset();
    motors_continuous_set_policy(CONTINUOUS_POLICY_FINE);   /* tests start with the default policy */
    /* Clear the generator fault latch BEFORE waking the coordinator, so the previous
     * test's fault is not re-observed and re-latched during this reset (E471). */
    gen_hw_clear_fault();
    motors_motion_stop();
    motors_wait_generator_rest();

    portENTER_CRITICAL(&motors_state_lock);
    motors_state.status = MOTORS_STATUS_READY;
    motors_state.guiding = false;
    motors_state.ra_speed = 0.0f;
    motors_state.dec_speed = 0.0f;
    motors_state.ra_steps = 0;
    motors_state.dec_steps = 0;
    motors_state.guide_truncated = false;
    motors_state.position_uncertain = false;
    motors_state.limits.ra_min  = HOST_RA_MIN;
    motors_state.limits.ra_max  = HOST_RA_MAX;
    motors_state.limits.dec_min = HOST_DEC_MIN;
    motors_state.limits.dec_max = HOST_DEC_MAX;
    portEXIT_CRITICAL(&motors_state_lock);

    /* The generator owns the authoritative position: re-reference it too. */
    gen_hw_set_executed(AXIS_RA, 0);
    gen_hw_set_executed(AXIS_DEC, 0);

    /* A latched hardware fault is cleared here so each test starts clean;
     * production clears it only on reboot. */
    motors_reset_hardware_fault();
    /* Clear the generator's error latch AND its fault latch (production clears
     * both on reboot via gen_hw_init). */
    gen_hw_clear_error();
    gen_hw_clear_fault();
    /* Reset the TMC stub's cached resolution/chopper/fault-injection state. */
    host_tmc_reset();
    /* Reset the configuration-transition finalization injections. */
    motors_host_reset_transition_injections();

    host_step_clear();

    /* Reset the step-check accumulators and counter A, paired with host_step_clear
     * so counters A (generator) and B (PCNT mock) both return to zero. */
    gen_hw_reset_emitted_pulses();
    portENTER_CRITICAL(&stepcheck_lock);
    for (int a = 0; a < 2; a++) {
        stepcheck_axes[a] = (stepcheck_axis_t){0};
        stepcheck_axes[a].valid = STEPCHECK_VALID_NONE;
        stepcheck_axes[a].dir = 0;
    }
    stepcheck_last_tick_us = esp_timer_get_time();
    portEXIT_CRITICAL(&stepcheck_lock);

    /* Re-assert READY after all fault/error clearing, so a stale coordinator fault
     * observation that raced this reset is overwritten (E471). */
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.status = MOTORS_STATUS_READY;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_control_unlock();
}

void host_wait_idle(void) {
    (void) motors_wait_generator_rest();
}

/* Direct motors-layer guide — arms a PulseGuide correction so the pulse-budget defense can be
 * exercised with an arbitrary offset.  Returns the MotorResultCode (0 = ok). */
int host_motors_guide(int axis, float offset_dps, uint32_t duration_ms) {
    return (int) motors_pulse_guide_start(axis, offset_dps, duration_ms);
}

/* Mechanical scale — read from the compiled profile so the contract test can
 * check it against the declared reduction (rather than trusting it blindly). */
float host_deg_per_step(void) {
    return (float) motors_axis_deg_per_step();
}

/* Non-mutating degrees -> canonical-steps conversion (the exact firmware
 * conversion, without touching the executed position), for tests that compute
 * expected destinations without disturbing the mount under test. */
int64_t host_deg_to_steps(float deg) {
    return motors_deg_to_steps(deg);
}

/* Mount geometry (0 = German equatorial, 1 = fork), from the compiled profile. */
int host_geometry(void) {
    return (int) mount_profile.geometry;
}

/* Peak-velocity helper — expose curve_peak_velocity for unit tests. */
double host_curve_peak_velocity(int64_t distance, double v_max, double a, double d) {
    return curve_peak_velocity(distance, v_max, a, d);
}

/* Velocity-transition planner helper: returns the segment count (-1 on failure) and stores the
 * total ticks and raw displacement via out-pointers. */
int host_plan_transition(int64_t v0, int64_t v1, int64_t d2_mag,
                         int64_t *n_total, int64_t *disp) {
    curve_trajectory_t traj;
    if (!curve_plan_velocity_transition(v0, v1, d2_mag, &traj)) {
        return -1;
    }
    if (n_total) *n_total = traj.n_total;
    if (disp) *disp = traj.disp;
    return (int) traj.count;
}

/* Normal per-axis pulse budget the selector targets (Hz). */
int host_pulse_budget_hz(void) { return (int) GEN_NORMAL_PULSE_HZ; }

/* Canonical internal resolution (firmware-wide constant). */
int host_canonical_microsteps(void) {
    return (int) MOTORS_AXIS_CANONICAL_MICROSTEPS;
}


/* MA10 Fine/High physical motion parameters (top-level on MountProfile). */
int host_fine_mres(void) { return (int) mount_profile.fine_mres; }
int host_high_mres(void) { return (int) mount_profile.high_mres; }
float host_fine_max_rpm(void) { return mount_profile.fine_max_rpm; }
float host_high_max_rpm(void) { return mount_profile.high_max_rpm; }
float host_hybrid_threshold_rpm(void) { return mount_profile.hybrid_threshold_rpm; }
float host_max_transition_time_s(void) { return mount_profile.max_transition_time_s; }
float host_accel_dps2(void) { return motors_accel_dps2(); }
float host_fine_max_velocity_dps(void) { return motors_fine_max_velocity_dps(); }
float host_high_max_velocity_dps(void) { return motors_high_max_velocity_dps(); }
float host_fine_resolution_arcsec(void) { return motors_fine_resolution_arcsec(); }
float host_high_resolution_arcsec(void) { return motors_high_resolution_arcsec(); }

/* MA10 centralized capability calculation (parameterized; synthetic scenarios). */
int host_capability_compute(double full_step_deg, double gear_ratio,
                            int mres, double max_rpm,
                            double v_mech_dps, double step_budget_hz,
                            motors_capability_t *out) {
    return motors_capability_compute(full_step_deg, gear_ratio, (uint16_t) mres,
                                     max_rpm, v_mech_dps,
                                     step_budget_hz, out) ? 1 : 0;
}

/* MA10 Fine/High validation (compiled profile + parameterized core). */
int host_validate_motion_profile(void) { return motors_validate_motion_profile() ? 1 : 0; }
int host_validate_fine_high_params(int fine_mres, int high_mres,
                                float fine_max_rpm, float high_max_rpm,
                                float hybrid_threshold_rpm,
                                double gear_ratio, double full_step_deg) {
    return motors_validate_fine_high_params((uint16_t) fine_mres, (uint16_t) high_mres,
                                         fine_max_rpm, high_max_rpm,
                                         hybrid_threshold_rpm,
                                         gear_ratio, full_step_deg) ? 1 : 0;
}

/* Mechanical scale floats — for tests that must reproduce the selector's STEP
 * rate exactly (float precision matters at the pulse-budget boundary). */
float host_gear_ratio(void) { return mount_profile.gear_ratio; }
float host_full_step_deg(void) { return mount_profile.full_step_deg; }

/* Per-axis mechanical envelope — asymmetric for BFT DEC [-135, 50]. */
float host_hard_min_deg(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) return 0.0f;
    return mount_profile.hardware.axes[axis].hard_min_deg;
}
float host_hard_max_deg(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) return 0.0f;
    return mount_profile.hardware.axes[axis].hard_max_deg;
}

/* DIR polarity for an axis (1 = positive rotation is HIGH), from the profile. */
int host_dir_positive_level(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return -1;
    }
    return mount_profile.hardware.axes[axis].dir_positive_level ? 1 : 0;
}

/* Flat snapshot of the compiled mount profile, so the profile-invariant tests
 * read every field they check through one ctypes Structure (no nested structs,
 * bools or enums on the Python side). */
typedef struct {
    const char *id;
    const char *name;
    int geometry;               /* GEOMETRY_GERMAN(0) / GEOMETRY_FORK(1) */
    float ra_reference_offset_deg;
    float full_step_deg;
    float gear_ratio;
    float ra_hard_min_deg, ra_hard_max_deg;
    float ra_default_min_deg, ra_default_max_deg;
    float dec_hard_min_deg, dec_hard_max_deg;
    float dec_default_min_deg, dec_default_max_deg;
    int irun, ihold;
    int ra_step_gpio, ra_dir_gpio, ra_uart_num, ra_uart_tx_gpio, ra_uart_rx_gpio;
    int dec_step_gpio, dec_dir_gpio, dec_uart_num, dec_uart_tx_gpio, dec_uart_rx_gpio;
    int led_gpio, buzzer_gpio;
} ProfileSnapshot;

const ProfileSnapshot *host_profile_snapshot(void) {
    static ProfileSnapshot s = {0};
    const MountProfile *p = &mount_profile;
    s.id = p->id;
    s.name = p->name;
    s.geometry = (int) p->geometry;
    s.ra_reference_offset_deg = p->ra_reference_offset_deg;
    s.full_step_deg = p->full_step_deg;
    s.gear_ratio = p->gear_ratio;
    s.ra_hard_min_deg = p->hardware.axes[AXIS_RA].hard_min_deg;
    s.ra_hard_max_deg = p->hardware.axes[AXIS_RA].hard_max_deg;
    s.ra_default_min_deg = p->hardware.axes[AXIS_RA].default_min_deg;
    s.ra_default_max_deg = p->hardware.axes[AXIS_RA].default_max_deg;
    s.dec_hard_min_deg = p->hardware.axes[AXIS_DEC].hard_min_deg;
    s.dec_hard_max_deg = p->hardware.axes[AXIS_DEC].hard_max_deg;
    s.dec_default_min_deg = p->hardware.axes[AXIS_DEC].default_min_deg;
    s.dec_default_max_deg = p->hardware.axes[AXIS_DEC].default_max_deg;
    s.irun = p->hardware.irun;
    s.ihold = p->hardware.ihold;
    s.ra_step_gpio = p->hardware.axes[AXIS_RA].step_gpio;
    s.ra_dir_gpio = p->hardware.axes[AXIS_RA].dir_gpio;
    s.ra_uart_num = p->hardware.axes[AXIS_RA].uart_num;
    s.ra_uart_tx_gpio = p->hardware.axes[AXIS_RA].uart_tx_gpio;
    s.ra_uart_rx_gpio = p->hardware.axes[AXIS_RA].uart_rx_gpio;
    s.dec_step_gpio = p->hardware.axes[AXIS_DEC].step_gpio;
    s.dec_dir_gpio = p->hardware.axes[AXIS_DEC].dir_gpio;
    s.dec_uart_num = p->hardware.axes[AXIS_DEC].uart_num;
    s.dec_uart_tx_gpio = p->hardware.axes[AXIS_DEC].uart_tx_gpio;
    s.dec_uart_rx_gpio = p->hardware.axes[AXIS_DEC].uart_rx_gpio;
    s.led_gpio = p->hardware.led_gpio;
    s.buzzer_gpio = p->hardware.buzzer_gpio;
    return &s;
}

/* State accessors. */
int host_status(void) { return (int) motors_current_state().status; }
int host_guiding(void) { return motors_current_state().guiding ? 1 : 0; }
int host_guide_truncated(void) { return motors_current_state().guide_truncated ? 1 : 0; }
int host_position_uncertain(void) { return motors_current_state().position_uncertain ? 1 : 0; }

/* Continuous-session component observability (E482): the v3 snapshot's tracking-maintained
 * flag.  Returns -1 when the snapshot cannot be captured coherently (control mutex unavailable). */
int host_tracking_maintained(void) {
    motors_state_snapshot_t snap;
    if (!motors_state_snapshot(&snap)) {
        return -1;
    }
    return snap.tracking_maintained ? 1 : 0;
}

/* Active continuous configuration (MA10): 0 = Fine, 1 = High, -1 = no session. */
int host_continuous_config(void) {
    return motors_continuous_config();
}

/* Pending configuration-switch target (test observability): -1 = none, 0 = Fine, 1 = High. */
int host_continuous_pending_target(void) {
    return motors_continuous_pending_target();
}

/* Continuous startup policy (0 = Fine, 1 = High) — set/read for CP3 tests. */
void host_continuous_set_policy(int policy) {
    motors_continuous_set_policy((continuous_policy_t) policy);
}
int host_continuous_policy(void) {
    return motors_continuous_policy();
}

/* Executed continuous velocity (deg/s) of one axis, from the acceleration-limiter ramp state. */
float host_exec_velocity_dps(int axis) {
    return motors_exec_velocity_dps(axis);
}

/* Per-axis observability from the coherent snapshot: the admitted effective velocity
 * (base + manual + timed) and the manual-component active flag. */
float host_ra_velocity_dps(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? snap.ra_velocity_dps : 0.0f;
}
float host_dec_velocity_dps(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? snap.dec_velocity_dps : 0.0f;
}

/* Limited target velocity (deg/s) from the coherent snapshot: where the executing motion is
 * heading (zero while a configuration switch is decelerating to rest). */
float host_ra_limited_dps(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? snap.ra_limited_dps : 0.0f;
}
float host_dec_limited_dps(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? snap.dec_limited_dps : 0.0f;
}

/* Test-only injections for the configuration-transition finalization paths. */
void host_arm_expire_on_switch(void) { motors_host_arm_expire_on_switch(); }
void host_force_limit_in_resume(void) { motors_host_force_limit_in_resume(); }

int host_move_axis_ra_active(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? (snap.move_axis_ra_active ? 1 : 0) : 0;
}
int host_move_axis_dec_active(void) {
    motors_state_snapshot_t snap;
    return motors_state_snapshot(&snap) ? (snap.move_axis_dec_active ? 1 : 0) : 0;
}
int host_has_hardware_fault(void) { return motors_has_hardware_fault() ? 1 : 0; }
int host_fault_reason(void) { return (int) gen_hw_fault_reason(); }
/* Active generator fault latch (s_fault), distinct from the captured reason: the
 * reason survives gen_hw_clear_fault(), the active latch does not.  A test can thus
 * tell whether fault_reason is current (gen_fault == 1) or historical (gen_fault == 0). */
int host_gen_fault(void) { return gen_hw_fault() ? 1 : 0; }

/* Test-only: fast-forward the simulated clock by `us` microseconds, injecting a
 * deterministic emission delay into the production gen_timer_isr path (E448). */
void host_advance_us(int64_t us) {
    host_time_advance_us((uint64_t) us);
}
float host_ra_speed(void) { return motors_current_state().ra_speed; }
float host_dec_speed(void) { return motors_current_state().dec_speed; }

/* ── Unified continuous-motion test surface (E450/E451/D22/D23) ──────────── */

/* Begin a maintained continuous session (fixed Fine/Dynamic selection), using the
 * production session admission (resolution, chopper, state). */
int host_continuous_begin(void) {
    if (!motors_control_lock()) {
        return 0;
    }
    MotorResultCode rc = motors_continuous_start(true, 0.0f, 0.0f, 0.0f, 0.0f, 0);
    motors_control_unlock();
    return rc == MOTOR_OK ? 1 : 0;
}

/* Begin a High maintained session with zero base velocity (test-only): a base above the Fine
 * ceiling selects High, then the base is re-zeroed so the session is idle but stays High (no
 * downgrade).  Bypasses the TRACKING state/position-uncertainty gate so composition tests can
 * establish a session after power/fault manipulation. */
int host_continuous_begin_dynamic(void) {
    if (!motors_control_lock()) {
        return 0;
    }
    MotorResultCode rc = motors_continuous_start(true, motors_high_max_velocity_dps() * 0.5f,
                                                 0.0f, 0.0f, 0.0f, 0);
    if (rc == MOTOR_OK) {
        rc = motors_continuous_apply(0.0f, 0.0f, 0.0f, 0.0f);
    }
    motors_control_unlock();
    return rc == MOTOR_OK ? 1 : 0;
}

/* Begin a MoveAxis-initiated (non-maintained) continuous session with an initial manual
 * correction.  The production session admission validates the initial candidate before any
 * side effect, so a rejected candidate leaves the configuration and movement state intact. */
int host_continuous_begin_moveaxis(float manual_ra, float manual_dec) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    MotorResultCode rc = motors_continuous_start(false, 0.0f, 0.0f,
                                                 manual_ra, manual_dec, 0);
    motors_control_unlock();
    return (int) rc;
}

/* Apply a signed base + manual candidate to the active continuous session; returns the
 * MotorResultCode (0 OK, 2 OUT_OF_RANGE, 3 NOT_READY, 4 HARDWARE_ERROR). */
int host_continuous_apply(float base_ra, float base_dec, float manual_ra, float manual_dec) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    MotorResultCode rc = motors_continuous_apply(base_ra, base_dec, manual_ra, manual_dec);
    motors_control_unlock();
    return (int) rc;
}

/* Update the base velocity preserving the admitted manual correction (internal D16). */
int host_continuous_set_base(float base_ra, float base_dec) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    MotorResultCode rc = motors_continuous_set_base(base_ra, base_dec);
    motors_control_unlock();
    return (int) rc;
}

/* Update the manual correction preserving the admitted base velocity (internal D16). */
int host_continuous_set_manual(float manual_ra, float manual_dec) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    MotorResultCode rc = motors_continuous_set_manual(manual_ra, manual_dec);
    motors_control_unlock();
    return (int) rc;
}

/* ── Renewable MoveAxis authorization test surface (D24/D30) ─────────────── */

/* Establish/replace a renewable manual correction and its authorization on one axis. */
int host_move_axis_authorize(int axis, float velocity_dps, unsigned int auth_id) {
    return (int) motors_move_axis_authorize(axis, velocity_dps, (uint32_t) auth_id);
}

/* Renew one axis's authorization. */
int host_move_axis_renew(int axis, unsigned int auth_id) {
    return (int) motors_move_axis_renew(axis, (uint32_t) auth_id);
}

/* Invalidate all renewable manual authorizations (communication-session replacement). */
void host_move_axis_invalidate_auths(void) {
    motors_invalidate_move_axis_authorizations();
}

/* Read the admitted authorization id / deadline (test observability). */
unsigned int host_move_axis_auth_id(int axis) {
    return (unsigned int) motors_move_axis_auth_id(axis);
}

int64_t host_move_axis_auth_deadline(int axis) {
    return motors_move_axis_auth_deadline(axis);
}

/* Test-only: expire one axis's renewable authorization immediately. */
void host_move_axis_expire_now(int axis) {
    motors_move_axis_auth_expire_now(axis);
}

/* Test-only: force a non-finite axis's limit finish. */
void host_gen_force_limit_finish(int axis) {
    gen_hw_force_limit_finish(axis);
}

/* Test-only: wedge (1) or clear (0) both axes' pulse so the generator never reports
 * electrical rest, making the immediate-stop rest wait time out deterministically. */
void host_gen_force_stuck_pulse(int stuck) {
    gen_hw_force_stuck_pulse(stuck != 0);
}

/* Test-only: atomically (under the control mutex) force a limit finish and expire the
 * authorization, so the coordinator observes both in its next poll — a deterministic
 * reproduction of the "limit occurred, then expiry processed before finalize" ordering. */
void host_force_limit_and_expire(int axis) {
    if (!motors_control_lock()) {
        return;
    }
    gen_hw_force_limit_finish(axis);
    motors_move_axis_auth_expire_now(axis);
    motors_control_unlock();
}

/* Test-only: atomically (under the control mutex) force a limit finish and apply a base
 * velocity update, so the coordinator cannot interleave between them — a deterministic
 * reproduction of the "base update after a pending limit" boundary-guard path (K.3.137).
 * The base update reaches gen_axis_load_velocity, whose pending-limit guard makes it a no-op
 * success while the limit finish stays intact for the coordinator. */
int host_force_limit_and_set_base(int axis, float base_ra, float base_dec) {
    if (!motors_control_lock()) {
        return (int) MOTOR_ERR_HARDWARE_ERROR;
    }
    gen_hw_force_limit_finish(axis);
    MotorResultCode rc = motors_continuous_set_base(base_ra, base_dec);
    motors_control_unlock();
    return (int) rc;
}

/* Test-only: force a limit finish and run the shared STOP/PARK stop body
 * (motors_stop_and_wait) under one control-mutex acquisition, so the coordinator cannot
 * process the injected limit before the stop observes it.  Returns the stop-body result
 * (MOTOR_ERR_BUSY when the limit was pending). */
int host_force_limit_and_stop_and_wait(int axis) {
    if (!motors_control_lock()) {
        return (int) MOTOR_ERR_HARDWARE_ERROR;
    }
    gen_hw_force_limit_finish(axis);
    MotorResultCode rc = motors_stop_and_wait();
    motors_control_unlock();
    return (int) rc;
}

/* Test-only: force a limit finish and run the same pending-limit check motors_tracking_stop
 * performs (gen_hw_stop_preserve_limit) under one control-mutex acquisition, so the
 * coordinator cannot process the injected limit first.  Returns MOTOR_ERR_BUSY when the limit
 * was pending. */
int host_force_limit_and_tracking_stop(int axis) {
    if (!motors_control_lock()) {
        return (int) MOTOR_ERR_HARDWARE_ERROR;
    }
    gen_hw_force_limit_finish(axis);
    bool pending = gen_hw_stop_preserve_limit();
    motors_control_unlock();
    return pending ? (int) MOTOR_ERR_BUSY : (int) MOTOR_OK;
}

/* Read the monotonic time source used by the authorization deadline (test observability). */
int64_t host_time_now_us(void) {
    return esp_timer_get_time();
}

/* ── SlewAndTrack composite test surface (D17) ────────────────────────────── */

/* Admit the complete SlewAndTrack operation (absolute mechanical destination + explicit
 * maintained tracking parameters), with an originating operation id.  The fixed
 * Fine/Dynamic configuration selection is profile-owned. */
int host_slew_and_track(float ra_deg, float dec_deg,
                        float track_ra, float track_dec,
                        unsigned int operation_id) {
    return (int) motors_slew_and_track(ra_deg, dec_deg, track_ra, track_dec,
                                       (uint32_t) operation_id);
}

/* Admit the absolute mechanical finite positioning operation (SLEW_TO), with an originating
 * operation id. */
int host_slew_to(float ra_deg, float dec_deg, unsigned int operation_id) {
    return (int) motors_slew_to(ra_deg, dec_deg, (uint32_t) operation_id);
}

/* Principal-operation lifecycle observability (test observability). */
unsigned int host_operation_id(void) { return (unsigned int) motors_operation_id(); }
int host_positioning_completed(void) { return motors_positioning_completed() ? 1 : 0; }
int host_termination_reason(void) { return (int) motors_termination_reason(); }

/* Direct motors STOP (uses the direct motors entry point) to exercise D25 STOP-during-ERROR. */
int host_motors_stop(void) {
    return (int) motors_stop();
}

/* Direct motors PARK / UNPARK (use the direct motors entry point) to exercise the control-operation
 * admission matrix and their MotorResultCode outcomes directly. */
int host_motors_park(void) {
    return (int) motors_park();
}

int host_motors_unpark(void) {
    return (int) motors_unpark();
}

/* Active microstep resolution (via the motors/TMC layer). */
int host_microsteps_active(void) { return (int) motors_microsteps_active(); }

/* Active chopper mode (0 = StealthChop, 1 = SpreadCycle). */
int host_chop_mode(void) { return (int) tmc2209_get_chop_mode(); }

/* Hybrid chopper threshold: active TPWMTHRS and the value derived from the profile. */
int host_hybrid_threshold(void) { return (int) tmc2209_get_hybrid_threshold(); }
int host_hybrid_tpwmthrs(void) { return (int) motors_hybrid_tpwmthrs(); }

void host_update_power(int power_ok) { motors_update_power(power_ok ? true : false); }

/* Latch a hardware fault through the real production entry point, so a test can
 * exercise a fault concurrent with the power recovery. */
int host_enter_hardware_fault(void) {
    motors_enter_hardware_fault("test-injected fault");
    return 1;
}

/* Test-only: latch only the generator ERROR (s_error) so a subsequent velocity load is rejected
 * without putting the motors layer into ERROR.  This exercises a failed initial publication after
 * a successful session establishment (E482): the session is established, then the base/manual
 * velocity load is rejected by the generator. */
void host_gen_enter_error(void) {
    gen_hw_enter_error();
}
int64_t host_ra_steps(void) { return motors_current_state().ra_steps; }
int64_t host_dec_steps(void) { return motors_current_state().dec_steps; }

/* Read whether an axis is currently running (generator snapshot observability), so a test
 * can verify that a global termination actually stopped the opposite axis, not merely that
 * the coordinator will stop it later. */
int host_axis_running(int axis) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return 0;
    }
    gen_axis_snapshot_t snap;
    if (!gen_hw_axis_snapshot(axis, &snap)) {
        return 0;
    }
    return snap.running ? 1 : 0;
}

void host_set_ra_deg(float deg) {
    int64_t steps = motors_deg_to_steps(deg);
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_steps = steps;
    portEXIT_CRITICAL(&motors_state_lock);
    gen_hw_set_executed(AXIS_RA, steps);
}

void host_set_dec_deg(float deg) {
    int64_t steps = motors_deg_to_steps(deg);
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.dec_steps = steps;
    portEXIT_CRITICAL(&motors_state_lock);
    gen_hw_set_executed(AXIS_DEC, steps);
}

/* Set an exact canonical step position (for HOME-exactness tests). */
void host_set_ra_steps(int64_t steps) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_steps = steps;
    portEXIT_CRITICAL(&motors_state_lock);
    gen_hw_set_executed(AXIS_RA, steps);
}

void host_set_dec_steps(int64_t steps) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.dec_steps = steps;
    portEXIT_CRITICAL(&motors_state_lock);
    gen_hw_set_executed(AXIS_DEC, steps);
}

/* Drive SET_HOME (re-reference the current position) through the production entry point. */
int host_set_home(void) {
    return (int) motors_set_current_as_home();
}

/* Establish/update a maintained tracking session through the production entry point
 * (unified TRACKING).  The fixed Fine/Dynamic configuration selection is profile-owned. */
int host_tracking_start(float ra_dps, float dec_dps, unsigned int operation_id) {
    return (int) motors_tracking_start(ra_dps, dec_dps, (uint32_t) operation_id);
}

/* Terminate the active tracking session through the production entry point (TRACKING_STOP). */
int host_tracking_stop(void) {
    return (int) motors_tracking_stop();
}

/* Explicit operational-limit configuration through the production entry point (CONFIG_LIMITS). */
int host_set_limits(float ra_min, float ra_max, float dec_min, float dec_max) {
    return (int) motors_set_limits(ra_min, ra_max, dec_min, dec_max);
}

/* Read the current operational limits (test observability). */
float host_limits_ra_min(void) { return motors_current_state().limits.ra_min; }
float host_limits_ra_max(void) { return motors_current_state().limits.ra_max; }
float host_limits_dec_min(void) { return motors_current_state().limits.dec_min; }
float host_limits_dec_max(void) { return motors_current_state().limits.dec_max; }

/* Test-only: shrink the RA max operational limit in place, without the STOP the
 * production setter enforces, so a test can truncate a slew mid-flight. */
void host_set_ra_max_limit(float deg) {
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.limits.ra_max = deg;
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Test-only: change the generator's RA max limit directly (without touching
 * motors_state.limits), so a test can inject an unexpected limit termination into a
 * running finite move.  The production setter stops the mount and re-applies both
 * axes together, so it cannot produce this mid-flight condition. */
void host_gen_set_ra_max_limit(float deg) {
    gen_hw_set_limits(AXIS_RA,
                      motors_deg_to_steps(motors_state.limits.ra_min),
                      motors_deg_to_steps(deg));
}

/* Test-only: change the generator's DEC max limit directly (unexpected limit on DEC). */
void host_gen_set_dec_max_limit(float deg) {
    gen_hw_set_limits(AXIS_DEC,
                      motors_deg_to_steps(motors_state.limits.dec_min),
                      motors_deg_to_steps(deg));
}

/* ── PCNT01 step-check diagnostic surface ─────────────────────────────── */

int host_stepcheck_available(void) {
    return stepcheck_available() ? 1 : 0;
}

void host_stepcheck_tick(void) {
    stepcheck_tick();
}

/* Flat snapshot of one stepcheck_sample_t (no nested structs/enums in ctypes). */
typedef struct {
    int available;
    int ra_valid;
    int64_t ra_elapsed_us;
    double ra_expected;
    int64_t ra_emitted_valid;
    int64_t ra_detected_valid;
    int64_t ra_emitted_total;
    int64_t ra_detected_total;
    int dec_valid;
    int64_t dec_elapsed_us;
    double dec_expected;
    int64_t dec_emitted_valid;
    int64_t dec_detected_valid;
    int64_t dec_emitted_total;
    int64_t dec_detected_total;
} StepcheckSnapshot;

void host_stepcheck_sample(StepcheckSnapshot *out) {
    stepcheck_sample_t s;
    (void) stepcheck_sample(&s);
    if (!out) return;
    out->available = s.available ? 1 : 0;
    const stepcheck_axis_sample_t *ra = &s.axis[AXIS_RA];
    const stepcheck_axis_sample_t *dec = &s.axis[AXIS_DEC];
    out->ra_valid = (int) ra->valid;
    out->ra_elapsed_us = (int64_t) ra->elapsed_us;
    out->ra_expected = ra->expected;
    out->ra_emitted_valid = ra->emitted_valid;
    out->ra_detected_valid = ra->detected_valid;
    out->ra_emitted_total = ra->emitted_total;
    out->ra_detected_total = ra->detected_total;
    out->dec_valid = (int) dec->valid;
    out->dec_elapsed_us = (int64_t) dec->elapsed_us;
    out->dec_expected = dec->expected;
    out->dec_emitted_valid = dec->emitted_valid;
    out->dec_detected_valid = dec->detected_valid;
    out->dec_emitted_total = dec->emitted_total;
    out->dec_detected_total = dec->detected_total;
}

/* Pure diagnostic math (wrap-correct deltas, expected frequency). */
unsigned int host_u32_delta(unsigned int prev, unsigned int cur) {
    return (unsigned int) stepcheck_u32_delta((uint32_t) prev, (uint32_t) cur);
}
double host_expected_hz(double velocity_dps, unsigned int mres,
                        double gear_ratio, double full_step_deg) {
    return stepcheck_expected_hz(velocity_dps, (uint16_t) mres, gear_ratio, full_step_deg);
}
int host_measure_condition(int status, int config, int guide, int manual,
                           double target_dps, double exec_dps, double eps) {
    return stepcheck_measure_condition((MotorsStatus) status, config,
                                       guide != 0, manual != 0,
                                       target_dps, exec_dps, eps) ? 1 : 0;
}
