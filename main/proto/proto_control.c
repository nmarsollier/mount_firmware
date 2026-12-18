/* Proto — proto_control.c — TRACKING, TRACKING_STOP, MOVE_AXIS and MOVE_AXIS_RENEW
 * (MOUNT v4, ASTRO01_AUDIT.md I.2).
 *
 * Continuous-motion setters.  A rejected request is never clamped and never memorised to
 * run later.  MOVE_AXIS_RENEW is one wire request carrying both per-axis authorization
 * identifiers and returning independent outcomes; its complete response is cached so a
 * replay never extends a deadline again (D24/D30/E486).
 */
#include "proto_internal.h"

/* ── TRACKING ────────────────────────────────────────────────────── */

void proto_handle_tracking(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_TRACKING, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    float ra = 0.0f, dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_TRACKING, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[2] = { (double) ra, (double) dec };
    if (!proto_action_admit(PROTO_CMD_TRACKING, id, args, 2)) {
        return;
    }
    MotorResultCode rc = motors_tracking_start(ra, dec, id);
    proto_action_finish_result(PROTO_CMD_TRACKING, id, args, 2, rc);
}

/* ── TRACKING_STOP ──────────────────────────────────────────────── */

void proto_handle_tracking_stop(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_TRACKING_STOP, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_TRACKING_STOP, id, NULL, 0)) {
        return;
    }
    MotorResultCode rc = motors_tracking_stop();
    proto_action_finish_result(PROTO_CMD_TRACKING_STOP, id, NULL, 0, rc);
}

/* ── MOVE_AXIS ───────────────────────────────────────────────────── */

void proto_handle_move_axis(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    uint32_t axis = 0;
    float velocity = 0.0f;
    if (!proto_csv_field_u32(&fields[2], &axis)
        || !proto_csv_field_f32(&fields[3], &velocity)) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (axis > 1) {
        proto_send_result(PROTO_CMD_MOVE_AXIS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[2] = { (double) axis, (double) velocity };
    if (!proto_action_admit(PROTO_CMD_MOVE_AXIS, id, args, 2)) {
        return;
    }
    /* The wire id is the originating authorization id (D30). */
    MotorResultCode rc = motors_move_axis_authorize((int) axis, velocity, id);
    proto_action_finish_result(PROTO_CMD_MOVE_AXIS, id, args, 2, rc);
}

/* ── MOVE_AXIS_RENEW ────────────────────────────────────────────── */

void proto_handle_move_axis_renew(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_RENEW, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    uint32_t ra_id = 0, dec_id = 0;
    if (!proto_csv_field_u32(&fields[2], &ra_id)
        || !proto_csv_field_u32(&fields[3], &dec_id)) {
        proto_send_result(PROTO_CMD_MOVE_AXIS_RENEW, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[2] = { (double) ra_id, (double) dec_id };
    if (!proto_action_admit(PROTO_CMD_MOVE_AXIS_RENEW, id, args, 2)) {
        return;
    }

    MotorResultCode rc_ra = motors_move_axis_renew(AXIS_RA, ra_id);
    MotorResultCode rc_dec = motors_move_axis_renew(AXIS_DEC, dec_id);
    /* An internal failure is a command-level INTERNAL response, never a per-axis 13
     * (E492).  Only MOTOR_OK and MOTOR_ERR_INVALID_AUTHORIZATION are valid per-axis
     * outcomes; any other non-OK result (e.g. a control-mutex failure) is INTERNAL.  A
     * partial renewal (one axis renewed, the other failed internally) is reported as
     * INTERNAL: the successful axis's deadline has already been extended and is not rolled
     * back. */
    if ((rc_ra != MOTOR_OK && rc_ra != MOTOR_ERR_INVALID_AUTHORIZATION)
        || (rc_dec != MOTOR_OK && rc_dec != MOTOR_ERR_INVALID_AUTHORIZATION)) {
        proto_action_finish_result(PROTO_CMD_MOVE_AXIS_RENEW, id, args, 2,
                                   MOTOR_ERR_HARDWARE_ERROR);
        return;
    }
    /* Per-axis outcome: 0 renewed (or no renewal), 13 invalid (D30/I.9).  The command-level
     * result is 0 for a structurally valid processed renewal. */
    uint32_t ra_out = (rc_ra == MOTOR_ERR_INVALID_AUTHORIZATION) ? 13u : 0u;
    uint32_t dec_out = (rc_dec == MOTOR_ERR_INVALID_AUTHORIZATION) ? 13u : 0u;

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_MOVE_AXIS_RENEW,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_u32(&w, ra_out);
    proto_csv_put_u32(&w, dec_out);
    proto_action_finish(PROTO_CMD_MOVE_AXIS_RENEW, id, args, 2, buf);
}

/* ── SELECT_CONFIG (startup policy) ───────────────────────────────── */

void proto_handle_select_config(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 3) {
        proto_send_result(PROTO_CMD_SELECT_CONFIG, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    uint32_t policy = 0;
    if (!proto_csv_field_u32(&fields[2], &policy)) {
        proto_send_result(PROTO_CMD_SELECT_CONFIG, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (policy > 1) {
        proto_send_result(PROTO_CMD_SELECT_CONFIG, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[1] = { (double) policy };
    if (!proto_action_admit(PROTO_CMD_SELECT_CONFIG, id, args, 1)) {
        return;
    }
    /* The startup policy is a preference: a change never directly reconfigures an active session,
     * it only affects the next session started from REST (a selector change does not promote or
     * restore). */
    motors_set_startup_policy((int) policy);
    proto_action_finish_result(PROTO_CMD_SELECT_CONFIG, id, args, 1, MOTOR_OK);
}
