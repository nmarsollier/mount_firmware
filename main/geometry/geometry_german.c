/* Geometry — geometry_german.c
 *
 * German equatorial geometry for the southern hemisphere: converts between
 * mechanical axis angles and the sky.  Pure — site longitude, instant and
 * limits arrive in the GeometryContext.
 *
 * Home (ra_axis = dec_axis = 0) has the counterweight down and the scope on the
 * South Celestial Pole (RA = LST, DEC = -90).  The DEC axis is linear, not a
 * wrapped circle, and the sign of dec_axis encodes the pier side.  At home the
 * DEC movement plane is rotated from the meridian by
 * mount_profile.ra_reference_offset_deg; the RA axis must first rotate to that
 * angle before DEC opens toward the zenith.
 *
 * A German mount reaches the same sky point from two mechanically distinct
 * configurations, one on each side of the pier.  The pier-side policy chooses
 * between them:
 *   - AUTO leaving the WEST side flips to EAST once the target crosses the
 *     meridian, and rejects a flip it cannot complete rather than staying WEST.
 *   - AUTO from the EAST side stays EAST while it is reachable and returns to
 *     WEST only when EAST leaves the limits, so a goto just after a flip does
 *     not snap back across the meridian.
 *   - An explicit EAST or WEST forces that side and rejects an unreachable
 *     goto, letting a client demand a meridian flip.
 * The jump at the meridian is the flip itself, inherent to the design.
 */
#include "mount_geometry.h"

#include <math.h>
#include <stdbool.h>

#include "mount_profile.h"

#include "motion/slew_ramp.h"

/* Normalise a circular angle to [-180, +180).  +180 -> -180. */
static float normalize_degf(float d) {
    d = fmodf(d, 360.0f);
    if (d >= 180.0f)  d -= 360.0f;
    if (d < -180.0f)  d += 360.0f;
    return d;
}

/* Normalise hours to [0, 24).  fmodf keeps this O(1) and cannot spin forever on
 * a non-finite input. */
static float normalize_hoursf(float h) {
    h = fmodf(h, 24.0f);
    if (h < 0.0f) h += 24.0f;
    return h;
}

/* Validate against the mechanical limits snapshot in the context. */
static bool axis_within_limits(const GeometryContext *ctx, float ra, float dec) {
    return (ra >= ctx->limits.ra_min && ra <= ctx->limits.ra_max)
        && (dec >= ctx->limits.dec_min && dec <= ctx->limits.dec_max);
}

/* Convert a sky target to the mechanical solution chosen by the pier-side
 * policy, rejecting it when that side is unreachable. */
bool geometry_equatorial_to_axis(const GeometryContext *ctx,
                                 EquatorialCoordinates eq,
                                 AxisCoordinates current,
                                 PierSideRequirement required,
                                 float speed_dps,
                                 AxisCoordinates *out) {
    /* Arrival compensation happens by re-solving at the arrival instant (see
     * geometry_plan_goto), not here. */
    (void) speed_dps;

    if (!isfinite(eq.ra_hours) || !isfinite(eq.dec_deg)) {
        return false;
    }

    if (eq.dec_deg < -90.0f || eq.dec_deg > 90.0f) {
        return false;
    }

    /* Reject an out-of-range requirement before indexing the candidate table. */
    if (required < PIER_SIDE_AUTO || required > PIER_SIDE_WEST) {
        return false;
    }

    eq.ra_hours = normalize_hoursf(eq.ra_hours);

    double lst = geometry_gmst_hours(ctx->unix_seconds) + (ctx->lon_deg / 15.0);

    float ha_h = fmodf((float)(lst - eq.ra_hours), 24.0f);
    if (ha_h > 12.0f)  ha_h -= 24.0f;
    if (ha_h < -12.0f) ha_h += 24.0f;

    float ha_deg = ha_h * 15.0f;
    float dec_base = eq.dec_deg + 90.0f;

    typedef struct { float ra; float dec; int pier; } Candidate;
    Candidate c[2];

    /* pierEast: scope on east side of pier, pointing west.
     *   ra = -(offset - HA) = HA - offset   (negated for physical motor direction) */
    c[0].ra   = normalize_degf(ha_deg - mount_profile.ra_reference_offset_deg);
    c[0].dec  = dec_base;
    c[0].pier = 0;

    /* pierWest: scope on west side of pier, pointing east.
     *   ra = -(-offset - HA) = HA + offset   (negated for physical motor direction) */
    c[1].ra   = normalize_degf(ha_deg + mount_profile.ra_reference_offset_deg);
    c[1].dec  = -dec_base;
    c[1].pier = 1;

    /* Current side from the sign of the linear DEC axis (the same convention as
     * axis_to_equatorial).  AUTO then applies the asymmetric policy described
     * in the module header. */
    int current_side = (current.dec_axis_deg >= 0.0f) ? PIER_SIDE_EAST
                                                      : PIER_SIDE_WEST;

    int desired;
    bool allow_fallback;
    if (required == PIER_SIDE_AUTO) {
        if (current_side == PIER_SIDE_EAST) {
            desired = PIER_SIDE_EAST;    /* stick to EAST */
            allow_fallback = true;       /* -> WEST only when EAST is out of limits */
        } else if (ha_deg >= 0.0f) {
            desired = PIER_SIDE_EAST;    /* the flip: must not degrade to staying WEST */
            allow_fallback = false;
        } else {
            desired = PIER_SIDE_WEST;    /* stay WEST; EAST allowed if WEST unreachable */
            allow_fallback = true;
        }
    } else {
        desired = required;              /* PIER_SIDE_EAST or PIER_SIDE_WEST */
        allow_fallback = false;
    }

    int best = -1;
    if (axis_within_limits(ctx, c[desired].ra, c[desired].dec)) {
        best = desired;
    } else if (allow_fallback
               && axis_within_limits(ctx, c[1 - desired].ra, c[1 - desired].dec)) {
        best = 1 - desired;
    }

    if (best < 0) {
        return false;
    }

    out->ra_axis_deg  = c[best].ra;
    out->dec_axis_deg = c[best].dec;
    out->pier_side    = c[best].pier;

    return true;
}

/* Convert a mechanical axis pointing to the sky.  The sign of dec_axis encodes
 * the pier side: non-negative is pierEast (HA = ra + offset, DEC = dec - 90);
 * negative is pierWest (HA = ra - offset, DEC = -dec - 90). */
EquatorialCoordinates geometry_axis_to_equatorial(const GeometryContext *ctx,
                                                  AxisCoordinates axis) {
    EquatorialCoordinates out;

    /* DEC is computed directly for every position.  At dec_axis == 0 (the
     * exact pole) DEC is -90 and RA is degenerate: the formula still returns
     * a valid, if arbitrary, RA — no threshold erases the nearby cone. */
    float ha_deg, dec_deg;
    if (axis.dec_axis_deg >= 0.0f) {
        /* pierEast: stored = -(offset - HA) = HA - offset  ->  HA = ra + offset */
        ha_deg  = normalize_degf(axis.ra_axis_deg + mount_profile.ra_reference_offset_deg);
        dec_deg = axis.dec_axis_deg - 90.0f;
    } else {
        /* pierWest: stored = -(-offset - HA) = HA + offset  ->  HA = ra - offset */
        ha_deg  = normalize_degf(axis.ra_axis_deg - mount_profile.ra_reference_offset_deg);
        dec_deg = -axis.dec_axis_deg - 90.0f;
    }

    float ha_h = ha_deg / 15.0f;

    double lst = geometry_gmst_hours(ctx->unix_seconds) + (ctx->lon_deg / 15.0);

    out.ra_hours = normalize_hoursf((float)(lst - ha_h));

    if (dec_deg < -90.0f) dec_deg = -90.0f;
    if (dec_deg >  90.0f) dec_deg =  90.0f;
    out.dec_deg = dec_deg;

    return out;
}

/* Plan a goto: solve now, lock the chosen pier side, estimate the ramp duration
 * and re-solve at the arrival instant on that side. */
bool geometry_plan_goto(const GeometryContext *ctx, EquatorialCoordinates eq,
                        AxisCoordinates current, PierSideRequirement required,
                        float speed_dps, GotoPlan *plan) {
    if (!plan) {
        return false;
    }

    AxisCoordinates axis_now;
    if (!geometry_equatorial_to_axis(ctx, eq, current, required, 0.0f, &axis_now)) {
        return false;
    }
    PierSideRequirement locked = (axis_now.pier_side == PIER_SIDE_EAST)
                                 ? PIER_SIDE_EAST : PIER_SIDE_WEST;

    /* Two-axis slew: the slower axis (larger ramp duration) wins. */
    float ra_dist = fabsf(axis_now.ra_axis_deg - current.ra_axis_deg);
    float dec_dist = fabsf(axis_now.dec_axis_deg - current.dec_axis_deg);
    float duration = fmaxf(slew_ramp_duration(&mount_profile.slew, ra_dist, speed_dps),
                           slew_ramp_duration(&mount_profile.slew, dec_dist, speed_dps));

    /* Re-solve at the arrival instant on the locked side: same site/limits,
     * only the instant advances. */
    GeometryContext arrival = *ctx;
    arrival.unix_seconds = ctx->unix_seconds + (double) duration;
    if (!geometry_equatorial_to_axis(&arrival, eq, current, locked, 0.0f,
                                     &plan->target)) {
        return false;
    }
    plan->pier_side = locked;
    plan->duration_s = duration;
    return true;
}
