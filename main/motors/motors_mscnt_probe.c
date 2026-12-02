/* Motors — motors_mscnt_probe.c
 *
 * TEMPORARY — MSCNT validation probe (see docs/ref02_mscnt_validation.md).
 *
 * Applies a microstep resolution and moves one axis exactly one physical STEP
 * pulse, reusing the production generator and its safety mechanisms (control
 * serialization, admission, electrical rest and verified resolution).  Compiled
 * empty when CONFIG_MSCNT_PROBE is off; removed once the conservation strategy is
 * decided.
 */

#include "motors_internal.h"

#include "esp_log.h"

#ifdef CONFIG_MSCNT_PROBE

/* Both axes mathematically and electrically stopped (no trajectory, no pulse). */
static bool probe_axes_rest(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshots(&ra, &dec);
    return !ra.running && !dec.running && !ra.pulse_high && !dec.pulse_high;
}

/*
 * Common safety prelude: hold the control lock and confirm the mount is idle —
 * not in ERROR, in READY (no tracking/slewing/parking), both axes at rest and no
 * incompatible operation admitted.  The control lock serialises against STOP and
 * every producer, so these checks are stable while the probe runs.  On success the
 * caller holds the lock and must unlock; on failure the lock is NOT held.
 */
static MotorResultCode probe_prepare(void) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    portENTER_CRITICAL(&motors_state_lock);
    MotorsStatus status = motors_state.status;
    portEXIT_CRITICAL(&motors_state_lock);
    if (motors_status_is_error(status) || status != MOTORS_STATUS_READY) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    if (!probe_axes_rest()) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    if (!motors_guide_admit()) {
        motors_control_unlock();
        return MOTOR_ERR_BUSY;
    }
    return MOTOR_OK;
}

/* Apply a microstep resolution through the production path (verified resolution,
 * hardware-fault latching, cache invalidation on failure), guarded by the same
 * idle/admission checks as the experimental STEP. */
bool motors_mscnt_probe_set_mres(uint16_t mres) {
    MotorResultCode rc = probe_prepare();
    if (rc != MOTOR_OK) {
        return false;
    }
    bool ok = motors_microsteps_apply(mres);
    motors_control_unlock();
    return ok;
}

/*
 * Move `axis` exactly one physical STEP pulse (quantum canonical steps) in `dir`
 * (+1 or -1), and confirm the executed position advanced by exactly one quantum.
 */
MotorResultCode motors_mscnt_probe_step(int axis, int dir) {
    if (axis != AXIS_RA && axis != AXIS_DEC) {
        return MOTOR_ERR_INVALID_AXIS;
    }
    if (dir != 1 && dir != -1) {
        return MOTOR_ERR_INVALID_AXIS;
    }

    MotorResultCode rc = probe_prepare();
    if (rc != MOTOR_OK) {
        return rc;
    }

    /* A verified resolution is required before computing the quantum (never a
     * division by an unverified zero). */
    uint16_t microsteps = tmc2209_get_microsteps();
    if (microsteps == 0) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    uint32_t quantum = (uint32_t) AXIS_CANONICAL_MICROSTEPS / (uint32_t) microsteps;
    if (quantum == 0) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    gen_axis_snapshot_t before_snap;
    if (!gen_hw_axis_snapshot(axis, &before_snap)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    const int64_t before = before_snap.executed;

    curve_trajectory_t traj;
    if (!curve_plan_finite((int64_t) dir * (int64_t) quantum,
                           motors_dps_to_steps_per_s(mount_profile.max_slew_dps),
                           motors_dps_to_steps_per_s(mount_profile.slew.accel_dps2),
                           motors_dps_to_steps_per_s(mount_profile.slew.decel_dps2),
                           gen_hw_tick_period(), &traj)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (!gen_hw_load_trajectory(axis, &traj, quantum)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    /* Wait for the trajectory to finish AND the pulse's falling edge (only then
     * does gen_hw_axis_snapshot report rest). */
    if (!motors_wait_generator_rest()) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    gen_axis_snapshot_t after_snap;
    if (!gen_hw_axis_snapshot(axis, &after_snap)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    const int64_t delta = after_snap.executed - before;
    if (delta != (int64_t) dir * (int64_t) quantum) {
        /* Not exactly one pulse (e.g. truncated by a limit): refuse to treat it
         * as a clean experimental step. */
        ESP_LOGW("MOTORS_MSCNT_PROBE", "probe step executed delta %lld, expected %lld",
                 (long long) delta, (long long) dir * (long long) quantum);
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }

    motors_control_unlock();
    return MOTOR_OK;
}

#endif
