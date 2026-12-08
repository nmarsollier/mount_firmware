/* Proto — proto_action.c — SLEW_TO, SLEW_AND_TRACK, PULSE_GUIDE, STOP, SET_HOME,
 * PARK, UNPARK and RESET (MOUNT v3, ASTRO01_AUDIT.md I.2).
 *
 * Every cached write command shares the bounded idempotency ring: a retried
 * (id, cmd, args) replays the recorded complete response instead of re-executing, and a
 * reused id with a different command or argument tuple is rejected.  Handlers stay thin:
 * parse + validate wire arguments, admit through the cache, invoke the production motors
 * operation, map the result and serialize the complete response.
 */
#include "proto_internal.h"

#include <stdio.h>

#include "esp_system.h"
#include "esp_timer.h"

/* ── idempotency helpers ─────────────────────────────────────────── */

/* Returns true when the caller should execute; on replay/collision it emits the
 * recorded complete response (or INVALID_REQUEST) and returns false. */
bool proto_action_admit(uint32_t cmd, uint32_t id,
                        const double *args, uint8_t nargs) {
    const char *recorded = NULL;
    proto_idem_result_t r = proto_action_lookup(id, (uint8_t) cmd, args, nargs, &recorded);
    if (r == PROTO_IDEM_REPLAY) {
        proto_send_line(recorded);
        return false;
    }
    if (r == PROTO_IDEM_COLLISION) {
        proto_send_result(cmd, id, PROTO_RESULT_INVALID_REQUEST);
        return false;
    }
    return true;
}

/* Record the complete response line and emit it. */
void proto_action_finish(uint32_t cmd, uint32_t id,
                         const double *args, uint8_t nargs,
                         const char *response_line) {
    (void) cmd;
    proto_action_record(id, (uint8_t) cmd, args, nargs, response_line);
    proto_send_line(response_line);
}

/* Serialize a result-only success/failure line into `buf` and finish the cached write. */
void proto_action_finish_result(uint32_t cmd, uint32_t id,
                                const double *args, uint8_t nargs,
                                MotorResultCode rc) {
    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", cmd, (unsigned long) id,
                            proto_motor_result_code(rc));
    proto_action_finish(cmd, id, args, nargs, buf);
}

/* Delayed reboot: the handler returns and the response is flushed before this
 * fires ~200 ms later. */
static void proto_reset_restart(void *arg) {
    (void) arg;
    esp_restart();
}

static uint8_t proto_reset_now(void) {
    esp_timer_handle_t timer = NULL;
    esp_timer_create_args_t args = {
        .callback = proto_reset_restart,
        .name = "proto_reset",
    };
    if (esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_once(timer, 200 * 1000);
        return PROTO_RESULT_OK;
    }
    return PROTO_RESULT_INTERNAL;
}

/* ── SLEW_TO ─────────────────────────────────────────────────────── */

void proto_handle_slew_to(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_SLEW_TO, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    float ra = 0.0f, dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_SLEW_TO, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[2] = { (double) ra, (double) dec };
    if (!proto_action_admit(PROTO_CMD_SLEW_TO, id, args, 2)) {
        return;
    }
    MotorResultCode rc = motors_slew_to(ra, dec, id);
    proto_action_finish_result(PROTO_CMD_SLEW_TO, id, args, 2, rc);
}

/* ── SLEW_AND_TRACK ───────────────────────────────────────────────── */

void proto_handle_slew_and_track(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 7) {
        proto_send_result(PROTO_CMD_SLEW_AND_TRACK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    float ra = 0.0f, dec = 0.0f, tra = 0.0f, tdec = 0.0f, max_exp = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)
        || !proto_csv_field_f32(&fields[4], &tra)
        || !proto_csv_field_f32(&fields[5], &tdec)
        || !proto_csv_field_f32(&fields[6], &max_exp)) {
        proto_send_result(PROTO_CMD_SLEW_AND_TRACK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[5] = { (double) ra, (double) dec, (double) tra, (double) tdec,
                       (double) max_exp };
    if (!proto_action_admit(PROTO_CMD_SLEW_AND_TRACK, id, args, 5)) {
        return;
    }
    MotorResultCode rc = motors_slew_and_track(ra, dec, tra, tdec, max_exp, id);
    proto_action_finish_result(PROTO_CMD_SLEW_AND_TRACK, id, args, 5, rc);
}

/* ── PULSE_GUIDE ─────────────────────────────────────────────────── */

void proto_handle_pulse_guide(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 5) {
        proto_send_result(PROTO_CMD_PULSE_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    uint32_t axis = 0, duration_ms = 0;
    float velocity = 0.0f;
    if (!proto_csv_field_u32(&fields[2], &axis)
        || !proto_csv_field_f32(&fields[3], &velocity)
        || !proto_csv_field_u32(&fields[4], &duration_ms)) {
        proto_send_result(PROTO_CMD_PULSE_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (axis > 1) {
        proto_send_result(PROTO_CMD_PULSE_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (duration_ms < 1 || duration_ms > 30000) {
        proto_send_result(PROTO_CMD_PULSE_GUIDE, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }
    double args[3] = { (double) axis, (double) velocity, (double) duration_ms };
    if (!proto_action_admit(PROTO_CMD_PULSE_GUIDE, id, args, 3)) {
        return;
    }
    MotorResultCode rc = motors_pulse_guide_start((int) axis, velocity, duration_ms);
    proto_action_finish_result(PROTO_CMD_PULSE_GUIDE, id, args, 3, rc);
}

/* ── STOP ────────────────────────────────────────────────────────── */

void proto_handle_stop(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_STOP, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_STOP, id, NULL, 0)) {
        return;
    }
    MotorResultCode rc = motors_stop();
    proto_action_finish_result(PROTO_CMD_STOP, id, NULL, 0, rc);
}

/* ── SET_HOME ────────────────────────────────────────────────────── */

void proto_handle_set_home(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_SET_HOME, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_SET_HOME, id, NULL, 0)) {
        return;
    }
    MotorResultCode rc = motors_set_current_as_home();
    proto_action_finish_result(PROTO_CMD_SET_HOME, id, NULL, 0, rc);
}

/* ── PARK / UNPARK ───────────────────────────────────────────────── */

void proto_handle_park(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_PARK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_PARK, id, NULL, 0)) {
        return;
    }
    MotorResultCode rc = motors_park();
    proto_action_finish_result(PROTO_CMD_PARK, id, NULL, 0, rc);
}

void proto_handle_unpark(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_UNPARK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_UNPARK, id, NULL, 0)) {
        return;
    }
    MotorResultCode rc = motors_unpark();
    proto_action_finish_result(PROTO_CMD_UNPARK, id, NULL, 0, rc);
}

/* ── RESET ───────────────────────────────────────────────────────── */

void proto_handle_reset(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_RESET, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!proto_action_admit(PROTO_CMD_RESET, id, NULL, 0)) {
        return;
    }
    uint8_t result = proto_reset_now();
    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_RESET, (unsigned long) id, result);
    proto_action_finish(PROTO_CMD_RESET, id, NULL, 0, buf);
}
