#pragma once

#include <stdbool.h>

/* Sidereal tracking rate (degrees/second). */
#define GEOMETRY_SIDEREAL_DPS 0.004178074f

/*
 * Mount geometry — the bridge between the sky and the mechanical axes.
 *
 * Converts a pointing between equatorial coordinates and the mount's axis
 * space, and plans gotos by choosing a mechanical solution and accounting for
 * the sky moving during the slew.
 *
 * Pure and deterministic: every conversion takes an explicit GeometryContext
 * (site, instant, limits) and reads no global state, wall clock or motor state.
 *
 * Coordinate spaces:
 *   Equatorial (sky):   RA in decimal hours [0,24), DEC in degrees [-90,90].
 *   Axis (mechanical):  RA/DEC axis angles in degrees from HOME.  DEC is linear
 *                       and is NOT normalised as a circle.
 */

/* A pointing on the sky. */
typedef struct {
    float ra_hours;     /* right ascension, hours [0,24) */
    float dec_deg;      /* declination, degrees [-90,90] */
} EquatorialCoordinates;

/* A pointing in the mount's mechanical axis space.  The forward conversion also
 * reports the pier side it implies. */
typedef struct {
    float ra_axis_deg;  /* RA axis angle from HOME, degrees  */
    float dec_axis_deg; /* DEC axis angle from HOME, degrees */
    int pier_side;      /* 0 = pierEast, 1 = pierWest        */
} AxisCoordinates;

/* Which side of the pier a goto must land on (a German-mount concern; the fork
 * has no pier side). */
typedef enum {
    PIER_SIDE_AUTO = -1,   /* let the geometry choose under its policy */
    PIER_SIDE_EAST = 0,
    PIER_SIDE_WEST = 1,
} PierSideRequirement;

/* Mechanical travel limits (axis degrees) that a conversion must respect. */
typedef struct {
    float ra_min;   /* lowest RA axis angle, degrees  */
    float ra_max;   /* highest RA axis angle, degrees */
    float dec_min;  /* lowest DEC axis angle, degrees */
    float dec_max;  /* highest DEC axis angle, degrees */
} GeometryLimits;

/* Immutable inputs of one conversion: observer site, fractional instant and a
 * snapshot of the mechanical limits. */
typedef struct {
    float lat_deg;       /* site latitude; selects the reference pole (fork) */
    float lon_deg;       /* site longitude, east positive                    */
    double unix_seconds; /* fractional unix instant                          */
    GeometryLimits limits;
} GeometryContext;

/* Greenwich mean sidereal time in hours [0,24) at a fractional instant. */
double geometry_gmst_hours(double unix_seconds);

/* Local sidereal time in hours [0,24) at a longitude and fractional instant. */
float geometry_lst(float lon_deg, double unix_seconds);

/* Convert a mechanical axis pointing back to the sky.  Pure. */
EquatorialCoordinates geometry_axis_to_equatorial(const GeometryContext *ctx,
                                                  AxisCoordinates axis);

/* Convert a sky target to the mechanical axis pointing that reaches it.  Pure.
 * `required` is the German pier-side policy; the fork rejects anything but AUTO.
 * `speed_dps` drives arrival compensation: the fork advances each candidate by
 * the sidereal rate over its travel time, while the German model ignores it and
 * re-solves at arrival instead. */
bool geometry_equatorial_to_axis(const GeometryContext *ctx,
                                 EquatorialCoordinates eq,
                                 AxisCoordinates current,
                                 PierSideRequirement required,
                                 float speed_dps,
                                 AxisCoordinates *out);

/* A resolved goto: where the axes end, on which pier side, and the estimated
 * slew duration. */
typedef struct {
    AxisCoordinates target; /* final mechanical target              */
    int pier_side;          /* PIER_SIDE_EAST/WEST, or -1 when none */
    float duration_s;       /* estimated single-slew time, seconds  */
} GotoPlan;

/* Plan a goto from a single context: choose the mechanical solution, account
 * for the sky moving during the slew and return the final axis target.  The
 * geometry owns the strategy — the German model locks a side and re-solves at
 * arrival; the fork takes the minimum-travel candidate.  Pure. */
bool geometry_plan_goto(const GeometryContext *ctx, EquatorialCoordinates eq,
                        AxisCoordinates current, PierSideRequirement required,
                        float speed_dps, GotoPlan *plan);
