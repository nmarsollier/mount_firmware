/* Proto — proto_stepcheck.c — STEP_CHECK: the PCNT01 step diagnostic snapshot (MOUNT v6).
 *
 * A read-only command exposing the raw diagnostic counters per axis, so the host performs the
 * independent verification: counter A (emitted), counter B (detected) and reference C (expected),
 * as both the absolute totals (every mode) and the valid-period accumulators (constant-velocity
 * Fine only), plus the validity state and the valid elapsed time.  Every derived frequency and
 * relative error is computed by the host from these raw counters, never transmitted.
 */
#include "proto_internal.h"

#include "stepcheck.h"

void proto_handle_step_check(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_STEP_CHECK, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    stepcheck_sample_t s;
    (void) stepcheck_sample(&s);   /* always fills; `available` reflects the runtime state */

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_STEP_CHECK,
                            (unsigned long) id, PROTO_RESULT_OK);

    proto_csv_put_bool(&w, s.available);
    for (int axis = 0; axis < 2; axis++) {
        const stepcheck_axis_sample_t *a = &s.axis[axis];
        proto_csv_put_enum(&w, (int) a->valid);
        proto_csv_put_i64(&w, (int64_t) a->elapsed_us);   /* non-negative µs */
        proto_csv_put_f32(&w, (float) a->expected, 6);
        proto_csv_put_i64(&w, a->emitted_valid);
        proto_csv_put_i64(&w, a->detected_valid);
        proto_csv_put_i64(&w, a->emitted_total);
        proto_csv_put_i64(&w, a->detected_total);
    }

    proto_send_writer(&w);
}
