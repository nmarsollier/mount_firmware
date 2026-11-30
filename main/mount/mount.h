#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "motors/motors.h"

#include "geometry/mount_geometry.h"

typedef struct {
    float lat;
    float lon;
    int elevation;
} MountSettings;

/* MountResult lives here because mount is the API boundary. */
typedef struct {
    bool ok;
    const char *message;
} MountResult;

/* Astronomical guide directions as reported by clients. The mount layer maps
 * each one to a signed correction on the physical axes. */
typedef enum {
    GUIDE_DIRECTION_NORTH = 0,
    GUIDE_DIRECTION_SOUTH = 1,
    GUIDE_DIRECTION_EAST = 2,
    GUIDE_DIRECTION_WEST = 3,
} GuideDirection;

/* Coordinate types (EquatorialCoordinates, AxisCoordinates,
 * PierSideRequirement) live in geometry/mount_geometry.h. */

/* Formatted astronomical coordinate types. */
typedef struct {
    int hours;
    int minutes;
    float seconds;
} RaHMS;

typedef struct {
    int sign; /* +1 or -1 */
    int degrees;
    int minutes;
    float seconds;
} DecDMS;

typedef struct {
    MotorsStatus status;
    TrackingMode tracking;
    RaHMS ra;
    DecDMS dec;
    float lst_hours;    /* Local sidereal time (hours) */
    int pier_side;      /* 0 = pierEast (normal), 1 = pierWest (flipped) */
    MountSettings settings;
} VisibleStatusData;

/* Conversion functions between equatorial and physical axis coordinates. */
bool equatorial_to_axis(EquatorialCoordinates eq, AxisCoordinates current,
                        double unix_seconds, PierSideRequirement required,
                        float speed_dps, AxisCoordinates *out);

EquatorialCoordinates axis_to_equatorial(AxisCoordinates axis);

/* Convert decimal RA hours to HMS and DEC degrees to DMS. */
RaHMS ra_hours_to_hms(float ra_hours);

DecDMS dec_deg_to_dms(float dec_deg);

/* Public API */

/*
 * Load the persisted site configuration so go-to, tracking and park/unpark can
 * be served. Performs no physical motion.
 */
void mount_init(void);

/*
 * Produce the status view the protocol and UI consume: motion state, tracking
 * mode, RA/DEC, LST, pier side and the active site settings.
 */
VisibleStatusData mount_get_visible_status(void);

/*
 * Select how the mount compensates for the sky's apparent motion (sidereal,
 * lunar, solar, manual or none). `tracking` is the desired mode; the result
 * reports acceptance.
 */
MountResult mount_set_tracking(TrackingMode tracking);

/*
 * Start an asynchronous go-to to the requested equatorial coordinates.
 *  - `ra` (hours), `dec` (degrees): target position.
 *  - `speed_rate`: requested speed profile (higher = faster).
 *  - `required`: AUTO applies the asymmetric meridian policy; EAST/WEST force
 *    that pier side and reject the target when it is unreachable from there.
 * The result reports acceptance or the rejection reason.
 */
MountResult mount_slew_to_coordinates(float ra, float dec, int speed_rate,
                                     PierSideRequirement required);

/*
 * Predict, without moving, which pier side (0 = east, 1 = west) a go-to to the
 * given equatorial position would select right now. Uses the same selection as
 * mount_slew_to_coordinates, so the prediction matches a real go-to. On success
 * *side is set; on failure the result carries the reason.
 */
MountResult mount_destination_side_of_pier(float ra, float dec, int *side);

/*
 * Stop any ongoing motion immediately and return the mount to READY.
 */
MountResult mount_stop(void);

/*
 * Move the mount to its defined parking position and mark it PARKED. May be
 * asynchronous; the result reports acceptance.
 */
MountResult mount_park(void);

/*
 * Take the mount out of the parked state so pointing, tracking and sync are
 * accepted again.
 */
MountResult mount_unpark(void);

/*
 * Apply and persist user-provided site settings (latitude, longitude,
 * elevation).
 */
MountResult mount_settings_update(MountSettings settings);

/* Set the system clock from an ISO-8601 UTC timestamp. */
MountResult mount_set_system_time(const char *iso_time);

/* Validate an ISO-8601 UTC timestamp without applying it. */
bool mount_time_string_is_valid(const char *iso_time);

/* True once a valid system time has been set — gates GOTO. */
bool mount_time_is_valid(void);

/* Drive the mount to its home position (the reference origin). */
MountResult mount_home(void);

/*
 * Request a small relative move on a single physical axis.
 *  - `degrees`: delta to move (positive or negative).
 *  - `speed_rate`: requested speed profile (limits are still enforced).
 * Returns acceptance information.
 */
MountResult mount_move_axis_ra(float degrees, int speed_rate);

MountResult mount_move_axis_dec(float degrees, int speed_rate);

/*
 * Drive one or both axes continuously at the given rates in deg/s until a
 * subsequent call with both rates zero (or STOP / PARK) halts motion.
 * Positive = forward, negative = reverse. Backs MoveAxis and manual centering.
 */
MountResult mount_set_move_axis_speed(float ra_speed, float dec_speed);

/* Move a single axis (0 = RA, 1 = DEC) at `rate` deg/s, preserving the
 * other axis's current rate. */
MountResult mount_set_move_axis_rate(int axis, float rate);

/* Compute the current Local Sidereal Time for the configured site. */
float mount_get_lst(void);

/*
 * Execute a guide pulse toward one astronomical direction for the given
 * duration. Only accepted while READY or TRACKING, and it coexists with
 * tracking. The pulse uses the stored per-axis guide rate.
 */
MountResult mount_pulse_guide(GuideDirection direction, uint32_t duration_ms);

/*
 * Guide rate contract (degrees/second).
 *
 * Rates are positive angles in deg/s; the default is half sidereal. The
 * accepted range is 0 .. MOUNT_MAX_GUIDE_RATE_DPS. Zero is a valid, explicit
 * per-axis "guiding disabled" value: a PulseGuide toward a disabled axis is
 * rejected while the other axis keeps working.
 */
#define MOUNT_MAX_GUIDE_RATE_DPS 1.0f

/* True if `rate_dps` is a valid guide rate (finite, 0 .. 1 deg/s). */
bool mount_guide_rate_is_valid(float rate_dps);

/*
 * Store or retrieve the guide rate per axis, in degrees/second. RA and DEC are
 * independent properties.
 *
 * The setters return false and leave the stored rate unchanged when `rate_dps`
 * is not a valid guide rate (negative, above the maximum, or non-finite); they
 * never coerce an invalid value into a default.
 */
bool mount_set_guide_rate_ra(float rate_dps);
bool mount_set_guide_rate_dec(float rate_dps);
float mount_get_guide_rate_ra(void);
float mount_get_guide_rate_dec(void);

/*
 * Redefine an axis limit or the home reference from the current physical
 * position.
 * action: "set_home" | "set_ra_left" | "set_ra_right" |
 *         "set_dec_left" | "set_dec_right" | "clear_limits"
 *
 * "set_home" redefines the safety reference origin; it must only be invoked on
 * an operator's explicit request, never as automatic recovery.
 */
MountResult mount_limits_set(const char *action);
