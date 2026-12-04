/* Proto — proto_query.c — QUERY_SIDE: read-only destination side prediction.
 *
 * Predicts, without moving, which pier side a goto to (RA, DEC) would select
 * right now, using the same selection a real goto would.
 */
#include "proto_internal.h"

void proto_handle_query_side(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_QUERY_SIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    float ra = 0.0f;
    float dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_QUERY_SIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (ra < 0.0f || ra >= 24.0f || dec < -90.0f || dec > 90.0f) {
        proto_send_result(PROTO_CMD_QUERY_SIDE, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }

    int side = -1;
    MountResult r = mount_destination_side_of_pier(ra, dec, &side);
    if (!r.ok) {
        proto_send_result(PROTO_CMD_QUERY_SIDE, id, proto_mount_result_code(r.message));
        return;
    }

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_QUERY_SIDE,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_enum(&w, side == 0 ? 0 : 1); /* east 0, west 1 */
    proto_send_writer(&w);
}
