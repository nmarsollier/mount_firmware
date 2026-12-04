/* Proto — proto_capabilities.c — CAPABILITIES: static identity and scale.
 *
 * The handshake already carries the identity (device_type, device_id, name,
 * firmware_version, boot_id); CAPABILITIES adds the mount-specific mechanical
 * scale, speed tables and limits, all read from `mount_profile` so the client
 * derives every expectation without a second source of constants.
 */
#include "proto_internal.h"

#include "axis_units.h"
#include "mount_profile.h"

/* Capability flags, LSB first: guide, home, park, unpark, move_axis, slew,
 * tracking, sync (deferred), meridian_flip. */
static int proto_capability_flags(void) {
    int flags = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3)
              | (1 << 4) | (1 << 5) | (1 << 6) | (0 << 7)
              | ((mount_profile.geometry == GEOMETRY_GERMAN) ? (1 << 8) : 0);
    return flags;
}

void proto_handle_capabilities(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_CAPABILITIES, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CAPABILITIES,
                            (unsigned long) id, PROTO_RESULT_OK);

    proto_csv_put_text(&w, mount_profile.name, PROTO_TEXT_MAX_NAME);
    proto_csv_put_enum(&w, proto_geometry_wire(mount_profile.geometry));
    proto_csv_put_f32(&w, mount_profile.gear_ratio, 4);
    proto_csv_put_f32(&w, mount_profile.full_step_deg, 4);
    proto_csv_put_u32(&w, (uint32_t) AXIS_CANONICAL_MICROSTEPS);

    for (int rate = 1; rate <= 4; rate++) {
        proto_csv_put_f32(&w, motors_get_slewing_speed(rate), 6);
    }
    for (int rate = 1; rate <= MOTORS_MOVE_AXIS_SPEED_COUNT; rate++) {
        proto_csv_put_f32(&w, motors_get_move_axis_speed(rate), 6);
    }
    proto_csv_put_f32(&w, MOTORS_MOVE_AXIS_MAX_DPS, 6);

    proto_csv_put_f32(&w, mount_profile.slew.accel_dps2, 4);
    proto_csv_put_f32(&w, mount_profile.slew.decel_dps2, 4);
    proto_csv_put_f32(&w, mount_profile.slew.gentle_distance_deg, 4);

    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].hard_min_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].hard_max_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].hard_min_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].hard_max_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].default_min_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].default_max_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].default_min_deg, 4);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].default_max_deg, 4);

    proto_csv_put_enum(&w, proto_capability_flags());

    proto_send_writer(&w);
}
