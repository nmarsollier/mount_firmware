/* Motors - motors_tools.c
 *
 * Canonical enum/string helpers and the state predicates derived from the mount
 * status and tracking mode.
 */
#include "motors.h"
#include "motors_internal.h"
#include <string.h>

/*
 * Status string helpers live here so the motors module remains the canonical
 * source for mount state names.
 */
const char *motors_status_to_string(MotorsStatus status) {
    switch (status) {
        case MOTORS_STATUS_READY:
            return "ready";
        case MOTORS_STATUS_SLEWING:
            return "slewing";
        case MOTORS_STATUS_TRACKING:
            return "tracking";
        case MOTORS_STATUS_PARKED:
            return "parked";
        case MOTORS_STATUS_ERROR:
            return "error";
        default:
            return "error";
    }
}

/* True when the status is the fatal ERROR state. */
bool motors_status_is_error(MotorsStatus status) {
    return status == MOTORS_STATUS_ERROR;
}

/* True when the status is PARKED (movement requires unpark first). */
bool motors_status_is_parked(MotorsStatus status) {
    return status == MOTORS_STATUS_PARKED;
}

/*
 * Tracking string helpers live here so the protocol and UI layers use the same
 * canonical values as the motors module.
 */
const char *motors_tracking_to_string(TrackingMode tracking) {
    switch (tracking) {
        case TRACKING_NONE:
            return "none";
        case TRACKING_SIDEREAL:
            return "sidereal";
        case TRACKING_LUNAR:
            return "lunar";
        case TRACKING_SOLAR:
            return "solar";
        default:
            return "none";
    }
}

/* Parse a canonical tracking name; unknown values map to TRACKING_NONE. */
TrackingMode motors_tracking_from_string(const char *value) {
    if (value == NULL) {
        return TRACKING_NONE;
    }

    if (strcmp(value, "none") == 0) {
        return TRACKING_NONE;
    }

    if (strcmp(value, "sidereal") == 0) {
        return TRACKING_SIDEREAL;
    }

    if (strcmp(value, "lunar") == 0) {
        return TRACKING_LUNAR;
    }

    if (strcmp(value, "solar") == 0) {
        return TRACKING_SOLAR;
    }

    return TRACKING_NONE;
}

/* True when `value` is within the RA operational limits. */
bool motors_is_valid_ra(float value) {
    return value >= motors_state.limits.ra_min && value <= motors_state.limits.ra_max;
}

/* True when `value` is within the DEC operational limits. */
bool motors_is_valid_dec(float value) {
    return value >= motors_state.limits.dec_min && value <= motors_state.limits.dec_max;
}
