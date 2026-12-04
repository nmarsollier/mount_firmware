/* Proto — proto_action.c — STOP, GOTO, GUIDE, HOME, PARK, UNPARK, SYNC, RESET,
 * MOVE and LIMITS.
 *
 * All ten action commands share the bounded idempotency ring: a retried
 * (id, cmd, args) replays the original result instead of re-executing, and a
 * reused id with a different command or arguments is rejected.  SYNC is
 * deferred (always rejected) and RESET reboots, but both still record so a
 * retry does not double-reject or double-reboot.
 */
#include "proto_internal.h"

#include "esp_system.h"
#include "esp_timer.h"

/* ── idempotency helpers ─────────────────────────────────────────── */

/* Returns true when the caller should execute; on replay/collision it emits the
 * response and returns false. */
static bool proto_action_admit(uint32_t cmd, uint32_t id,
                               const double *args, uint8_t nargs) {
    uint8_t recorded = 0;
    proto_idem_result_t r = proto_action_lookup(id, (uint8_t) cmd, args, nargs,
                                                &recorded);
    if (r == PROTO_IDEM_REPLAY) {
        proto_send_result(cmd, id, recorded);
        return false;
    }
    if (r == PROTO_IDEM_COLLISION) {
        proto_send_result(cmd, id, PROTO_RESULT_INVALID_REQUEST);
        return false;
    }
    return true;
}

static void proto_action_finish(uint32_t cmd, uint32_t id,
                                const double *args, uint8_t nargs,
                                uint8_t result) {
    proto_action_record(id, (uint8_t) cmd, args, nargs, result);
    proto_send_result(cmd, id, result);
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
    return PROTO_RESULT_ERROR_STATE;
}

/* ── STOP ────────────────────────────────────────────────────────── */

void proto_handle_stop(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 3) {
        proto_send_result(PROTO_CMD_STOP, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t scope = 0;
    if (!proto_csv_field_u32(&fields[2], &scope) || scope > 1) {
        proto_send_result(PROTO_CMD_STOP, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    double args[4] = { (double) scope };
    if (!proto_action_admit(PROTO_CMD_STOP, id, args, 1)) {
        return;
    }

    MountResult r = (scope == 1)
        ? mount_set_move_axis_speed(0.0f, 0.0f) /* manual: restore tracking */
        : mount_stop();                         /* all: stop everything */
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_STOP, id, args, 1, result);
}

/* ── GOTO ────────────────────────────────────────────────────────── */

void proto_handle_goto(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 6) {
        proto_send_result(PROTO_CMD_GOTO, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    float ra = 0.0f;
    float dec = 0.0f;
    uint32_t speed = 0;
    uint32_t side = 0;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)
        || !proto_csv_field_u32(&fields[4], &speed)
        || !proto_csv_field_u32(&fields[5], &side)) {
        proto_send_result(PROTO_CMD_GOTO, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (ra < 0.0f || ra >= 24.0f || dec < -90.0f || dec > 90.0f
        || speed < 1 || speed > 4) {
        proto_send_result(PROTO_CMD_GOTO, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }
    if (side > 2) {
        proto_send_result(PROTO_CMD_GOTO, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    double args[4] = { (double) ra, (double) dec, (double) speed, (double) side };
    if (!proto_action_admit(PROTO_CMD_GOTO, id, args, 4)) {
        return;
    }

    PierSideRequirement required;
    switch (side) {
    case 1:  required = PIER_SIDE_EAST; break;
    case 2:  required = PIER_SIDE_WEST; break;
    default: required = PIER_SIDE_AUTO; break;
    }

    MountResult r = mount_slew_to_coordinates(ra, dec, (int) speed, required);
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_GOTO, id, args, 4, result);
}

/* ── GUIDE ───────────────────────────────────────────────────────── */

void proto_handle_guide(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t direction = 0;
    uint32_t duration_ms = 0;
    if (!proto_csv_field_u32(&fields[2], &direction)
        || !proto_csv_field_u32(&fields[3], &duration_ms)) {
        proto_send_result(PROTO_CMD_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (direction > 3) {
        proto_send_result(PROTO_CMD_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (duration_ms < 1 || duration_ms > 30000) {
        proto_send_result(PROTO_CMD_GUIDE, id, PROTO_RESULT_DURATION_OUT_OF_RANGE);
        return;
    }

    double args[4] = { (double) direction, (double) duration_ms };
    if (!proto_action_admit(PROTO_CMD_GUIDE, id, args, 2)) {
        return;
    }

    MountResult r = mount_pulse_guide(proto_guide_dir_from_wire(direction), duration_ms);
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_GUIDE, id, args, 2, result);
}

/* ── HOME / PARK / UNPARK ────────────────────────────────────────── */

void proto_handle_home(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_HOME, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[4] = {0};
    if (!proto_action_admit(PROTO_CMD_HOME, id, args, 0)) {
        return;
    }
    MountResult r = mount_home();
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_HOME, id, args, 0, result);
}

void proto_handle_park(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_PARK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[4] = {0};
    if (!proto_action_admit(PROTO_CMD_PARK, id, args, 0)) {
        return;
    }
    MountResult r = mount_park();
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_PARK, id, args, 0, result);
}

void proto_handle_unpark(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_UNPARK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[4] = {0};
    if (!proto_action_admit(PROTO_CMD_UNPARK, id, args, 0)) {
        return;
    }
    MountResult r = mount_unpark();
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_UNPARK, id, args, 0, result);
}

/* ── SYNC (deferred) ─────────────────────────────────────────────── */

void proto_handle_sync(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_SYNC, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    float ra = 0.0f;
    float dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_SYNC, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[4] = { (double) ra, (double) dec };
    if (!proto_action_admit(PROTO_CMD_SYNC, id, args, 2)) {
        return;
    }
    proto_action_finish(PROTO_CMD_SYNC, id, args, 2, PROTO_RESULT_SYNC_UNSUPPORTED);
}

/* ── RESET ───────────────────────────────────────────────────────── */

void proto_handle_reset(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_RESET, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    double args[4] = {0};
    if (!proto_action_admit(PROTO_CMD_RESET, id, args, 0)) {
        return;
    }
    proto_action_finish(PROTO_CMD_RESET, id, args, 0, proto_reset_now());
}

/* ── MOVE ────────────────────────────────────────────────────────── */

void proto_handle_move(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 5) {
        proto_send_result(PROTO_CMD_MOVE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t axis = 0;
    uint32_t speed = 0;
    float degrees = 0.0f;
    if (!proto_csv_field_u32(&fields[2], &axis)
        || !proto_csv_field_f32(&fields[3], &degrees)
        || !proto_csv_field_u32(&fields[4], &speed)) {
        proto_send_result(PROTO_CMD_MOVE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (axis > 1) {
        proto_send_result(PROTO_CMD_MOVE, id, PROTO_RESULT_INVALID_AXIS);
        return;
    }
    if (speed < 1 || speed > 4) {
        proto_send_result(PROTO_CMD_MOVE, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }

    double args[4] = { (double) axis, (double) degrees, (double) speed };
    if (!proto_action_admit(PROTO_CMD_MOVE, id, args, 3)) {
        return;
    }

    MountResult r = (axis == 0)
        ? mount_move_axis_ra(degrees, (int) speed)
        : mount_move_axis_dec(degrees, (int) speed);
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_MOVE, id, args, 3, result);
}

/* ── LIMITS ──────────────────────────────────────────────────────── */

void proto_handle_limits(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 3) {
        proto_send_result(PROTO_CMD_LIMITS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    uint32_t param = 0;
    if (!proto_csv_field_u32(&fields[2], &param)) {
        proto_send_result(PROTO_CMD_LIMITS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    static const char *const params[] = {
        "set_home", "set_ra_left", "set_ra_right",
        "set_dec_left", "set_dec_right", "clear_limits",
    };
    if (param >= sizeof(params) / sizeof(params[0])) {
        proto_send_result(PROTO_CMD_LIMITS, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    double args[4] = { (double) param };
    if (!proto_action_admit(PROTO_CMD_LIMITS, id, args, 1)) {
        return;
    }

    MountResult r = mount_limits_set(params[param]);
    uint8_t result = r.ok ? PROTO_RESULT_OK : proto_mount_result_code(r.message);
    proto_action_finish(PROTO_CMD_LIMITS, id, args, 1, result);
}
