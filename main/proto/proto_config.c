/* Proto — proto_config.c — CONFIG_GET and CONFIG_LIMITS (MOUNT v4, ASTRO01_AUDIT.md I.8).
 *
 * CONFIG_GET reports the operational limits (the persisted, runtime-overridable mechanical
 * envelope) with the config revision.  CONFIG_LIMITS validates the complete four-limit
 * candidate before applying or persisting anything (atomic rejection), and bumps the
 * config revision only on success.
 */
#include "proto_internal.h"

/* ── CONFIG_GET ──────────────────────────────────────────────────── */

void proto_handle_config_get(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_CONFIG_GET, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MotorsState s = motors_current_state();

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CONFIG_GET,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_u32(&w, proto_config_rev());
    proto_csv_put_f32(&w, s.limits.ra_min, 6);
    proto_csv_put_f32(&w, s.limits.ra_max, 6);
    proto_csv_put_f32(&w, s.limits.dec_min, 6);
    proto_csv_put_f32(&w, s.limits.dec_max, 6);
    proto_send_writer(&w);
}

/* ── CONFIG_LIMITS ───────────────────────────────────────────────── */

void proto_handle_config_limits(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 6) {
        proto_send_result(PROTO_CMD_CONFIG_LIMITS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    float ra_min = 0.0f, ra_max = 0.0f, dec_min = 0.0f, dec_max = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra_min)
        || !proto_csv_field_f32(&fields[3], &ra_max)
        || !proto_csv_field_f32(&fields[4], &dec_min)
        || !proto_csv_field_f32(&fields[5], &dec_max)) {
        proto_send_result(PROTO_CMD_CONFIG_LIMITS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    double args[4] = { (double) ra_min, (double) ra_max,
                       (double) dec_min, (double) dec_max };
    if (!proto_action_admit(PROTO_CMD_CONFIG_LIMITS, id, args, 4)) {
        return;
    }

    MotorResultCode rc = motors_set_limits(ra_min, ra_max, dec_min, dec_max);

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    if (rc == MOTOR_OK) {
        proto_config_rev_bump();
        proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CONFIG_LIMITS,
                                (unsigned long) id, PROTO_RESULT_OK);
        proto_csv_put_u32(&w, proto_config_rev());
    } else {
        proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CONFIG_LIMITS,
                                (unsigned long) id, proto_motor_result_code(rc));
    }
    proto_action_finish(PROTO_CMD_CONFIG_LIMITS, id, args, 4, buf);
}
