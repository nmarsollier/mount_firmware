/* Motors — motors_curve.h
 *
 * EXPERIMENTAL (REF02.2A) — pure motion-math core for the REF02 generator.
 *
 * Q28.36 fixed point over signed int64, finite-difference advance, and
 * triangular/trapezoidal trajectory planning in canonical units.  Hardware
 * independent: no GPIO, timer, ISR or RTOS dependency.
 *
 * NOT part of the production build yet (not listed in main/CMakeLists.txt).
 * The host suite compiles it standalone (test/host/curve_driver.c).  During
 * this stage it has no production consumers.
 *
 * Units and domain
 * ----------------
 *   Position: canonical microsteps (integers); time: ticks of h seconds.
 *   Velocity: canonical steps/second; acceleration: canonical steps/second^2.
 *   Valid inputs to curve_plan_finite():
 *     - |distance| <= CURVE_MAX_DISTANCE (2^25 canonical steps; ~5x the widest
 *       profile, BFT 0.9 deg at +/-180 deg).
 *     - v_max, a_accel, a_decel, h finite and strictly positive.
 *     - the resulting tick counts and Q coefficients fit int64 (checked).
 *   Tick indices (guide `now`/`start`) are non-negative and monotonic.
 *
 * Integral vs desired position (E05)
 * ----------------------------------
 * A finite trajectory distinguishes two positions:
 *   - the RAW INTEGRAL of the segments (the timing shape), `disp` at the end;
 *   - the EFFECTIVE DESIRED position, which never exceeds the destination in the
 *     direction of motion and is fixed to the destination once the trajectory
 *     expires.  This boundary condition is what guarantees the exact pulse
 *     count under the emission rule `|desired - executed| >= quantum`: an
 *     undershooting integral is snapped to the destination at expiry, so the
 *     last owed pulse is still emitted.  Temporal expiry does NOT mean physical
 *     completion — the generator keeps the destination until it is executed.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Q28.36 fixed point: 36 fractional bits over signed int64.
 * One canonical step == CURVE_Q_ONE.  Integer range is +/-2^27 canonical steps;
 * ULP is 2^-36 (~1.455e-11 canonical steps). */
#define CURVE_Q_FRAC_BITS 36
#define CURVE_Q_ONE       (1LL << CURVE_Q_FRAC_BITS)

/* Largest accepted |distance| (canonical steps).  Bounds the `2*|distance|`
 * numerator of the peak-velocity solve below 2^63. */
#define CURVE_MAX_DISTANCE ((int64_t)1 << 25)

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

/* Q -> nearest integer canonical steps (round half away from zero).  Overflow-
 * safe across the full int64 range. */
int64_t curve_q_round_int64(int64_t q);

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
    bool open;            /* true = open-ended linear curve (no destination) */
    int64_t n_total;      /* total ticks (sum of n); unused when open  */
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

/* Plan an open-ended constant-velocity curve (tracking / MoveAxis): a single
 * linear segment (d2 == 0) with no destination.  `velocity` is signed steps/s.
 * The destination boundary condition does not apply; the generator clamps the
 * desired position to its configured limits instead.  Returns false on invalid
 * input. */
bool curve_plan_linear(double velocity, double h, curve_trajectory_t *traj);

/* Raw integral (Q, relative to the start) at tick `t`: the finite-difference
 * sum of the segments, independent of the destination.  For t >= n_total the
 * result is the final integral `disp` (the deceleration is never extrapolated).
 * Returns false (leaving *out untouched) if the evaluation would overflow. */
bool curve_trajectory_integral(const curve_trajectory_t *traj, int64_t t, int64_t *out);

/* Effective desired position (Q) at tick `t`, with the destination boundary
 * condition (E05): while the trajectory runs the integral is clamped so it never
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
