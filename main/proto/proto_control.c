/* Proto — proto_control.c — TRACKING, MOVE_AXIS and MOVE_AXIS_BOTH.
 *
 * Continuous-motion setters.  A rejected request is never clamped and never
 * memorised to run later; MOVE_AXIS_BOTH is the single atomic both-axis update
 * the gateway relies on.
 */
#include "proto_internal.h"

void proto_handle_tracking(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 3) {
        proto_send_result(PROTO_CMD_TRACKING, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t mode = 0;
    if (!proto_csv_field_u32(&fields[2], &mode) || mode > 3) {
        proto_send_result(PROTO_CMD_TRACKING, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MountResult r = mount_set_tracking(proto_tracking_from_wire(mode));
    if (!r.ok) {
        proto_send_result(PROTO_CMD_TRACKING, id, proto_mount_result_code(r.message));
        return;
    }
    proto_send_result(PROTO_CMD_TRACKING, id, PROTO_RESULT_OK);
}

void proto_handle_move_axis(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t axis = 0;
    float dps = 0.0f;
    if (!proto_csv_field_u32(&fields[2], &axis)) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (axis > 1) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_AXIS);
        return;
    }
    if (!proto_csv_field_f32(&fields[3], &dps)) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (dps > MOTORS_MOVE_AXIS_MAX_DPS || dps < -MOTORS_MOVE_AXIS_MAX_DPS) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }

    MountResult r = mount_set_move_axis_rate((int) axis, dps);
    if (!r.ok) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, proto_mount_result_code(r.message));
        return;
    }
    proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_OK);
}

void proto_handle_move_axis_both(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_BOTH, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    float ra = 0.0f;
    float dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_BOTH, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (ra > MOTORS_MOVE_AXIS_MAX_DPS || ra < -MOTORS_MOVE_AXIS_MAX_DPS
        || dec > MOTORS_MOVE_AXIS_MAX_DPS || dec < -MOTORS_MOVE_AXIS_MAX_DPS) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_BOTH, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }

    MountResult r = mount_set_move_axis_speed(ra, dec);
    if (!r.ok) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_BOTH, id, proto_mount_result_code(r.message));
        return;
    }
    proto_send_result(PROTO_CMD_MOVE_AXIS_BOTH, id, PROTO_RESULT_OK);
}
