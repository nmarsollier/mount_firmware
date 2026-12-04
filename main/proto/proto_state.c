/* Proto — proto_state.c — STATE: a coherent snapshot of the whole mount.
 *
 * Everything is read from the motors/mount layer in a single pass so the
 * snapshot is internally consistent; fields that cannot be computed are
 * reported as invalid rather than as plausible-looking zeros.  The internal
 * enum values already match the wire enum values (§6); the wire catalog is
 * nevertheless fixed and must not move if an internal enum changes.
 */
#include "proto_internal.h"

#include <math.h>

#include "esp_timer.h"
#include "mount_profile.h"

void proto_handle_state(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_STATE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MotorsState s = motors_current_state();
    float ra_axis = motors_steps_to_deg(s.ra_steps);
    float dec_axis = motors_steps_to_deg(s.dec_steps);

    AxisCoordinates axis = { .ra_axis_deg = ra_axis, .dec_axis_deg = dec_axis };
    EquatorialCoordinates eq = axis_to_equatorial(axis);

    /* pier_side is the instantaneous physical side (sign of dec_axis); the fork
     * has no pier side and reports "unknown" (2). */
    int pier = (mount_profile.geometry == GEOMETRY_FORK)
               ? 2 : ((dec_axis >= 0.0f) ? 0 : 1);
    bool at_home = (s.status == MOTORS_STATUS_READY)
                && fabsf(ra_axis) < 1.0f
                && fabsf(dec_axis) < 1.0f;

    /* RA and LST are normalised to [0,24); a value stored as 24.0 is emitted as
     * 0.0 so the wire never carries the out-of-range boundary. */
    float ra_hours = eq.ra_hours;
    float lst = mount_get_lst();
    if (ra_hours >= 24.0f) ra_hours = 0.0f;
    if (lst >= 24.0f) lst = 0.0f;

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_STATE,
                            (unsigned long) id, PROTO_RESULT_OK);

    proto_csv_put_enum(&w, proto_state_wire(s.status));
    proto_csv_put_enum(&w, proto_tracking_wire(s.tracking));
    proto_csv_put_u32(&w, proto_boot_id());
    proto_csv_put_i64(&w, s.ra_steps);
    proto_csv_put_i64(&w, s.dec_steps);
    proto_csv_put_f32(&w, ra_axis, 6);
    proto_csv_put_f32(&w, dec_axis, 6);
    proto_csv_put_f32(&w, ra_hours, 6);
    proto_csv_put_f32(&w, eq.dec_deg, 6);
    proto_csv_put_f32(&w, lst, 6);
    proto_csv_put_enum(&w, pier);
    proto_csv_put_f32(&w, s.ra_speed, 6);
    proto_csv_put_f32(&w, s.dec_speed, 6);
    proto_csv_put_u32(&w, (uint32_t) motors_microsteps_active());
    proto_csv_put_bool(&w, s.guiding);
    proto_csv_put_bool(&w, s.guide_truncated);
    proto_csv_put_bool(&w, at_home);
    proto_csv_put_bool(&w, s.status == MOTORS_STATUS_PARKED);
    proto_csv_put_bool(&w, s.position_uncertain);
    proto_csv_put_bool(&w, motors_has_power());
    proto_csv_put_bool(&w, mount_time_is_valid());
    proto_csv_put_f32(&w, s.limits.ra_min, 4);
    proto_csv_put_f32(&w, s.limits.ra_max, 4);
    proto_csv_put_f32(&w, s.limits.dec_min, 4);
    proto_csv_put_f32(&w, s.limits.dec_max, 4);
    proto_csv_put_u32(&w, proto_config_rev());
    proto_csv_put_u64(&w, (uint64_t) (esp_timer_get_time() / 1000));

    proto_send_writer(&w);
}
