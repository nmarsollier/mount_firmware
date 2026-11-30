/* Geometry — geometry_fork.c
 *
 * Fork equatorial geometry: converts between mechanical axis angles and the sky
 * for a polar-aligned fork in either hemisphere.  Pure — site, instant and
 * limits arrive in the GeometryContext.
 *
 * Conventions (R = ra_axis_deg, D = dec_axis_deg, both degrees; D is linear).
 * Home (R=0, D=0) points at the reference celestial pole — north for lat > 0,
 * south otherwise — and increasing R moves the pointing west.
 *
 * Forward: x = sin D cos R, y = sin D sin R, z = p cos D, with p = +1 north and
 * -1 south; dec = atan2(z, hypot(x,y)), H = atan2(y, x), RA = LST - H.
 *
 * Reverse: enumerates the equivalent axis representations produced by the flip
 * symmetry and the 360-degree periodicity and keeps the one with the least
 * total axis travel from the current position.  At a celestial pole RA is
 * indeterminate, so the current R is kept and the requested pole is honoured.
 * With a slew speed each candidate is advanced by the sidereal rate over its
 * own travel time before being validated, so a target that would drift past a
 * limit is still reachable through the other solution.
 */
#include "mount_geometry.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "mount_profile.h"

#include "motion/axis_units.h"
#include "motion/slew_ramp.h"

#define MOUNT_PI             3.14159265358979323846
#define MOUNT_POLE_SIN_EPS   1e-6    /* |sin D| < this => pole (≈0.51 microstep) */
#define MOUNT_POLE_COS_EPS   1e-6    /* |cos dec| < this => celestial-pole target */

static double deg_to_rad(double d) { return d * MOUNT_PI / 180.0; }
static double rad_to_deg(double r) { return r * 180.0 / MOUNT_PI; }

/* Normalise RA hours to [0, 24). */
static float normalize_hours(double h) {
    h = fmod(h, 24.0);
    if (h < 0.0) h += 24.0;
    return (float) h;
}

/* Hemisphere pole sign: +1 north (lat > 0), -1 south (lat <= 0). */
static double pole_sign(float lat) {
    return (lat > 0.0f) ? 1.0 : -1.0;
}

/* Quantize a destination angle onto the shared axis-unit grid, clamping to the
 * nearest step whose degree value stays inside the limits (they are never
 * rounded outward).  Fails when the interval holds no representable step. */
static bool quantize_within(double degrees, float limit_min,
                            float limit_max, float *out) {
    double step = axis_deg_per_step();
    int64_t lo = (int64_t) ceil(limit_min / step);
    int64_t hi = (int64_t) floor(limit_max / step);
    if (lo > hi) {
        return false;   /* interval narrower than one step: no valid step */
    }

    int64_t steps;
    if (!axis_deg_to_steps(degrees, &steps)) {
        return false;   /* non-finite or out-of-range destination */
    }
    if (steps < lo) steps = lo;
    if (steps > hi) steps = hi;

    double deg = axis_steps_to_deg(steps);
    if (deg < limit_min || deg > limit_max) {
        return false;   /* float round-trip landed outside the limits */
    }

    *out = (float) deg;
    return true;
}

/* Convert a mechanical axis pointing to the sky. */
EquatorialCoordinates geometry_axis_to_equatorial(const GeometryContext *ctx,
                                                  AxisCoordinates axis) {
    EquatorialCoordinates out;
    double p = pole_sign(ctx->lat_deg);

    double R = deg_to_rad(axis.ra_axis_deg);
    double D = deg_to_rad(axis.dec_axis_deg);
    double sD = sin(D);
    double x = sD * cos(R);
    double y = sD * sin(R);
    double z = p * cos(D);

    double dec_deg = rad_to_deg(atan2(z, hypot(x, y)));
    double lst = geometry_lst(ctx->lon_deg, ctx->unix_seconds);

    double ra_hours;
    if (fabs(sD) < MOUNT_POLE_SIN_EPS) {
        /* Celestial pole: RA is indeterminate. Finite, deterministic convention
         * derived from the current position: ra = LST - R/15. */
        ra_hours = lst - axis.ra_axis_deg / 15.0;
    } else {
        double H = rad_to_deg(atan2(y, x));
        ra_hours = lst - H / 15.0;
    }

    out.ra_hours = normalize_hours(ra_hours);
    out.dec_deg = (float) dec_deg;
    return out;
}

/* Convert a sky target to the least-travel mechanical solution, advancing each
 * candidate by the sidereal rate over its travel time so the arrival stays
 * inside the limits. */
bool geometry_equatorial_to_axis(const GeometryContext *ctx,
                                 EquatorialCoordinates eq,
                                 AxisCoordinates current,
                                 PierSideRequirement required,
                                 float speed_dps,
                                 AxisCoordinates *out) {
    /* The fork has no pier-side selection: an explicit EAST/WEST request is not
     * applicable and is rejected. */
    if (required != PIER_SIDE_AUTO) {
        return false;
    }

    if (!out || !isfinite(eq.ra_hours) || !isfinite(eq.dec_deg) ||
        !isfinite(current.ra_axis_deg) || !isfinite(current.dec_axis_deg) ||
        eq.dec_deg < -90.0f || eq.dec_deg > 90.0f) {
        return false;
    }

    double p = pole_sign(ctx->lat_deg);
    double dec = eq.dec_deg;
    double step = axis_steps_to_deg(1);   /* one microstep: tie tolerance + quantization */
    const GeometryLimits *limits = &ctx->limits;

    /* Celestial-pole target: RA is arbitrary.  Keep the current R (when valid)
     * and pick the representation of the requested pole with the least DEC
     * travel, so a request for one pole never falls back to the other. */
    if (fabs(cos(deg_to_rad(dec))) < MOUNT_POLE_COS_EPS) {
        double c = 90.0 - p * dec;               /* ~0 (reference) or ~180 (opposite) */
        double d_base = (c < 90.0) ? 0.0 : 180.0;
        int m_min = (int) ceil((limits->dec_min - d_base) / 360.0);
        int m_max = (int) floor((limits->dec_max - d_base) / 360.0);

        double best_d = NAN, best_cost = INFINITY;
        for (int m = m_min; m <= m_max; m++) {
            double D = d_base + 360.0 * m;
            double cost = fabs(D - current.dec_axis_deg);
            if (cost < best_cost) { best_cost = cost; best_d = D; }
        }
        if (!isfinite(best_d)) return false;
        if (current.ra_axis_deg < limits->ra_min || current.ra_axis_deg > limits->ra_max) {
            return false;
        }
        float d_q;
        if (!quantize_within(best_d, limits->dec_min, limits->dec_max, &d_q)) {
            return false;
        }
        out->ra_axis_deg = current.ra_axis_deg;
        out->dec_axis_deg = d_q;
        out->pier_side = -1;   /* fork: no pier side */
        return true;
    }

    double c = 90.0 - p * dec;
    double alpha = fmod(eq.ra_hours, 24.0);
    if (alpha < 0.0) alpha += 24.0;
    double lst = geometry_lst(ctx->lon_deg, ctx->unix_seconds);
    double H = 15.0 * (lst - alpha);   /* degrees */

    bool found = false;
    double best_cost = INFINITY, best_dr = INFINITY, best_dd = INFINITY;
    double best_ra = NAN, best_dec = NAN;

    for (int b = 0; b <= 1; b++) {
        double r0 = H + 180.0 * b;
        double d0 = (b == 0) ? c : -c;
        /* Widen the lower k bound so a candidate just below ra_min at request
         * time, but inside the limits once arrival-compensated, is still
         * considered. */
        int k_min = (int) ceil((limits->ra_min - r0) / 360.0) - 1;
        int k_max = (int) floor((limits->ra_max - r0) / 360.0);
        int m_min = (int) ceil((limits->dec_min - d0) / 360.0);
        int m_max = (int) floor((limits->dec_max - d0) / 360.0);

        for (int k = k_min; k <= k_max; k++) {
            double R = r0 + 360.0 * k;   /* RA axis at the request time */
            for (int m = m_min; m <= m_max; m++) {
                double D = d0 + 360.0 * m;

                /* The sky advances during the slew: each candidate is advanced
                 * by the sidereal rate over ITS OWN travel time, then validated
                 * against the limits before the minimum-travel choice. */
                double dr = fabs(R - current.ra_axis_deg);
                double dd = fabs(D - current.dec_axis_deg);
                /* Ramp-aware travel time: the slower axis bounds the duration,
                 * and the accel/decel ramp makes it slower than constant
                 * velocity. */
                double ra_dur = slew_ramp_duration(&mount_profile.slew, (float) dr, speed_dps);
                double dec_dur = slew_ramp_duration(&mount_profile.slew, (float) dd, speed_dps);
                double duration = fmax(ra_dur, dec_dur);
                double R_arr = R + GEOMETRY_SIDEREAL_DPS * duration;

                if (R_arr < limits->ra_min || R_arr > limits->ra_max) continue;

                /* Discard a candidate whose arrival interval holds no
                 * representable step. */
                float R_q, D_q;
                if (!quantize_within(R_arr, limits->ra_min, limits->ra_max, &R_q) ||
                    !quantize_within(D, limits->dec_min, limits->dec_max, &D_q)) {
                    continue;
                }

                double dr_arr = fabs(R_arr - current.ra_axis_deg);
                double cost = dr_arr + dd;

                bool better;
                if (fabs(cost - best_cost) > step) {
                    better = cost < best_cost;
                } else if (fabs(dr_arr - best_dr) > step) {
                    better = dr_arr < best_dr;
                } else if (fabs(dd - best_dd) > step) {
                    better = dd < best_dd;
                } else {
                    /* Fully tied: fixed order wins (A before B, k asc, m asc). */
                    better = false;
                }

                if (better) {
                    best_cost = cost; best_dr = dr_arr; best_dd = dd;
                    best_ra = R_q; best_dec = D_q;
                    found = true;
                }
            }
        }
    }

    if (!found) return false;
    out->ra_axis_deg = (float) best_ra;
    out->dec_axis_deg = (float) best_dec;
    out->pier_side = -1;   /* fork: no pier side */
    return true;
}

/* Resolve a goto with the minimum-travel strategy and estimate its duration. */
bool geometry_plan_goto(const GeometryContext *ctx, EquatorialCoordinates eq,
                        AxisCoordinates current, PierSideRequirement required,
                        float speed_dps, GotoPlan *plan) {
    if (!plan) {
        return false;
    }
    if (!geometry_equatorial_to_axis(ctx, eq, current, required, speed_dps,
                                     &plan->target)) {
        return false;
    }
    plan->pier_side = -1;   /* fork: no pier side */
    float dr = fabsf(plan->target.ra_axis_deg - current.ra_axis_deg);
    float dd = fabsf(plan->target.dec_axis_deg - current.dec_axis_deg);
    plan->duration_s = fmaxf(slew_ramp_duration(&mount_profile.slew, dr, speed_dps),
                             slew_ramp_duration(&mount_profile.slew, dd, speed_dps));
    return true;
}
