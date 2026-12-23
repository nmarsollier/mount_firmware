/* Proto — proto_dispatch.c — parse cmd/id and route a CSV line to its handler.
 *
 * cmd and id are recovered independently: a line whose command is identifiable
 * but whose id is not, or vice versa, is answered with the uncorrelated sentinel
 * `0,0,1`.  A failed or incompatible HANDSHAKE revokes authorization (E168) and
 * is itself subject to cached-id collision rejection (E171).  Every other
 * command is refused with HANDSHAKE_REQUIRED before a successful handshake.
 */
#include "proto_internal.h"

void proto_handle_handshake(uint32_t id, const proto_csv_field_t *fields, int n) {
    uint32_t client_proto = 0;

    if (n != 3 || !proto_csv_field_u32(&fields[2], &client_proto)) {
        proto_session_invalidate();
        proto_send_result(PROTO_CMD_HANDSHAKE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    if (client_proto != PROTO_VERSION) {
        proto_session_invalidate();
        char buf[PROTO_RESPONSE_BUF_SIZE];
        proto_csv_writer_t w;
        proto_csv_writer_init(&w, buf, sizeof(buf));
        proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_HANDSHAKE,
                                (unsigned long) id,
                                PROTO_RESULT_INCOMPATIBLE_PROTOCOL);
        proto_csv_put_enum(&w, PROTO_VERSION);
        proto_send_writer(&w);
        return;
    }

    proto_session_mark_handshake();

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_HANDSHAKE,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_enum(&w, PROTO_VERSION);
    proto_csv_put_enum(&w, 0); /* device_type: mount */
    proto_csv_put_text(&w, mount_profile.id, PROTO_TEXT_MAX_DEVICE_ID);
    proto_csv_put_text(&w, MOUNT_FIRMWARE_VERSION, PROTO_TEXT_MAX_FIRMWARE_VERSION);
    proto_csv_put_u32(&w, proto_boot_id());
    proto_send_writer(&w);
}

/* A line that failed framing (NUL / bad CR / over-long): recover cmd/id for
 * correlation, or answer the uncorrelated sentinel.  Never routes to a handler
 * — the line is incomplete and must not be executed. */
void proto_dispatch_malformed(const char *line) {
    proto_csv_field_t fields[PROTO_CSV_MAX_FIELDS];
    int n = proto_csv_split(line, fields, PROTO_CSV_MAX_FIELDS);

    uint32_t cmd = 0;
    uint32_t id = 0;
    /* The buffered prefix of a framing-failed line ends in an interrupted
     * field.  A field is only "complete" when a comma follows it in the prefix:
     * cmd at >= 2 fields, id at >= 3 fields (E182). */
    bool cmd_complete = (n >= 2) && proto_csv_field_u32(&fields[0], &cmd);
    bool id_complete = (n >= 3) && proto_csv_field_u32(&fields[1], &id);

    if (cmd_complete && cmd == PROTO_CMD_HANDSHAKE) {
        proto_session_invalidate();
    }

    if (!cmd_complete || !id_complete) {
        proto_send_result(0, 0, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    proto_send_result(cmd, id, PROTO_RESULT_INVALID_REQUEST);
}

void proto_dispatch_line(const char *line) {
    proto_csv_field_t fields[PROTO_CSV_MAX_FIELDS];
    int n = proto_csv_split(line, fields, PROTO_CSV_MAX_FIELDS);

    uint32_t cmd = 0;
    uint32_t id = 0;
    bool cmd_ok = (n >= 1) && proto_csv_field_u32(&fields[0], &cmd);
    bool id_ok = (n >= 2) && proto_csv_field_u32(&fields[1], &id);

    if (!cmd_ok) {
        proto_send_result(0, 0, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    if (cmd == PROTO_CMD_HANDSHAKE) {
        if (!id_ok) {
            proto_session_invalidate();
            proto_send_result(0, 0, PROTO_RESULT_INVALID_REQUEST);
            return;
        }
        if (proto_id_collides(id, PROTO_CMD_HANDSHAKE)) {
            proto_session_invalidate();
            proto_send_result(PROTO_CMD_HANDSHAKE, id, PROTO_RESULT_INVALID_REQUEST);
            return;
        }
        proto_handle_handshake(id, fields, n);
        return;
    }

    if (!id_ok) {
        proto_send_result(0, 0, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    if (!proto_session_handshake_done()) {
        proto_send_result(cmd, id, PROTO_RESULT_HANDSHAKE_REQUIRED);
        return;
    }

    /* A cached id reused under a different command is a collision, even for
     * commands outside the action cache (reads, config, control). */
    if (proto_id_collides(id, (uint8_t) cmd)) {
        proto_send_result(cmd, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    switch (cmd) {
    case PROTO_CMD_CAPS:            proto_handle_caps(id, fields, n); break;
    case PROTO_CMD_STATE:           proto_handle_state(id, fields, n); break;
    case PROTO_CMD_CONFIG_GET:      proto_handle_config_get(id, fields, n); break;
    case PROTO_CMD_CONFIG_LIMITS:   proto_handle_config_limits(id, fields, n); break;
    case PROTO_CMD_SLEW_TO:         proto_handle_slew_to(id, fields, n); break;
    case PROTO_CMD_TRACKING:        proto_handle_tracking(id, fields, n); break;
    case PROTO_CMD_TRACKING_STOP:   proto_handle_tracking_stop(id, fields, n); break;
    case PROTO_CMD_SLEW_AND_TRACK:  proto_handle_slew_and_track(id, fields, n); break;
    case PROTO_CMD_MOVE_AXIS:       proto_handle_move_axis(id, fields, n); break;
    case PROTO_CMD_MOVE_AXIS_RENEW: proto_handle_move_axis_renew(id, fields, n); break;
    case PROTO_CMD_PULSE_GUIDE:     proto_handle_pulse_guide(id, fields, n); break;
    case PROTO_CMD_STOP:            proto_handle_stop(id, fields, n); break;
    case PROTO_CMD_SET_HOME:        proto_handle_set_home(id, fields, n); break;
    case PROTO_CMD_PARK:            proto_handle_park(id, fields, n); break;
    case PROTO_CMD_UNPARK:          proto_handle_unpark(id, fields, n); break;
    case PROTO_CMD_RESET:           proto_handle_reset(id, fields, n); break;
    case PROTO_CMD_SELECT_CONFIG:   proto_handle_select_config(id, fields, n); break;
    case PROTO_CMD_STEP_CHECK:      proto_handle_step_check(id, fields, n); break;
    default:
        proto_send_result(cmd, id, PROTO_RESULT_INVALID_REQUEST);
        break;
    }
}
