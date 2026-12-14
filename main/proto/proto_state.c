/* Proto — proto_state.c — STATE: a coherent 18-field snapshot (MOUNT v4, ASTRO01_AUDIT.md I.7).
 *
 * Every field is read through the single motors-level snapshot accessor
 * (`motors_state_snapshot`), so the executed positions, component indicators, lifecycle and
 * reference velocities are captured in one coherent pass under the existing locks; the
 * snapshot is serialized after the locks are released.  No astronomical coordinates,
 * canonical steps, MRES or instantaneous measured velocity are exposed (D32).
 */
#include "proto_internal.h"

void proto_handle_state(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_STATE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    motors_state_snapshot_t snap;
    if (!motors_state_snapshot(&snap)) {
        /* The continuous components could not be captured coherently; never substitute
         * zero-valued fields. */
        proto_send_result(PROTO_CMD_STATE, id, PROTO_RESULT_INTERNAL);
        return;
    }

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_STATE,
                            (unsigned long) id, PROTO_RESULT_OK);

    proto_csv_put_enum(&w, proto_state_wire(snap.status));
    proto_csv_put_f32(&w, motors_steps_to_deg(snap.ra_steps), 6);
    proto_csv_put_f32(&w, motors_steps_to_deg(snap.dec_steps), 6);
    proto_csv_put_bool(&w, snap.tracking_maintained);
    proto_csv_put_bool(&w, snap.move_axis_ra_active);
    proto_csv_put_bool(&w, snap.move_axis_dec_active);
    proto_csv_put_bool(&w, snap.pulse_guide_ra_active);
    proto_csv_put_bool(&w, snap.pulse_guide_dec_active);
    proto_csv_put_bool(&w, snap.at_home);
    proto_csv_put_bool(&w, snap.position_uncertain);
    proto_csv_put_bool(&w, snap.power);
    proto_csv_put_u32(&w, snap.operation_id);
    proto_csv_put_bool(&w, snap.positioning_completed);
    /* termination_reason enum matches the wire values (I.4). */
    proto_csv_put_enum(&w, (int) snap.termination_reason);
    proto_csv_put_u32(&w, proto_config_rev());
    proto_csv_put_u32(&w, proto_boot_id());
    proto_csv_put_f32(&w, snap.ra_velocity_dps, 9);
    proto_csv_put_f32(&w, snap.dec_velocity_dps, 9);
    /* MA10 Fine/High reporting (v6): the selected startup policy (0 Fine / 1 High), the active
     * configuration (0 Fine / 1 High / 2 none), the limited target velocity (saturated base+manual)
     * and the instantaneous executed velocity (the generator's current transition velocity). */
    proto_csv_put_enum(&w, snap.selected_policy);
    proto_csv_put_enum(&w, snap.active_config);
    proto_csv_put_f32(&w, snap.ra_limited_dps, 9);
    proto_csv_put_f32(&w, snap.dec_limited_dps, 9);
    proto_csv_put_f32(&w, snap.ra_exec_dps, 9);
    proto_csv_put_f32(&w, snap.dec_exec_dps, 9);

    proto_send_writer(&w);
}
