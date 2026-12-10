/* Proto — proto_capabilities.c — CAPS: the 16-field mechanical capability contract
 * (MOUNT v5, ASTRO01_AUDIT.md I.6 / D31).
 *
 * The handshake carries identity; CAPS adds the mechanical scale the client must not
 * duplicate: geometry, RA reference offset, physical and default limits, the velocity /
 * acceleration ceilings, and the static effective manual capability.  Gear reduction,
 * full-step angle, canonical resolution, MRES, chopper and pulse budget are internal and
 * deliberately absent.
 */
#include "proto_internal.h"

#include <math.h>

#include "profiles.h"

/* The static effective manual capability is a mechanical value produced by the motors
 * layer; the protocol represents it on the wire without exceeding it.  The CSV writer's
 * "%.9f" rounds to nearest, so truncate to the 9-decimal granularity first (the wire's own
 * representation) — a bounded, numerically justified conservative step, not a safety
 * margin.  A capability too small to represent positively with nine decimals is reported
 * as unavailable (0). */
double proto_manual_dps_wire(float v) {
    if (!(v > 0.0f) || !isfinite(v)) {
        return 0.0;
    }
    return floor((double) v * 1e9) / 1e9;
}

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
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].hard_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].hard_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].hard_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].hard_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].default_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_RA].default_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].default_min_deg, 6);
    proto_csv_put_f32(&w, mount_profile.axes[AXIS_DEC].default_max_deg, 6);
    proto_csv_put_f32(&w, mount_profile.max_slew_dps, 9);
    proto_csv_put_f32(&w, mount_profile.max_continuous_dps, 9);
    proto_csv_put_f32(&w, mount_profile.slew.accel_dps2, 6);
    proto_csv_put_f32(&w, mount_profile.slew.decel_dps2, 6);
    /* Static effective manual (MoveAxis) capability (deg/s): the firmware-owned derived
     * manual-only ceiling (E522 + E488 + pulse budget), not the raw profile parameter,
     * represented conservatively on the wire. */
    proto_csv_put_f64(&w, proto_manual_dps_wire(motors_effective_manual_dps()), 9);

    proto_send_writer(&w);
}
