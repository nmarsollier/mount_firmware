#pragma once

#include "mount.h"

#include <stdbool.h>
#include <stdint.h>

#include "motors/motors.h"

/* Active site settings (latitude, longitude, elevation). */
extern MountSettings mount_internal_state;

/* True once a valid system time has been set — gates GOTO. */
extern bool mount_time_valid;

/* Build a successful command result. */
MountResult mount_result_ok(void);

/* Build a failed command result carrying a client-facing message. */
MountResult mount_result_error(const char *message);

/* Load site settings from NVS, falling back to defaults. */
void mount_settings_load(MountSettings *out_settings);

/* Persist site settings to NVS. */
void mount_settings_save(const MountSettings *settings);

/* Translate a motor result code into a client-facing mount result. */
MountResult motors_result_code_error_result(MotorResultCode rc);

/* Fractional unix instant (sub-second precision) for coherent snapshots. */
double mount_unix_now(void);

/*
 * Check whether the mount is in the unrecoverable ERROR state (motor fault).
 * All mount command functions gate on this
 * before delegating to motors.
 */
static inline bool mount_is_error(void) {
    return motors_status_is_error(motors_current_state().status);
}

/* Failed result for the unrecoverable ERROR state. */
static inline MountResult mount_result_error_state(void) {
    return mount_result_error("Mount in error state — reboot required");
}
