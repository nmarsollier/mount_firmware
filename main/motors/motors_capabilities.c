/* Motors - motors_capabilities.c
 *
 * MA10 centralized effective-capability calculation.  From the minimal physical
 * profile parameters (full-step angle, gear ratio, per-regime MRES, per-regime
 * motor RPM ceiling) it derives — for one configuration on one axis — the effective
 * motor RPM as the minimum of the configured RPM, the STEP-generation budget and any
 * independent mechanical restriction, plus the associated angular velocity, STEP
 * frequency, nominal resolution, pulse-budget utilization and the limiting factor.
 * The symmetric acceleration magnitude is derived separately (motors_continuous_accel_dps2).
 *
 * This is the single authority for effective mechanical capabilities: production motion and the
 * protocol consume these derived values; the gateway never recomputes them.
 *
 * The STEP-budget RPM limit is the RPM-domain form of the existing pulse-budget
 * predicate (motors_microsteps_fits_for); both describe the same 20 000 Hz budget
 * and are kept consistent by construction (see the derivation below).
 */
#include "motors_internal.h"

#include <math.h>

bool motors_capability_compute(double full_step_deg, double gear_ratio,
                               uint16_t mres, double max_rpm,
                               double v_mech_dps, double step_budget_hz,
                               motors_capability_t *out) {
    if (out == NULL) {
        return false;
    }
    if (!motors_mres_supported(mres)) {
        return false;
    }
    if (!(full_step_deg > 0.0) || !isfinite(full_step_deg)
        || !(gear_ratio > 0.0) || !isfinite(gear_ratio)
        || !(max_rpm > 0.0) || !isfinite(max_rpm)
        || !(step_budget_hz > 0.0) || !isfinite(step_budget_hz)) {
        return false;
    }
    /* Independent mechanical restriction: 0 = none; positive finite = applicable;
     * negative or non-finite = invalid input (rejected, never silently ignored). */
    bool has_mech;
    if (v_mech_dps == 0.0) {
        has_mech = false;
    } else if (v_mech_dps > 0.0 && isfinite(v_mech_dps)) {
        has_mech = true;
    } else {
        return false;
    }

    /* Full steps per motor rev, and external pulses per motor rev. */
    const double full_steps_per_rev = 360.0 / full_step_deg;
    const double pulses_per_rev = full_steps_per_rev * (double) mres;

    /* Raw per-constraint RPM ceilings (unrounded). */
    const double rpm_config = max_rpm;
    const double rpm_step = 60.0 * step_budget_hz / pulses_per_rev;
    const double rpm_mech = has_mech ? gear_ratio * v_mech_dps / 6.0 : 0.0;

    /* Effective RPM = min(config, STEP, mech); deterministic tie-break: the more
     * restrictive hardware constraint wins (MECH over STEP over RPM). */
    double rpm_eff = rpm_config;
    motors_limit_factor_t factor = MOTORS_LIMIT_RPM;
    if (rpm_step <= rpm_eff) {
        rpm_eff = rpm_step;
        factor = MOTORS_LIMIT_STEP;
    }
    if (has_mech && rpm_mech <= rpm_eff) {
        rpm_eff = rpm_mech;
        factor = MOTORS_LIMIT_MECH;
    }
    if (!(rpm_eff > 0.0)) {
        return false;
    }

    /* Velocity ceiling of the binding constraint (deg/s): the reported float
     * velocity must never exceed it. */
    double v_limit;
    if (factor == MOTORS_LIMIT_MECH) {
        v_limit = v_mech_dps;
    } else if (factor == MOTORS_LIMIT_STEP) {
        v_limit = 6.0 * rpm_step / gear_ratio;
    } else {
        v_limit = 6.0 * rpm_config / gear_ratio;
    }

    /* A double→float cast can round upward past a ceiling, so report the floats
     * conservatively: walk down one float ULP at a time until the ceiling holds. */
    float velocity_f = (float) (6.0 * rpm_eff / gear_ratio);
    while ((double) velocity_f > v_limit) {
        velocity_f = nextafterf(velocity_f, 0.0f);
    }
    float step_hz_f = (float) (rpm_eff * pulses_per_rev / 60.0);
    while ((double) step_hz_f > step_budget_hz) {
        step_hz_f = nextafterf(step_hz_f, 0.0f);
    }

    out->rpm_eff = rpm_eff;
    out->velocity_dps = velocity_f;
    out->step_hz = step_hz_f;
    out->resolution_arcsec = (float) (3600.0 * full_step_deg
                                      / (gear_ratio * (double) mres));
    out->budget_used = (float) ((double) step_hz_f / step_budget_hz);
    out->limiting_factor = factor;
    return true;
}

bool motors_fine_high_validate_for(uint16_t fine_mres, uint16_t high_mres,
                                   float fine_max_rpm, float high_max_rpm,
                                   float hybrid_threshold_rpm,
                                   double gear_ratio, double full_step_deg) {
    if (!motors_mres_supported(fine_mres) || !motors_mres_supported(high_mres)) {
        return false;
    }
    /* High is the fast/coarse regime: never finer than Fine (equality is valid,
     * e.g. Monturita at 128 in both). */
    if (high_mres > fine_mres) {
        return false;
    }
    if (!(fine_max_rpm > 0.0f) || !isfinite(fine_max_rpm)
        || !(high_max_rpm > 0.0f) || !isfinite(high_max_rpm)
        || !(hybrid_threshold_rpm > 0.0f) || !isfinite(hybrid_threshold_rpm)
        || !(gear_ratio > 0.0) || !isfinite(gear_ratio)
        || !(full_step_deg > 0.0) || !isfinite(full_step_deg)) {
        return false;
    }

    motors_capability_t fine, high;
    if (!motors_capability_compute(full_step_deg, gear_ratio, fine_mres,
                                   (double) fine_max_rpm,
                                   0.0, (double) GEN_NORMAL_PULSE_HZ, &fine)) {
        return false;
    }
    if (!motors_capability_compute(full_step_deg, gear_ratio, high_mres,
                                   (double) high_max_rpm,
                                   0.0, (double) GEN_NORMAL_PULSE_HZ, &high)) {
        return false;
    }
    /* High effective capacity is never below Fine effective capacity. */
    if (high.rpm_eff < fine.rpm_eff) {
        return false;
    }
    return true;
}

bool motors_fine_high_validate(void) {
    if (!motors_fine_high_validate_for(
            mount_profile.fine_mres, mount_profile.high_mres,
            mount_profile.fine_max_rpm, mount_profile.high_max_rpm,
            mount_profile.hybrid_threshold_rpm,
            (double) mount_profile.gear_ratio, (double) mount_profile.full_step_deg)) {
        return false;
    }
    if (!(mount_profile.max_transition_time_s > 0.0f)
        || !isfinite(mount_profile.max_transition_time_s)) {
        return false;
    }
    /* Derived capabilities (velocity, resolution) and the derived symmetric acceleration must be
     * positive and finite — an unrepresentable derived value is an infeasible profile. */
    const float fine_v = motors_fine_velocity_dps();
    const float high_v = motors_high_velocity_dps();
    const float fine_r = motors_fine_resolution_arcsec();
    const float high_r = motors_high_resolution_arcsec();
    if (!(fine_v > 0.0f) || !isfinite(fine_v)
        || !(high_v > 0.0f) || !isfinite(high_v)
        || !(fine_r > 0.0f) || !isfinite(fine_r)
        || !(high_r > 0.0f) || !isfinite(high_r)) {
        return false;
    }
    const float accel = motors_continuous_accel_dps2();
    if (!(accel > 0.0f) || !isfinite(accel)) {
        return false;
    }
    /* The nominal hybrid threshold must yield a representable TPWMTHRS value. */
    if (motors_hybrid_tpwmthrs() == 0u) {
        return false;
    }
    /* Startup representability: the derived acceleration is positive and finite here, which is the
     * precondition for its Q28.36 conversion; an out-of-range acceleration would already have been
     * rejected by the checks above.  The runtime planners additionally reject any unrepresentable
     * Q value (curve_q_from_double returns false) as a defensive safety net, but that runtime
     * rejection is not the startup guarantee — this validation is. */
    return true;
}

float motors_continuous_accel_dps2(void) {
    /* Acceleration = effective maximum MoveAxis velocity / transition time.  The maximum
     * effective MoveAxis velocity is the High configuration's effective velocity (MoveAxis
     * auto-selects High for fast motion), computed from the actual effective capability —
     * not the nominal motor RPM alone. */
    if (!(mount_profile.max_transition_time_s > 0.0f)
        || !isfinite(mount_profile.max_transition_time_s)) {
        return 0.0f;
    }
    motors_capability_t high;
    if (!motors_capability_compute(
            (double) mount_profile.full_step_deg, (double) mount_profile.gear_ratio,
            mount_profile.high_mres, (double) mount_profile.high_max_rpm,
            0.0, (double) GEN_NORMAL_PULSE_HZ, &high)) {
        return 0.0f;
    }
    return (float) ((double) high.velocity_dps
                    / (double) mount_profile.max_transition_time_s);
}

/* Compute the effective capability of one continuous configuration, or return false (leaving *out
 * untouched) for an invalid configuration. */
static bool motors_config_capability(continuous_config_t config, motors_capability_t *out) {
    const uint16_t mres = (config == CONTINUOUS_CONFIG_FINE)
                          ? mount_profile.fine_mres : mount_profile.high_mres;
    const double max_rpm = (config == CONTINUOUS_CONFIG_FINE)
                           ? (double) mount_profile.fine_max_rpm
                           : (double) mount_profile.high_max_rpm;
    return motors_capability_compute((double) mount_profile.full_step_deg,
                                     (double) mount_profile.gear_ratio,
                                     mres, max_rpm, 0.0,
                                     (double) GEN_NORMAL_PULSE_HZ, out);
}

float motors_fine_velocity_dps(void) {
    motors_capability_t cap;
    return motors_config_capability(CONTINUOUS_CONFIG_FINE, &cap) ? cap.velocity_dps : 0.0f;
}

float motors_high_velocity_dps(void) {
    motors_capability_t cap;
    return motors_config_capability(CONTINUOUS_CONFIG_HIGH, &cap) ? cap.velocity_dps : 0.0f;
}

float motors_fine_resolution_arcsec(void) {
    motors_capability_t cap;
    return motors_config_capability(CONTINUOUS_CONFIG_FINE, &cap) ? cap.resolution_arcsec : 0.0f;
}

float motors_high_resolution_arcsec(void) {
    motors_capability_t cap;
    return motors_config_capability(CONTINUOUS_CONFIG_HIGH, &cap) ? cap.resolution_arcsec : 0.0f;
}

uint32_t motors_hybrid_tpwmthrs(void) {
    if (!(mount_profile.full_step_deg > 0.0f)
        || !(mount_profile.hybrid_threshold_rpm > 0.0f)) {
        return 0u;
    }
    /* f256 = N * R_threshold * 256 / 60; TPWMTHRS = round(fCLK / f256), with N the
     * full steps per motor rev and fCLK the nominal TMC2209 clock. */
    const double full_steps_per_rev = 360.0 / (double) mount_profile.full_step_deg;
    const double f256 = full_steps_per_rev
                        * (double) mount_profile.hybrid_threshold_rpm * 256.0 / 60.0;
    const double tpwmthrs = (double) TMC2209_NOMINAL_CLK_HZ / f256;
    if (!(tpwmthrs >= 1.0) || !isfinite(tpwmthrs) || tpwmthrs > 0xFFFFF) {
        return 0u;
    }
    return (uint32_t) llround(tpwmthrs);
}
