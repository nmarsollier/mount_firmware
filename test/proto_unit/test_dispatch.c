/*
 * PROTO01 dispatch unit tests — handshake, dispatch, idempotency, malformed
 * correlation, timeout recovery, response order and the complete literal
 * wire-contract for all 21 commands, over the real proto framing/dispatch/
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

extern int g_home_calls, g_slew_calls, g_park_calls, g_unpark_calls;
extern int g_stop_calls, g_guide_calls, g_move_calls, g_limits_calls, g_reset_calls;
extern int g_timer_create_calls;
extern const char *stub_response(void);
extern const char *stub_response_at(int i);
extern int stub_response_count(void);
extern void stub_response_clear(void);
extern void stub_set_time(int64_t us);
extern void stub_nvs_reset(void);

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
    g_home_calls = g_slew_calls = g_park_calls = g_unpark_calls = 0;
    g_stop_calls = g_guide_calls = g_move_calls = g_limits_calls = g_reset_calls = 0;
    g_timer_create_calls = 0;
    stub_response_clear();
    stub_set_time(0);
}

/* ── handshake (E168) ───────────────────────────────────────────── */

static void test_handshake_compatible(void) {
    reset_session();
    CHECK(strcmp(send("0,1,2\n"), "0,1,0,2,0,nrm-ha,0.1.0,3735928559\n") == 0);
    CHECK(proto_session_handshake_done());
}

static void test_handshake_incompatible(void) {
    reset_session();
    CHECK(strcmp(send("0,1,1\n"), "0,1,3,2\n") == 0);
    CHECK(!proto_session_handshake_done());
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
    send("0,1,2\n");
    CHECK(proto_session_handshake_done());
    send("0,2,1\n");                       /* incompatible → revoke */
    CHECK(!proto_session_handshake_done());
    CHECK(strcmp(send("2,3\n"), "2,3,2\n") == 0);
}

static void test_handshake_malformed_id_revokes(void) {
    reset_session();
    send("0,1,2\n");
    CHECK(proto_session_handshake_done());
    send("0,abc\n");                       /* id unparseable → revoke */
    CHECK(!proto_session_handshake_done());
    CHECK(strcmp(send("2,3\n"), "2,3,2\n") == 0);
}

static void test_handshake_collision(void) {
    reset_session();
    send("0,1,2\n");
    send("13,5\n");                        /* HOME id=5 → recorded */
    CHECK(g_home_calls == 1);
    /* HANDSHAKE reusing id=5 collides → rejected and revokes (E171). */
    CHECK(strcmp(send("0,5,2\n"), "0,5,1\n") == 0);
    CHECK(!proto_session_handshake_done());
}

/* ── idempotency (E171) ─────────────────────────────────────────── */

static void test_idempotency_replay(void) {
    reset_session();
    send("0,1,2\n");
    CHECK(strcmp(send("11,5,1.500000,-33.000000,3,0\n"), "11,5,0\n") == 0);
    CHECK(g_slew_calls == 1);
    CHECK(strcmp(send("11,5,1.500000,-33.000000,3,0\n"), "11,5,0\n") == 0);
    CHECK(g_slew_calls == 1);
}

static void test_idempotency_collision(void) {
    reset_session();
    send("0,1,2\n");
    send("11,6,1.500000,-33.000000,3,0\n");
    CHECK(g_slew_calls == 1);
    CHECK(strcmp(send("11,6,2.500000,-40.000000,4,0\n"), "11,6,1\n") == 0);
    CHECK(g_slew_calls == 1);
}

static void test_reset_idempotency(void) {
    reset_session();
    send("0,1,2\n");
    CHECK(strcmp(send("17,2\n"), "17,2,0\n") == 0);
    CHECK(g_timer_create_calls == 1);
    CHECK(strcmp(send("17,2\n"), "17,2,0\n") == 0); /* replay */
    CHECK(g_timer_create_calls == 1);                /* not re-executed */
}

static void test_dispatch_collision_outside_cache(void) {
    reset_session();
    send("0,1,2\n");
    send("13,7\n");
    CHECK(g_home_calls == 1);
    CHECK(strcmp(send("2,7\n"), "2,7,1\n") == 0); /* read reusing cached id */
}

/* ── malformed payload / correlation (E173) ─────────────────────── */

static void test_payload_field_errors(void) {
    reset_session();
    send("0,1,2\n");
    /* Empty payload field and excessive field still correlate cmd/id. */
    CHECK(strcmp(send("11,2,1.5,,3,0\n"), "11,2,1\n") == 0);
    CHECK(strcmp(send("7,3,1,99\n"), "7,3,1\n") == 0);
}

static void test_field_array_overflow(void) {
    reset_session();
    send("0,1,2\n");
    /* More fields than PROTO_CSV_MAX_FIELDS: cmd/id still recovered (E173). */
    CHECK(strcmp(send("11,2,1.5,-33,3,0,1,2,3,4,5,6\n"), "11,2,1\n") == 0);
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
    send("0,1,2\n");

    proto_feed((const uint8_t *) "0", 1);
    CHECK(g_home_calls == 0);

    stub_set_time(2 * 1000 * 1000);
    stub_response_clear();
    /* The discarded continuation is itself a complete valid HOME command; it
     * must never be executed (E178). */
    proto_feed((const uint8_t *) "13,2\n", 5);
    CHECK(g_home_calls == 0);
    CHECK(stub_response_count() == 0);

    proto_feed((const uint8_t *) "13,3\n", 5);
    CHECK(g_home_calls == 1);
    CHECK(strcmp(stub_response_at(0), "13,3,0\n") == 0);
}

/* ── response count and order (E179) ────────────────────────────── */

static void test_response_order(void) {
    reset_session();
    const char *batch = "0,1,2\n13,2\n14,3\n";
    proto_feed((const uint8_t *) batch, strlen(batch));
    CHECK(stub_response_count() == 3);
    CHECK(strcmp(stub_response_at(0), "0,1,0,2,0,nrm-ha,0.1.0,3735928559\n") == 0);
    CHECK(strcmp(stub_response_at(1), "13,2,0\n") == 0);
    CHECK(strcmp(stub_response_at(2), "14,3,0\n") == 0);
}

/* ── rejection side effects (E180) ──────────────────────────────── */

static void test_rejection_side_effects(void) {
    reset_session();
    send("0,1,2\n");
    CHECK(strcmp(send("11,2,25.000000,-33.000000,3,0\n"), "11,2,18\n") == 0);
    CHECK(g_slew_calls == 0); /* out-of-range goto is not executed */
}

/* ── complete wire contract (E180) ──────────────────────────────── */

typedef struct {
    const char *name;
    const char *request;
    const char *expected;
} wire_case_t;

static const wire_case_t k_wire_cases[] = {
    { "CAPABILITIES", "1,2\n",
      "1,2,0,NRM-HA,0,300.0000,0.9000,256,1.000000,2.000000,3.000000,4.000000,"
      "0.008356,0.033425,0.133698,0.534793,1.069587,2.000000,2.0000,2.0000,8.0000,"
      "-180.0000,180.0000,-180.0000,180.0000,-100.0000,100.0000,-150.0000,150.0000,383\n" },
    { "STATE", "2,2\n",
      "2,2,0,0,0,3735928559,0,0,0.000000,0.000000,1.500000,-33.000000,3.000000,0,"
      "0.000000,0.000000,128,0,0,1,0,0,1,1,-100.0000,100.0000,-150.0000,150.0000,0,0\n" },
    { "CONFIG_GET", "3,2\n",
      "3,2,0,0,-32.500000,-68.500000,750,0.250000,0.250000,1970-01-01T00:00:00Z\n" },
    { "CONFIG_SITE", "4,2,-32.5,-68.5,750\n", "4,2,0,1\n" },
    { "CONFIG_GUIDE", "5,2,0.25,0.25\n", "5,2,0,1\n" },
    { "CONFIG_UTC", "6,2,2026-01-01T00:00:00Z\n", "6,2,0,1970-01-01T00:00:00Z\n" },
    { "TRACKING", "7,2,1\n", "7,2,0\n" },
    { "MOVE_AXIS", "8,2,0,1.0\n", "8,2,0\n" },
    { "MOVE_AXIS_BOTH", "9,2,0.5,-0.5\n", "9,2,0\n" },
    { "STOP", "10,2,0\n", "10,2,0\n" },
    { "GOTO", "11,2,1.5,-33.0,3,0\n", "11,2,0\n" },
    { "GUIDE", "12,2,0,500\n", "12,2,0\n" },
    { "HOME", "13,2\n", "13,2,0\n" },
    { "PARK", "14,2\n", "14,2,0\n" },
    { "UNPARK", "15,2\n", "15,2,0\n" },
    { "SYNC", "16,2,1.5,-33.0\n", "16,2,22\n" },
    { "RESET", "17,2\n", "17,2,0\n" },
    { "MOVE", "18,2,0,5.0,3\n", "18,2,0\n" },
    { "LIMITS", "19,2,0\n", "19,2,0\n" },
    { "QUERY_SIDE", "20,2,1.5,-33.0\n", "20,2,0,0\n" },
};

static void test_wire_contract(void) {
    for (size_t i = 0; i < sizeof(k_wire_cases) / sizeof(k_wire_cases[0]); i++) {
        reset_session();
        proto_feed((const uint8_t *) "0,1,2\n", 6); /* handshake */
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

    test_handshake_compatible();
    test_handshake_incompatible();
    test_handshake_malformed();
    test_handshake_gate();
    test_handshake_revoke();
    test_handshake_malformed_id_revokes();
    test_handshake_collision();
    test_idempotency_replay();
    test_idempotency_collision();
    test_reset_idempotency();
    test_dispatch_collision_outside_cache();
    test_payload_field_errors();
    test_field_array_overflow();
    test_frame_bad_cr_correlation();
    test_malformed_unrecoverable();
    test_timeout_recovery();
    test_response_order();
    test_rejection_side_effects();
    test_wire_contract();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
