/* Mount - mount_slew_to_coordinates.c
 *
 * Go-to: turn a requested equatorial position into physical axis targets and
 * start the move, honoring the meridian/pier-side policy.
 */
#include "mount.h"
#include "mount_internal.h"

#include "motors.h"
#include "mount_profile.h"

/* Start an asynchronous go-to to `ra`/`dec`. Rejected without a valid clock,
 * since LST/HA would be wrong and the mount would point at the wrong sky. */
MountResult mount_slew_to_coordinates(float ra, float dec, int speed_rate,
                                     PierSideRequirement required) {
    if (mount_is_error()) {
        return mount_result_error_state();
    }

    /* GOTO needs a valid clock: without it LST/HA are wrong and the mount
     * would point at the wrong sky position. */
    if (!mount_time_valid) {
        return mount_result_error("Time not synchronized — set the UTC date first");
    }

    /* An explicit meridian flip (side request) does not apply to a fork. */
    if (mount_profile.geometry == GEOMETRY_FORK && required != PIER_SIDE_AUTO) {
        return mount_result_error("Meridian flip not supported on this mount");
    }

    EquatorialCoordinates eq = { .ra_hours = ra, .dec_deg = dec };
    AxisCoordinates current = { .ra_axis_deg = motors_get_ra_deg(),
                                .dec_axis_deg = motors_get_dec_deg() };
    float speed = motors_get_slewing_speed(speed_rate);

    /* One consistent snapshot of site, limits and instant; the geometry derives
     * the arrival instant from it. */
    MotorsState ms = motors_current_state();
    GeometryContext ctx = {
        .lat_deg = mount_internal_state.lat,
        .lon_deg = mount_internal_state.lon,
        .unix_seconds = mount_unix_now(),
        .limits = { ms.limits.ra_min, ms.limits.ra_max,
                    ms.limits.dec_min, ms.limits.dec_max },
    };

    GotoPlan plan;
    if (!geometry_plan_goto(&ctx, eq, current, required, speed, &plan)) {
        return mount_result_error("Target unreachable — no valid axis solution");
    }

    MotorResultCode rc1 = motors_slew_to_angle(plan.target.ra_axis_deg,
                                               plan.target.dec_axis_deg, speed_rate);
    if (rc1 != MOTOR_OK) {
        /* Keep the specific rejection reason (parked, busy, out of range) so a
         * rejected go-to never looks like a success. */
        return motors_result_code_error_result(rc1);
    }

    return mount_result_ok();
}
