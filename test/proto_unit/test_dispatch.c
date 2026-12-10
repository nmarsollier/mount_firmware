/*
 * PROTO01 dispatch unit tests (MOUNT v4) — handshake, dispatch, idempotency,
 * malformed correlation, timeout recovery, response order and the complete literal
 * wire-contract for the 17 MOUNT v4 commands, over the real proto framing/dispatch/
 * session/handlers with the mount/motors and ESP layers stubbed (see stubs.c).
 * No hardware.
 */
#include <stdio.h>
#include <string.h>

#include "proto_internal.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

extern int g_slew_to_calls, g_slew_and_track_calls, g_tracking_start_calls;
extern int g_tracking_stop_calls, g_move_axis_calls, g_renew_calls, g_set_home_calls;
extern int g_park_calls, g_unpark_calls, g_stop_calls, g_reset_calls;
extern int g_timer_create_calls;
extern const char *stub_response(void);
extern const char *stub_response_at(int i);
extern int stub_response_count(void);
extern void stub_response_clear(void);
extern void stub_set_time(int64_t us);
extern void stub_nvs_reset(void);
extern void stub_set_renew_results(MotorResultCode ra, MotorResultCode dec);
extern void stub_set_slew_to_result(MotorResultCode rc);
extern uint32_t stub_last_ra_renew_id(void);
extern uint32_t stub_last_dec_renew_id(void);

/* Feed a full LF-terminated line through the framing + dispatch and return the
 * captured (latest) response. */
static const char *send(const char *line) {
    stub_response_clear();
    proto_feed((const uint8_t *) line, strlen(line));
    return stub_response();
}

static void reset_session(void) {
    stub_nvs_reset();       /* config_rev storage back to 0 */
    proto_session_init();   /* re-read config_rev, reset handshake flag */
    proto_session_reset();  /* clear the idempotency ring */
    proto_frame_reset();
    g_slew_to_calls = g_slew_and_track_calls = g_tracking_start_calls = 0;
    g_tracking_stop_calls = g_move_axis_calls = g_renew_calls = g_set_home_calls = 0;
    g_park_calls = g_unpark_calls = g_stop_calls = g_reset_calls = 0;
    g_timer_create_calls = 0;
    stub_set_renew_results(MOTOR_OK, MOTOR_OK);
    stub_set_slew_to_result(MOTOR_OK);
    stub_response_clear();
    stub_set_time(0);
}

/* ── MotorResultCode → wire result mapping (E490) ───────────────── */

static void test_result_codes(void) {
    CHECK(proto_motor_result_code(MOTOR_OK) == PROTO_RESULT_OK);
    CHECK(proto_motor_result_code(MOTOR_ERR_INVALID_AXIS) == PROTO_RESULT_INVALID_REQUEST);
    CHECK(proto_motor_result_code(MOTOR_ERR_OUT_OF_RANGE) == PROTO_RESULT_OUT_OF_RANGE);
    CHECK(proto_motor_result_code(MOTOR_ERR_NOT_READY) == PROTO_RESULT_INVALID_STATE);
    CHECK(proto_motor_result_code(MOTOR_ERR_HARDWARE_ERROR) == PROTO_RESULT_INTERNAL);
    CHECK(proto_motor_result_code(MOTOR_ERR_PARKED) == PROTO_RESULT_INVALID_STATE);
    CHECK(proto_motor_result_code(MOTOR_ERR_BUSY) == PROTO_RESULT_INVALID_STATE);
    CHECK(proto_motor_result_code(MOTOR_ERR_INVALID_AUTHORIZATION)
          == PROTO_RESULT_INVALID_AUTHORIZATION);
    CHECK(proto_motor_result_code(MOTOR_ERR_POSITION_UNCERTAIN)
          == PROTO_RESULT_POSITION_UNCERTAIN);
}

/* ── handshake (E168) ───────────────────────────────────────────── */

static void test_handshake_compatible(void) {
    reset_session();
    CHECK(strcmp(send("0,1,5\n"), "0,1,0,5,0,H300,0.1.0,3735928559\n") == 0);
    CHECK(proto_session_handshake_done());
}

static void test_handshake_incompatible(void) {
    reset_session();
    CHECK(strcmp(send("0,1,1\n"), "0,1,3,5\n") == 0);
    CHECK(!proto_session_handshake_done());
}

static void test_handshake_rejects_v3_boundary(void) {
    /* A historical MOUNT v3 client (proto 3) is rejected with INCOMPATIBLE_PROTOCOL,
     * reporting the firmware's proto 5. */
    reset_session();
    CHECK(strcmp(send("0,1,3\n"), "0,1,3,5\n") == 0);
    CHECK(!proto_session_handshake_done());
}

static void test_handshake_rejects_v4_boundary(void) {
    /* The immediately-previous MOUNT v4 client (proto 4) is rejected with
     * INCOMPATIBLE_PROTOCOL at the v4→v5 boundary, reporting proto 5. */
    reset_session();
    CHECK(strcmp(send("0,1,4\n"), "0,1,3,5\n") == 0);
    CHECK(!proto_session_handshake_done());
}

static void test_manual_dps_wire(void) {
    /* Conservative 9-decimal wire representation of the manual capability: it never
     * exceeds the mechanical value, and an unrepresentably-small positive value is 0. */
    CHECK(proto_manual_dps_wire(2.0f) == 2.0);          /* exact, on the grid */
    CHECK(proto_manual_dps_wire(0.0f) == 0.0);          /* zero capability */
    CHECK(proto_manual_dps_wire(1e-10f) == 0.0);        /* below the 9-decimal threshold */
    CHECK(proto_manual_dps_wire(0.140625f) == 0.140625); /* exact decimal */
    /* floor to nine decimals: never exceeds the mechanical value, and loses no more
     * than one 1e-9 grid step (plus a negligible sub-ULP division epsilon). */
    float v = 0.470317234567f;
    double t = proto_manual_dps_wire(v);
    CHECK(t <= (double) v);
    CHECK((double) v - t < 1e-9 + 1e-12);
    CHECK(t > 0.0);
}

static void test_manual_dps_roundtrip(void) {
    /* The full production round trip: the mechanical value is floored to the 9-decimal
     * wire representation, serialized by the CSV writer (proto_csv_put_f64) and parsed
     * back by the CSV numeric parser (proto_csv_field_f32).  The received float must
     * never exceed the original mechanical value. */
    static const float inputs[] = { 2.0f, 0.0f, 1e-10f, 0.140625f, 0.470317234567f, 3.0f };
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        float v = inputs[i];
        char buf[PROTO_RESPONSE_BUF_SIZE];
        proto_csv_writer_t w;
        proto_csv_writer_init(&w, buf, sizeof(buf));
        proto_csv_writer_append(&w, "x");   /* leading field so put_f64 comma-prefixes */
        proto_csv_put_f64(&w, proto_manual_dps_wire(v), 9);
        CHECK(!w.overflow);

        proto_csv_field_t fields[PROTO_CSV_MAX_FIELDS];
        int n = proto_csv_split(buf, fields, PROTO_CSV_MAX_FIELDS);
        CHECK(n == 2);
        float parsed = -1.0f;
        CHECK(proto_csv_field_f32(&fields[1], &parsed));
        CHECK((double) parsed <= (double) v);
    }
}

static void test_handshake_malformed(void) {
    reset_session();
    CHECK(strcmp(send("0,1\n"), "0,1,1\n") == 0);
    CHECK(!proto_session_handshake_done());
}

static void test_handshake_gate(void) {
    reset_session();
    CHECK(strcmp(send("2,1\n"), "2,1,2\n") == 0); /* HANDSHAKE_REQUIRED */
}

static void test_handshake_revoke(void) {
    reset_session();
    send("0,1,5\n");
    CHECK(proto_session_handshake_done());
    send("0,2,1\n");                       /* incompatible → revoke */
    CHECK(!proto_session_handshake_done());
    CHECK(strcmp(send("2,3\n"), "2,3,2\n") == 0);
}

static void test_handshake_malformed_id_revokes(void) {
    reset_session();
    send("0,1,5\n");
    CHECK(proto_session_handshake_done());
    send("0,abc\n");                       /* id unparseable → revoke */
    CHECK(!proto_session_handshake_done());
    CHECK(strcmp(send("2,3\n"), "2,3,2\n") == 0);
}

static void test_handshake_collision(void) {
    reset_session();
    send("0,1,5\n");
    send("14,5\n");                        /* SET_HOME id=5 → recorded */
    CHECK(g_set_home_calls == 1);
    /* HANDSHAKE reusing id=5 collides → rejected and revokes (E171). */
    CHECK(strcmp(send("0,5,4\n"), "0,5,1\n") == 0);
    CHECK(!proto_session_handshake_done());
}

/* ── idempotency (E171/E490) ────────────────────────────────────── */

static void test_idempotency_replay(void) {
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("5,5,1.500000,-33.000000\n"), "5,5,0\n") == 0);
    CHECK(g_slew_to_calls == 1);
    CHECK(strcmp(send("5,5,1.500000,-33.000000\n"), "5,5,0\n") == 0);
    CHECK(g_slew_to_calls == 1);
}

static void test_slew_and_track_four_arg_replay(void) {
    /* The four-argument SLEW_AND_TRACK replays exactly once and rejects a
     * fourth-argument collision. */
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("9,6,1.500000,-33.000000,0.500000,0.000000\n"),
                    "9,6,0\n") == 0);
    CHECK(g_slew_and_track_calls == 1);
    CHECK(strcmp(send("9,6,1.500000,-33.000000,0.500000,0.000000\n"),
                    "9,6,0\n") == 0);
    CHECK(g_slew_and_track_calls == 1);   /* replay, not re-executed */
    /* Same id, different fourth argument → collision. */
    CHECK(strcmp(send("9,6,1.500000,-33.000000,0.500000,0.100000\n"),
                    "9,6,1\n") == 0);
    CHECK(g_slew_and_track_calls == 1);
}

/* ── combined renewal outcomes (E492) ───────────────────────────── */

static void test_renewal_outcomes(void) {
    /* Both axes renewed → 0,0. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_OK);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,0,0\n") == 0);
    CHECK(g_renew_calls == 2);

    /* RA accepted, DEC rejected → 0,13. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_ERR_INVALID_AUTHORIZATION);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,0,13\n") == 0);

    /* DEC accepted, RA rejected → 13,0. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_ERR_INVALID_AUTHORIZATION, MOTOR_OK);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,13,0\n") == 0);

    /* Both rejected → 13,13. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_ERR_INVALID_AUTHORIZATION, MOTOR_ERR_INVALID_AUTHORIZATION);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,13,13\n") == 0);
}

static void test_renewal_zero_id_noop(void) {
    /* Zero-id renewal forwards both zero ids and maps OK → 0,0. */
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("11,2,0,0\n"), "11,2,0,0,0\n") == 0);
    CHECK(g_renew_calls == 2);
}

static void test_renewal_id_forwarding(void) {
    /* The handler forwards the original per-axis authorization ids verbatim. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_OK);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,0,0\n") == 0);
    CHECK(stub_last_ra_renew_id() == 42);
    CHECK(stub_last_dec_renew_id() == 43);

    /* Zero ids are forwarded as zero (not replaced). */
    CHECK(strcmp(send("11,3,0,0\n"), "11,3,0,0,0\n") == 0);
    CHECK(stub_last_ra_renew_id() == 0);
    CHECK(stub_last_dec_renew_id() == 0);
}

static void test_renewal_internal_failure(void) {
    /* An internal failure is a command-level INTERNAL response, never a per-axis 13. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_ERR_HARDWARE_ERROR, MOTOR_OK);  /* RA fails */
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,4\n") == 0);

    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_ERR_HARDWARE_ERROR);  /* DEC fails */
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,4\n") == 0);
}

static void test_renewal_internal_replay(void) {
    /* An identical INTERNAL response replays without additional motor calls. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_ERR_HARDWARE_ERROR, MOTOR_OK);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,4\n") == 0);
    int calls = g_renew_calls;
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,4\n") == 0);
    CHECK(g_renew_calls == calls);  /* not re-executed */
}

static void test_renewal_replay(void) {
    /* An identical renewal replays the recorded response without re-executing. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_OK);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,0,0\n") == 0);
    CHECK(g_renew_calls == 2);
    CHECK(strcmp(send("11,2,42,43\n"), "11,2,0,0,0\n") == 0);
    CHECK(g_renew_calls == 2);   /* not re-executed */
}

static void test_renewal_collision(void) {
    /* Same id with different args → INVALID_REQUEST, no re-execution. */
    reset_session();
    send("0,1,5\n");
    stub_set_renew_results(MOTOR_OK, MOTOR_OK);
    send("11,2,42,43\n");
    CHECK(g_renew_calls == 2);
    CHECK(strcmp(send("11,2,44,43\n"), "11,2,1\n") == 0);
    CHECK(g_renew_calls == 2);
}

static void test_idempotency_collision(void) {
    reset_session();
    send("0,1,5\n");
    send("5,7,1.500000,-33.000000\n");
    CHECK(g_slew_to_calls == 1);
    CHECK(strcmp(send("5,7,2.500000,-40.000000\n"), "5,7,1\n") == 0);
    CHECK(g_slew_to_calls == 1);
}

static void test_reset_idempotency(void) {
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("17,2\n"), "17,2,0\n") == 0);
    CHECK(g_timer_create_calls == 1);
    CHECK(strcmp(send("17,2\n"), "17,2,0\n") == 0); /* replay */
    CHECK(g_timer_create_calls == 1);                /* not re-executed */
}

static void test_dispatch_collision_outside_cache(void) {
    reset_session();
    send("0,1,5\n");
    send("14,7\n");
    CHECK(g_set_home_calls == 1);
    CHECK(strcmp(send("2,7\n"), "2,7,1\n") == 0); /* read reusing cached id */
}

/* ── malformed payload / correlation (E173) ─────────────────────── */

static void test_payload_field_errors(void) {
    reset_session();
    send("0,1,5\n");
    /* Empty payload field and excessive field still correlate cmd/id. */
    CHECK(strcmp(send("5,2,1.5,,0\n"), "5,2,1\n") == 0);
    /* Obsolete five-field TRACKING (v3 max_expected_velocity_dps) → INVALID_REQUEST. */
    CHECK(strcmp(send("6,3,0.5,0.0,1.0\n"), "6,3,1\n") == 0);
}

static void test_field_array_overflow(void) {
    reset_session();
    send("0,1,5\n");
    /* More fields than PROTO_CSV_MAX_FIELDS: cmd/id still recovered (E173). */
    CHECK(strcmp(send("5,2,1.5,-33,0,1,2,3,4,5,6\n"), "5,2,1\n") == 0);
}

static void test_frame_bad_cr_correlation(void) {
    reset_session();
    /* The interrupted id field is not used for correlation (E182). */
    CHECK(strcmp(send("1,2\rx\n"), "0,0,1\n") == 0);
    /* With a trailing comma the id is complete and correlation is preserved. */
    CHECK(strcmp(send("1,2,3\rx\n"), "1,2,1\n") == 0);
}

static void test_malformed_unrecoverable(void) {
    reset_session();
    CHECK(strcmp(send("abc,def\n"), "0,0,1\n") == 0);
}

/* ── timeout recovery (E178) ────────────────────────────────────── */

static void test_timeout_recovery(void) {
    reset_session();
    send("0,1,5\n");

    proto_feed((const uint8_t *) "0", 1);
    CHECK(g_set_home_calls == 0);

    stub_set_time(2 * 1000 * 1000);
    stub_response_clear();
    /* The discarded continuation is itself a complete valid SET_HOME command; it
     * must never be executed (E178). */
    proto_feed((const uint8_t *) "14,2\n", 5);
    CHECK(g_set_home_calls == 0);
    CHECK(stub_response_count() == 0);

    proto_feed((const uint8_t *) "14,3\n", 5);
    CHECK(g_set_home_calls == 1);
    CHECK(strcmp(stub_response_at(0), "14,3,0\n") == 0);
}

/* ── response count and order (E179) ────────────────────────────── */

static void test_response_order(void) {
    reset_session();
    const char *batch = "0,1,5\n14,2\n15,3\n";
    proto_feed((const uint8_t *) batch, strlen(batch));
    CHECK(stub_response_count() == 3);
    CHECK(strcmp(stub_response_at(0), "0,1,0,5,0,H300,0.1.0,3735928559\n") == 0);
    CHECK(strcmp(stub_response_at(1), "14,2,0\n") == 0);
    CHECK(strcmp(stub_response_at(2), "15,3,0\n") == 0);
}

/* ── rejection side effects (E180) ──────────────────────────────── */

static void test_rejection_side_effects(void) {
    reset_session();
    send("0,1,5\n");
    /* The handler delegates mechanical admission to the motor op; a controlled
     * OUT_OF_RANGE result maps to 10. */
    stub_set_slew_to_result(MOTOR_ERR_OUT_OF_RANGE);
    CHECK(strcmp(send("5,2,250.000000,-33.000000\n"), "5,2,10\n") == 0);
    CHECK(g_slew_to_calls == 1);
}

static void test_malformed_not_executed(void) {
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("5,2,1.5,abc\n"), "5,2,1\n") == 0);  /* non-numeric dec */
    CHECK(g_slew_to_calls == 0);  /* malformed request never invokes the motor op */
}

static void test_retired_id_7_rejected(void) {
    /* Retired TRACKING_UPDATE (id 7) is unassigned: rejected, never routed to a handler. */
    reset_session();
    send("0,1,5\n");
    CHECK(strcmp(send("7,2,0.5,0.0\n"), "7,2,1\n") == 0);
    CHECK(g_tracking_start_calls == 0);
}

/* ── complete wire contract (17 commands, MOUNT v4) ─────────────── */

typedef struct {
    const char *name;
    const char *request;
    const char *expected;
} wire_case_t;

static const wire_case_t k_wire_cases[] = {
    { "CAPS", "1,2\n",
      "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
      "-100.000000,100.000000,-150.000000,150.000000,6.000000000,2.500000000,"
      "2.000000,2.000000,2.000000000\n" },
    { "STATE", "2,2\n",
      "2,2,0,0,0.000000,0.000000,0,0,0,0,0,1,0,1,0,0,0,0,3735928559,0.000000000,"
      "0.000000000\n" },
    { "CONFIG_GET", "3,2\n",
      "3,2,0,0,-100.000000,100.000000,-150.000000,150.000000\n" },
    { "CONFIG_LIMITS", "4,2,-100,100,-150,150\n", "4,2,0,1\n" },
    { "SLEW_TO", "5,2,1.5,-33.0\n", "5,2,0\n" },
    { "TRACKING", "6,2,0.5,0.0\n", "6,2,0\n" },
    { "TRACKING_STOP", "8,2\n", "8,2,0\n" },
    { "SLEW_AND_TRACK", "9,2,1.5,-33.0,0.5,0.0\n", "9,2,0\n" },
    { "MOVE_AXIS", "10,2,0,1.0\n", "10,2,0\n" },
    { "MOVE_AXIS_RENEW", "11,2,42,0\n", "11,2,0,0,0\n" },
    { "PULSE_GUIDE", "12,2,0,0.5,500\n", "12,2,0\n" },
    { "STOP", "13,2\n", "13,2,0\n" },
    { "SET_HOME", "14,2\n", "14,2,0\n" },
    { "PARK", "15,2\n", "15,2,0\n" },
    { "UNPARK", "16,2\n", "16,2,0\n" },
    { "RESET", "17,2\n", "17,2,0\n" },
};

static void test_wire_contract(void) {
    for (size_t i = 0; i < sizeof(k_wire_cases) / sizeof(k_wire_cases[0]); i++) {
        reset_session();
        send("0,1,5\n");
        const char *got = send(k_wire_cases[i].request);
        if (strcmp(got, k_wire_cases[i].expected) != 0) {
            printf("FAIL wire case %s:\n  got:  %s  want: %s",
                   k_wire_cases[i].name, got, k_wire_cases[i].expected);
            g_failures++;
        }
        g_checks++;
    }
}

int main(void) {
    proto_session_init();

    test_result_codes();
    test_handshake_compatible();
    test_handshake_incompatible();
    test_handshake_rejects_v3_boundary();
    test_handshake_rejects_v4_boundary();
    test_manual_dps_wire();
    test_manual_dps_roundtrip();
    test_handshake_malformed();
    test_handshake_gate();
    test_handshake_revoke();
    test_handshake_malformed_id_revokes();
    test_handshake_collision();
    test_idempotency_replay();
    test_slew_and_track_four_arg_replay();
    test_idempotency_collision();
    test_reset_idempotency();
    test_dispatch_collision_outside_cache();
    test_renewal_outcomes();
    test_renewal_zero_id_noop();
    test_renewal_id_forwarding();
    test_renewal_internal_failure();
    test_renewal_internal_replay();
    test_renewal_replay();
    test_renewal_collision();
    test_payload_field_errors();
    test_field_array_overflow();
    test_frame_bad_cr_correlation();
    test_malformed_unrecoverable();
    test_timeout_recovery();
    test_response_order();
    test_rejection_side_effects();
    test_malformed_not_executed();
    test_retired_id_7_rejected();
    test_wire_contract();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
