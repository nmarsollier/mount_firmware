/* Host — driver for the REF02.2B step-generator pure logic.
 *
 * Compiles motors_curve.c + motors_step_generator.c standalone and exposes a
 * flat C ABI for ctypes.  Pulse emission is a mock that records pulses (always
 * "electrically safe"); the falling edge is simulated by the test.
 */
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include "motors_internal.h"

static gen_axis_t g_ax;
static curve_trajectory_t g_traj;
static int g_pulse_count;
static int g_last_dir;
static int64_t g_max_pending_q = INT64_MAX;

static bool mock_emit(int axis, int dir, void *ctx) {
    (void) axis;
    (void) ctx;
    g_pulse_count++;
    g_last_dir = dir;
    return true;   /* host test: no electrical minimums to enforce */
}

void gen_driver_set_max_pending(int64_t q) { g_max_pending_q = q; }

int gen_driver_init(void) {
    g_max_pending_q = INT64_MAX;
    gen_axis_init(&g_ax);
    return 1;
}

int gen_driver_load_trajectory(int64_t distance, double v_max, double a,
                               double h, uint32_t quantum) {
    g_pulse_count = 0;
    g_last_dir = 0;
    if (!curve_plan_finite(distance, v_max, a, a, h, &g_traj)) {
        return 0;
    }
    if (g_traj.count == 0) {
        gen_axis_stop(&g_ax);
        return 1;
    }
    return gen_axis_load_trajectory(&g_ax, &g_traj, quantum) ? 1 : 0;
}

int gen_driver_load_velocity(double velocity, double h, uint32_t quantum) {
    g_pulse_count = 0;
    g_last_dir = 0;
    return gen_axis_load_velocity(&g_ax, velocity, h, quantum) ? 1 : 0;
}

int gen_driver_guide(int64_t d1, int64_t duration) {
    return gen_axis_guide(&g_ax, d1, duration) ? 1 : 0;
}

/* Plan a velocity transition and load it as a hot replacement.  Returns the segment count
 * (-1 on a planning/load failure, 0 for an empty curve). */
int gen_driver_load_transition(int64_t v0_d1, int64_t v1_d1, int64_t d2_mag, uint32_t quantum) {
    g_pulse_count = 0;
    g_last_dir = 0;
    if (!curve_plan_velocity_transition(v0_d1, v1_d1, d2_mag, &g_traj)) {
        return -1;
    }
    if (g_traj.count == 0) {
        gen_axis_stop(&g_ax);
        return 0;
    }
    return gen_axis_load_transition(&g_ax, &g_traj, v1_d1, quantum) ? (int) g_traj.count : -1;
}

void gen_driver_set_limits(int64_t min, int64_t max) {
    gen_axis_set_limits(&g_ax, min, max);
}

int gen_driver_step(int64_t elapsed) {
    return gen_axis_step(&g_ax, 0, elapsed, g_max_pending_q, mock_emit, NULL) ? 1 : 0;
}

void gen_driver_falling(void) { gen_axis_falling(&g_ax); }
void gen_driver_stop(void) { gen_axis_stop(&g_ax); }

int64_t gen_driver_executed(void) { return g_ax.executed; }
int64_t gen_driver_n_total(void) { return g_traj.n_total; }
int64_t gen_driver_d1(void) { return g_ax.d1; }
int gen_driver_pulse_count(void) { return g_pulse_count; }
int gen_driver_last_dir(void) { return g_last_dir; }
int gen_driver_dir(void) { return g_ax.dir; }
int gen_driver_pulse_high(void) { return g_ax.pulse_high ? 1 : 0; }
int gen_driver_running(void) { return g_ax.running ? 1 : 0; }
int gen_driver_finish(void) { return (int) g_ax.finish; }
int64_t gen_driver_pending(void) { return g_ax.pending_q; }
