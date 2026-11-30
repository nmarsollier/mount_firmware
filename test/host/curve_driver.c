/* Host — driver for the REF02.2A motion-math core (motors_curve.c).
 *
 * Compiles motors_curve.c standalone and exposes a flat C ABI the Python tests
 * bind with ctypes, mirroring the pattern of slew_ramp_driver.c.  No RMT, RTOS
 * or hardware is involved.
 */
#include <stdint.h>

#include "motors_curve.h"

static curve_trajectory_t g_traj;
static int64_t g_p, g_d1;
static curve_guide_t g_guide;

/* ── fixed point (checked: 1 = ok, 0 = out of domain) ── */
int curve_driver_q_from_int64(int64_t v, int64_t *out) {
    return curve_q_from_int64(v, out) ? 1 : 0;
}
int curve_driver_q_from_double(double v, int64_t *out) {
    return curve_q_from_double(v, out) ? 1 : 0;
}
double curve_driver_q_to_double(int64_t q) { return curve_q_to_double(q); }
int64_t curve_driver_q_round(int64_t q) { return curve_q_round_int64(q); }
int64_t curve_driver_q_one(void) { return CURVE_Q_ONE; }
int64_t curve_driver_max_distance(void) { return CURVE_MAX_DISTANCE; }
int curve_driver_q_frac_bits(void) { return CURVE_Q_FRAC_BITS; }

/* ── finite-difference advance ── */
void curve_driver_advance_set(int64_t p, int64_t d1) { g_p = p; g_d1 = d1; }
int64_t curve_driver_advance_p(void) { return g_p; }
int64_t curve_driver_advance_d1(void) { return g_d1; }
int curve_driver_advance_n(int64_t d2, int64_t n) {
    return curve_advance_n(&g_p, &g_d1, d2, n) ? 1 : 0;
}

/* ── finite trajectory planning ── */
int curve_driver_plan(int64_t distance, double v_max, double a_accel,
                      double a_decel, double h) {
    return curve_plan_finite(distance, v_max, a_accel, a_decel, h, &g_traj) ? 1 : 0;
}
int curve_driver_count(void) { return (int) g_traj.count; }
int64_t curve_driver_n_total(void) { return g_traj.n_total; }
int64_t curve_driver_disp(void) { return g_traj.disp; }
int64_t curve_driver_destination(void) { return g_traj.destination; }
int64_t curve_driver_v_peak(void) { return g_traj.v_peak_d1; }
int64_t curve_driver_seg_n(int i) { return g_traj.seg[i].n; }
int64_t curve_driver_seg_d1(int i) { return g_traj.seg[i].d1_start; }
int64_t curve_driver_seg_d2(int i) { return g_traj.seg[i].d2; }
int curve_driver_integral(int64_t t, int64_t *out) {
    return curve_trajectory_integral(&g_traj, t, out) ? 1 : 0;
}
int curve_driver_desired(int64_t t, int64_t *out) {
    return curve_trajectory_desired(&g_traj, t, out) ? 1 : 0;
}

/* ── PulseGuide ── */
void curve_driver_guide_reset(void) { g_guide = (curve_guide_t){0}; }
int curve_driver_guide_start(int64_t d1, int64_t now, int64_t duration) {
    return curve_guide_start(&g_guide, d1, now, duration) ? 1 : 0;
}
int curve_driver_guide_consolidate(int64_t now) {
    return curve_guide_consolidate(&g_guide, now) ? 1 : 0;
}
int curve_driver_guide_displacement(int64_t now, int64_t *out) {
    return curve_guide_displacement(&g_guide, now, out) ? 1 : 0;
}
