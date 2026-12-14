/* Proto — proto_capabilities.c — CAPS: the mechanical capability contract (MOUNT v6, MA10 CP4).
 *
 * The handshake carries identity; CAPS adds the mechanical scale and the MA10 Fine/High effective
 * capabilities the client must not duplicate: geometry, RA reference offset, physical and default
 * limits, the finite-slew velocity, the effective Fine/High velocity and angular resolution, and
 * the derived symmetric acceleration.  Gear reduction, full-step angle, canonical resolution, MRES,
 * chopper, pulse budget and the obsolete MA09 Dynamic/manual ceilings are internal and deliberately
 * absent.
 */
#include "proto_internal.h"

#include "profiles.h"

void proto_handle_caps(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_CAPS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CAPS,
                            (unsigned long) id, PROTO_RESULT_OK);

    proto_csv_put_text(&w, mount_profile.name, PROTO_TEXT_MAX_NAME);
    proto_csv_put_enum(&w, proto_geometry_wire(mount_profile.geometry));
    proto_csv_put_f32(&w, mount_profile.ra_reference_offset_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_RA].hard_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_RA].hard_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_DEC].hard_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_DEC].hard_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_RA].default_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_RA].default_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_DEC].default_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.hardware.axes[AXIS_DEC].default_max_deg, 6);
    proto_csv_put_f32(&w, motors_fine_velocity_dps(), 9);
    proto_csv_put_f32(&w, motors_high_velocity_dps(), 9);
    proto_csv_put_f32(&w, motors_fine_resolution_arcsec(), 6);
    proto_csv_put_f32(&w, motors_high_resolution_arcsec(), 6);
    proto_csv_put_f32(&w, motors_continuous_accel_dps2(), 6);

    proto_send_writer(&w);
}
