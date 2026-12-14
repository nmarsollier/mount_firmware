/* Motors - motors_curve.c
 *
 * Pure motion-math core for the step generator (see motors_internal.h).  Hardware
 * independent.
 *
 * One segment is a constant-acceleration arc advanced at integer tick boundaries
 * by second-order finite differences:
 *
 *     p  += d1
 *     d1 += d2
 *
 * where d1 is the displacement of the current tick and d2 the constant second
 * difference (zero for a linear segment).  D1 starts at v*h + d2/2 so velocity,
 * not D1, stays continuous across a segment boundary.
 */

#include "motors_internal.h"

#include <math.h>
#include <stddef.h>

#include "esp_attr.h"

/* ── Fixed-point conversions ─────────────────────────────────────────────── */

/* Integer canonical steps to Q28.36, rejecting out-of-range input. */
IRAM_ATTR bool curve_q_from_int64(int64_t v, int64_t *out) {
    if (out == NULL) {
        return false;
    }
    const int64_t lim = (1LL << (63 - CURVE_Q_FRAC_BITS)) - 1;   /* 2^27 - 1 */
    if (v > lim || v < -lim) {
        return false;   /* out of the Q28.36 integer range */
    }
    /* Multiplication of |v| <= 2^27-1 by 2^36 cannot overflow and is
     * well-defined for both signs — unlike a left shift of a negative operand. */
    *out = v * CURVE_Q_ONE;
    return true;
}

/* Double to Q28.36, rounding to nearest; rejects non-finite / out of range. */
bool curve_q_from_double(double v, int64_t *out) {
    if (out == NULL) {
        return false;
    }
    if (!isfinite(v)) {
        return false;
    }
    /* Reject |v| >= 2^27: the result would not fit the Q28.36 integer range.
     * 2^27 is exactly representable as a double. */
    if (v >= 134217728.0 || v <= -134217728.0) {
        return false;
    }
    *out = (int64_t) llround(v * (double) CURVE_Q_ONE);
    return true;
}

/* Q28.36 to double. */
double curve_q_to_double(int64_t q) {
    return (double) q / (double) CURVE_Q_ONE;
}

/* Advance (p, d1) by `n` ticks of a constant-d2 segment; false on overflow. */
IRAM_ATTR bool curve_advance_n(int64_t *p, int64_t *d1, int64_t d2, int64_t n) {
    if (n <= 0) {
        return true;
    }

    int64_t t1;      /* n * d1 */
    if (__builtin_mul_overflow(n, *d1, &t1)) {
        return false;
    }

    int64_t comb;    /* n * (n - 1) / 2 */
    if (__builtin_mul_overflow(n, n - 1, &comb)) {
        return false;
    }
    comb /= 2;

    int64_t t2;      /* n(n-1)/2 * d2 */
    if (__builtin_mul_overflow(comb, d2, &t2)) {
        return false;
    }

    int64_t s;
    if (__builtin_add_overflow(t1, t2, &s)) {
        return false;
    }
    int64_t p_new;
    if (__builtin_add_overflow(*p, s, &p_new)) {
        return false;
    }

    int64_t t3;      /* n * d2 */
    if (__builtin_mul_overflow(n, d2, &t3)) {
        return false;
    }
    int64_t d1_new;
    if (__builtin_add_overflow(*d1, t3, &d1_new)) {
        return false;
    }

    *p = p_new;
    *d1 = d1_new;
    return true;
}

/* ── Finite trajectory ───────────────────────────────────────────────────── */

/* Round half away from zero for positive operands (num > 0, den > 0), using the
 * quotient and remainder so `num + den/2` cannot overflow. */
static int64_t q_div_round(int64_t num, int64_t den) {
    const int64_t q = num / den;
    const int64_t r = num % den;
    return (r >= den - r) ? q + 1 : q;   /* 2*r >= den  <=>  round half up */
}

/* Reset a trajectory to the empty state before an early return. */
static void traj_clear(curve_trajectory_t *traj) {
    traj->count = 0;
    traj->n_total = 0;
    traj->disp = 0;
    traj->destination = 0;
    traj->v_peak_d1 = 0;
}

/* Peak velocity (steps/s) a finite move actually reaches: the cruise ceiling for
 * a trapezoid, or the triangular apex for a short move.  Shared with the planner
 * so the microstep selector reuses the same trapezoid/triangle decision. */
double curve_peak_velocity(int64_t distance, double v_max, double a_accel,
                           double a_decel) {
    if (distance == 0 || !isfinite(v_max) || !isfinite(a_accel) || !isfinite(a_decel)
        || v_max <= 0.0 || a_accel <= 0.0 || a_decel <= 0.0) {
        return 0.0;
    }
    if (distance == INT64_MIN) {
        return 0.0;
    }
    uint64_t abs_dist = (distance > 0) ? (uint64_t) distance
                                       : (uint64_t) (-(distance + 1)) + 1;
    const double D = (double) abs_dist;
    const double d_a = (v_max * v_max) / (2.0 * a_accel);
    const double d_d = (v_max * v_max) / (2.0 * a_decel);
    if (D >= d_a + d_d) {
        return v_max;   /* trapezoid: cruise reached */
    }
    return sqrt(2.0 * D * a_accel * a_decel / (a_accel + a_decel));   /* triangle */
}

/* Plan a finite trapezoidal/triangular move from rest to rest. */
bool curve_plan_finite(int64_t distance, double v_max, double a_accel,
                       double a_decel, double h, curve_trajectory_t *traj) {
    if (traj == NULL) {
        return false;
    }
    traj_clear(traj);

    if (distance == 0) {
        return true;   /* empty trajectory; destination == 0 */
    }
    if (!isfinite(v_max) || !isfinite(a_accel) || !isfinite(a_decel) || !isfinite(h)) {
        return false;
    }
    if (v_max <= 0.0 || a_accel <= 0.0 || a_decel <= 0.0 || h <= 0.0) {
        return false;
    }
    if (distance == INT64_MIN) {
        return false;
    }
    uint64_t abs_dist = (distance > 0) ? (uint64_t) distance
                                       : (uint64_t) (-(distance + 1)) + 1;
    if (abs_dist > (uint64_t) CURVE_MAX_DISTANCE) {
        return false;
    }

    const int sign = (distance > 0) ? 1 : -1;
    const double D = (double) abs_dist;

    /* Continuous trapezoidal profile; a move shorter than the two ramp legs
     * degenerates to a triangle whose apex sits below v_max. */
    const double v_peak = curve_peak_velocity(distance, v_max, a_accel, a_decel);
    double t_a, t_c, t_d;
    if (v_peak >= v_max) {
        /* trapezoid: cruise reached */
        const double d_a = (v_max * v_max) / (2.0 * a_accel);
        const double d_d = (v_max * v_max) / (2.0 * a_decel);
        t_a = v_max / a_accel;
        t_d = v_max / a_decel;
        t_c = (D - d_a - d_d) / v_max;
    } else {
        /* triangle: apex below v_max */
        t_a = v_peak / a_accel;
        t_d = v_peak / a_decel;
        t_c = 0.0;
    }

    /* Tick counts, with a range check before the double->int conversion. */
    const double na = t_a / h;
    const double nd = t_d / h;
    const double nc = t_c / h;
    if (!isfinite(na) || !isfinite(nd) || !isfinite(nc)) {
        return false;
    }
    if (na >= (double) INT64_MAX || nd >= (double) INT64_MAX || nc >= (double) INT64_MAX) {
        return false;
    }
    int64_t n_a = (int64_t) llround(na);
    int64_t n_d = (int64_t) llround(nd);
    int64_t n_c = (int64_t) llround(nc);
    if (n_a < 1) {
        n_a = 1;
    }
    if (n_d < 1) {
        n_d = 1;
    }
    if (n_c < 0) {
        n_c = 0;
    }

    /* Solve the peak D1 so the raw integral equals `distance` exactly:
     * disp = d1_cruise * (n_a + 2*n_c + n_d) / 2  =>  d1_cruise = 2*D / denom. */
    int64_t twice_nc;
    if (__builtin_mul_overflow(n_c, 2, &twice_nc)) {
        return false;
    }
    int64_t denom;
    if (__builtin_add_overflow(n_a, twice_nc, &denom)) {
        return false;
    }
    if (__builtin_add_overflow(denom, n_d, &denom)) {
        return false;
    }
    if (denom <= 0) {
        return false;
    }

    int64_t num;
    if (__builtin_mul_overflow((int64_t) abs_dist, 2, &num)) {
        return false;
    }
    if (__builtin_mul_overflow(num, CURVE_Q_ONE, &num)) {
        return false;
    }
    const int64_t d1_cruise = q_div_round(num, denom);
    if (d1_cruise <= 0) {
        return false;   /* degenerate: move too small for the tick grid */
    }

    const int64_t d2a = q_div_round(d1_cruise, n_a);
    const int64_t d2d = -q_div_round(d1_cruise, n_d);

    uint8_t c = 0;
    traj->seg[c++] = (curve_segment_t){ .n = n_a, .d1_start = d2a / 2, .d2 = d2a };
    if (n_c > 0) {
        traj->seg[c++] = (curve_segment_t){ .n = n_c, .d1_start = d1_cruise, .d2 = 0 };
    }
    traj->seg[c++] = (curve_segment_t){ .n = n_d, .d1_start = d1_cruise + d2d / 2, .d2 = d2d };
    traj->count = c;

    if (sign < 0) {
        for (uint8_t i = 0; i < c; i++) {
            traj->seg[i].d1_start = -traj->seg[i].d1_start;
            traj->seg[i].d2 = -traj->seg[i].d2;
        }
    }
    traj->v_peak_d1 = (sign < 0) ? -d1_cruise : d1_cruise;

    /* Exact raw integral and tick count, via the overflow-checked advance. */
    int64_t disp = 0;
    int64_t n_total = 0;
    for (uint8_t i = 0; i < c; i++) {
        int64_t p = 0;
        int64_t d1 = traj->seg[i].d1_start;
        if (!curve_advance_n(&p, &d1, traj->seg[i].d2, traj->seg[i].n)) {
            traj_clear(traj);
            return false;
        }
        if (__builtin_add_overflow(disp, p, &disp)) {
            traj_clear(traj);
            return false;
        }
        if (__builtin_add_overflow(n_total, traj->seg[i].n, &n_total)) {
            traj_clear(traj);
            return false;
        }
    }
    traj->disp = disp;
    traj->n_total = n_total;
    traj->destination = distance;

    /* Bounded integral/destination error: the raw integral must stay within one
     * canonical step of the destination.  The destination boundary condition in
     * curve_trajectory_desired() turns this bound into an exact pulse count, so
     * a >= 1-step residual (degenerate input) is refused rather than emitted. */
    const int64_t target = distance * CURVE_Q_ONE;   /* |distance| <= 2^25, safe */
    const int64_t err = disp - target;
    if (err >= CURVE_Q_ONE || err <= -CURVE_Q_ONE) {
        traj_clear(traj);
        return false;
    }
    return true;
}

/* Plan a velocity transition from v0_d1 to v1_d1 at acceleration magnitude d2_mag.  Each leg
 * rounds its tick count up and re-derives its second difference so the magnitude never exceeds
 * d2_mag while the terminal velocity lands on the requested value (a non-divisible difference is
 * rounded to the nearest tick without exceeding d2_mag).  The first tick of every leg starts at
 * the half-acceleration term v0 + d2/2, the existing finite-difference convention, so velocity —
 * not the per-tick displacement — is continuous at the replacement boundary.  A reversal
 * decelerates through zero before accelerating to the opposite-sign terminal velocity. */
bool curve_plan_velocity_transition(int64_t v0_d1, int64_t v1_d1, int64_t d2_mag,
                                    curve_trajectory_t *traj) {
    if (traj == NULL || d2_mag <= 0) {
        return false;
    }
    traj_clear(traj);
    if (v0_d1 == v1_d1) {
        return true;   /* already at the target velocity: empty curve */
    }

    uint8_t c = 0;
    if ((v0_d1 > 0 && v1_d1 < 0) || (v0_d1 < 0 && v1_d1 > 0)) {
        /* Reversal: decelerate through zero, then accelerate toward the opposite-sign terminal
         * velocity.  The accel leg's second difference takes v1's sign (the opposite direction). */
        const int64_t mag0 = (v0_d1 > 0) ? v0_d1 : -v0_d1;
        const int64_t mag1 = (v1_d1 > 0) ? v1_d1 : -v1_d1;
        const int64_t n0 = (mag0 + d2_mag - 1) / d2_mag;
        const int64_t n1 = (mag1 + d2_mag - 1) / d2_mag;
        if (n0 < 1 || n1 < 1) {
            return false;
        }
        /* The first reversal segment must decelerate the current signed velocity toward zero, so
         * its second difference opposes v0's sign (negative for a positive v0, positive for a
         * negative v0).  The second segment then accelerates toward v1's sign. */
        const int64_t d2_0 = (v0_d1 > 0 ? -1 : 1) * q_div_round(mag0, n0); /* toward zero */
        const int64_t d2_1 = (v1_d1 > 0 ? 1 : -1) * q_div_round(mag1, n1); /* toward v1   */
        traj->seg[c++] = (curve_segment_t){ .n = n0, .d1_start = v0_d1 + d2_0 / 2, .d2 = d2_0 };
        traj->seg[c++] = (curve_segment_t){ .n = n1, .d1_start = d2_1 / 2, .d2 = d2_1 };
    } else {
        int64_t delta;
        if (__builtin_sub_overflow(v1_d1, v0_d1, &delta)) {
            return false;
        }
        if (delta == 0 || delta == INT64_MIN) {
            return false;
        }
        const int64_t mag = (delta > 0) ? delta : -delta;
        const int64_t n = (mag + d2_mag - 1) / d2_mag;   /* ceil, >= 1 */
        const int64_t d2 = (delta > 0 ? 1 : -1) * q_div_round(mag, n);   /* |d2| <= d2_mag */
        traj->seg[c++] = (curve_segment_t){ .n = n, .d1_start = v0_d1 + d2 / 2, .d2 = d2 };
    }
    traj->count = c;

    /* Raw integral and tick count for the timing shape (no destination check: a transition is
     * not destination-snapped). */
    int64_t disp = 0;
    int64_t n_total = 0;
    for (uint8_t i = 0; i < c; i++) {
        int64_t p = 0;
        int64_t d1 = traj->seg[i].d1_start;
        if (!curve_advance_n(&p, &d1, traj->seg[i].d2, traj->seg[i].n)) {
            traj_clear(traj);
            return false;
        }
        if (__builtin_add_overflow(disp, p, &disp)) {
            traj_clear(traj);
            return false;
        }
        if (__builtin_add_overflow(n_total, traj->seg[i].n, &n_total)) {
            traj_clear(traj);
            return false;
        }
    }
    traj->disp = disp;
    traj->n_total = n_total;
    traj->destination = disp / CURVE_Q_ONE;   /* travelled distance (diagnostic) */
    traj->v_peak_d1 = v1_d1;
    return true;
}

/* Raw integral at tick `t` (the timing shape, independent of destination). */
bool curve_trajectory_integral(const curve_trajectory_t *traj, int64_t t, int64_t *out) {
    if (out == NULL) {
        return false;
    }
    int64_t p = 0;
    for (uint8_t i = 0; i < traj->count && t > 0; i++) {
        const int64_t n = traj->seg[i].n;
        int64_t d1 = traj->seg[i].d1_start;
        if (t <= n) {
            if (!curve_advance_n(&p, &d1, traj->seg[i].d2, t)) {
                return false;
            }
            t = 0;
        } else {
            if (!curve_advance_n(&p, &d1, traj->seg[i].d2, n)) {
                return false;
            }
            t -= n;
        }
    }
    *out = p;   /* t >= n_total: final integral `disp`, no extrapolation */
    return true;
}

/* Effective desired position at tick `t`, clamped and then snapped to the
 * destination once the trajectory expires. */
bool curve_trajectory_desired(const curve_trajectory_t *traj, int64_t t, int64_t *out) {
    if (out == NULL) {
        return false;
    }
    /* Once the trajectory expires, the desired position is exactly the
     * destination — a short integral is snapped so the last owed pulse is still
     * emitted. */
    if (t >= traj->n_total) {
        /* destination is bounded by CURVE_MAX_DISTANCE (< 2^27), so this never
         * fails; propagate the failure anyway for a defensive caller. */
        return curve_q_from_int64(traj->destination, out);
    }
    int64_t p;
    if (!curve_trajectory_integral(traj, t, &p)) {
        return false;
    }
    int64_t dest_q;
    if (!curve_q_from_int64(traj->destination, &dest_q)) {
        return false;
    }
    /* Clamp so the desired position never exceeds the destination in the
     * direction of motion (an overshooting integral is held at the destination). */
    if (traj->destination >= 0) {
        *out = (p > dest_q) ? dest_q : p;
    } else {
        *out = (p < dest_q) ? dest_q : p;
    }
    return true;
}

/* ── PulseGuide ──────────────────────────────────────────────────────────── */

/* Elapsed ticks of a guide, capped at its duration. */
static int64_t IRAM_ATTR guide_elapsed(int64_t now, int64_t start, int64_t duration) {
    int64_t elapsed = (now >= start) ? now - start : 0;
    if (elapsed > duration) {
        elapsed = duration;
    }
    return elapsed;
}

/* Start a guide, consolidating any active one first. */
bool curve_guide_start(curve_guide_t *g, int64_t d1, int64_t now, int64_t duration) {
    if (!curve_guide_consolidate(g, now)) {
        return false;
    }
    g->d1 = d1;
    g->start = now;
    g->duration = duration;
    return true;
}

/* Fold the active guide into accrued and clear it. */
bool curve_guide_consolidate(curve_guide_t *g, int64_t now) {
    if (g->d1 == 0) {
        return true;
    }
    const int64_t elapsed = guide_elapsed(now, g->start, g->duration);
    int64_t delta;
    if (__builtin_mul_overflow(g->d1, elapsed, &delta)) {
        return false;
    }
    int64_t acc;
    if (__builtin_add_overflow(g->accrued, delta, &acc)) {
        return false;
    }
    g->accrued = acc;   /* committed atomically only on success */
    g->d1 = 0;
    g->start = 0;
    g->duration = 0;
    return true;
}

/* Total guide displacement (accrued + active) at `now`, without mutating. */
IRAM_ATTR bool curve_guide_displacement(const curve_guide_t *g, int64_t now, int64_t *out) {
    if (out == NULL) {
        return false;
    }
    int64_t total = g->accrued;
    if (g->d1 != 0) {
        const int64_t elapsed = guide_elapsed(now, g->start, g->duration);
        int64_t active;
        if (__builtin_mul_overflow(g->d1, elapsed, &active)) {
            return false;
        }
        if (__builtin_add_overflow(total, active, &total)) {
            return false;
        }
    }
    *out = total;
    return true;
}
