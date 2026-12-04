#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mount.h"
#include "motors.h"

#include "proto_csv.h"
#include "proto_line.h"

/* Firmware build version reported by the handshake. */
#define MOUNT_FIRMWARE_VERSION "0.1.0"

/* Response buffer: a full line plus the terminating NUL (LF is appended on
 * send, CR is never emitted). */
#define PROTO_RESPONSE_BUF_SIZE (PROTO_MAX_LINE + 1)

/* ── Explicit wire-identifier mappings (§6) ────────────────────────
 *
 * The internal enums happen to share the wire values today, but the wire
 * catalog is fixed.  These mappings keep a future internal enum change from
 * moving the wire value. */

static inline int proto_state_wire(MotorsStatus s) {
    switch (s) {
    case MOTORS_STATUS_READY:    return 0;
    case MOTORS_STATUS_SLEWING:  return 1;
    case MOTORS_STATUS_TRACKING: return 2;
    case MOTORS_STATUS_PARKED:   return 3;
    case MOTORS_STATUS_ERROR:    return 4;
    default:                     return 4;
    }
}

static inline int proto_tracking_wire(TrackingMode t) {
    switch (t) {
    case TRACKING_NONE:     return 0;
    case TRACKING_SIDEREAL: return 1;
    case TRACKING_LUNAR:    return 2;
    case TRACKING_SOLAR:    return 3;
    default:                return 0;
    }
}

static inline int proto_geometry_wire(GeometryKind g) {
    return (g == GEOMETRY_GERMAN) ? 0 : 1;
}

static inline TrackingMode proto_tracking_from_wire(uint32_t v) {
    switch (v) {
    case 0: return TRACKING_NONE;
    case 1: return TRACKING_SIDEREAL;
    case 2: return TRACKING_LUNAR;
    case 3: return TRACKING_SOLAR;
    default: return TRACKING_NONE;
    }
}

static inline GuideDirection proto_guide_dir_from_wire(uint32_t v) {
    switch (v) {
    case 0: return GUIDE_DIRECTION_NORTH;
    case 1: return GUIDE_DIRECTION_SOUTH;
    case 2: return GUIDE_DIRECTION_EAST;
    case 3: return GUIDE_DIRECTION_WEST;
    default: return GUIDE_DIRECTION_NORTH;
    }
}

/* ── Session / identity (proto_session.c) ───────────────────────── */

void proto_session_init(void);
uint32_t proto_boot_id(void);
uint32_t proto_config_rev(void);
void proto_config_rev_bump(void);
bool proto_session_handshake_done(void);
void proto_session_mark_handshake(void);
/* Revoke protocol authorization (a failed/incompatible handshake) without
 * touching the idempotency cache. */
void proto_session_invalidate(void);
/* Full session teardown: revoke authorization and clear the idempotency cache. */
void proto_session_reset(void);

/* ── Idempotency (proto_session.c) ──────────────────────────────── */

typedef enum {
    PROTO_IDEM_MISS = 0,   /* not seen — execute */
    PROTO_IDEM_REPLAY,     /* seen with same cmd+args — replay recorded result */
    PROTO_IDEM_COLLISION,  /* seen with different cmd+args — reject */
} proto_idem_result_t;

proto_idem_result_t proto_action_lookup(uint32_t id, uint8_t cmd,
                                        const double *args, uint8_t nargs,
                                        uint8_t *result_out);
void proto_action_record(uint32_t id, uint8_t cmd,
                         const double *args, uint8_t nargs, uint8_t result);
/* True when `id` is cached under a different command — a collision that must be
 * rejected regardless of which command carries it. */
bool proto_id_collides(uint32_t id, uint8_t cmd);

/* ── Framing (proto_frame.c) ────────────────────────────────────── */

void proto_feed(const uint8_t *data, size_t len);
void proto_frame_reset(void);
void proto_send_line(const char *line);

/* Emit a response carrying only the result code: "<cmd>,<id>,<result>". */
void proto_send_result(uint32_t cmd, uint32_t id, uint8_t result);

/* Finalize a response writer: send its line, or log an over-long refusal. */
void proto_send_writer(proto_csv_writer_t *w);

/* ── Dispatch (proto_dispatch.c) ────────────────────────────────── */

void proto_dispatch_line(const char *line);
/* A line that failed framing: recover cmd/id for correlation, or answer the
 * uncorrelated sentinel.  Never routes to a handler. */
void proto_dispatch_malformed(const char *line);
void proto_handle_handshake(uint32_t id, const proto_csv_field_t *fields, int n);

/* ── Handlers ───────────────────────────────────────────────────── */

void proto_handle_capabilities(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_state(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_get(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_site(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_guide(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_utc(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_tracking(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_move_axis(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_move_axis_both(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_stop(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_goto(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_guide(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_home(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_park(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_unpark(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_sync(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_reset(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_move(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_limits(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_query_side(uint32_t id, const proto_csv_field_t *fields, int n);
