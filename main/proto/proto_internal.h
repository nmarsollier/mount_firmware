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

static inline int proto_geometry_wire(GeometryKind g) {
    return (g == GEOMETRY_GERMAN) ? 0 : 1;
}

/* Map an internal MotorResultCode to the stable MOUNT v3 wire result code.  The internal
 * enum values are never serialized directly (D36/I.5). */
static inline uint8_t proto_motor_result_code(MotorResultCode rc) {
    switch (rc) {
    case MOTOR_OK:                       return PROTO_RESULT_OK;
    case MOTOR_ERR_INVALID_AXIS:         return PROTO_RESULT_INVALID_REQUEST;
    case MOTOR_ERR_OUT_OF_RANGE:         return PROTO_RESULT_OUT_OF_RANGE;
    case MOTOR_ERR_NOT_READY:            return PROTO_RESULT_INVALID_STATE;
    case MOTOR_ERR_HARDWARE_ERROR:       return PROTO_RESULT_INTERNAL;
    case MOTOR_ERR_PARKED:               return PROTO_RESULT_INVALID_STATE;
    case MOTOR_ERR_BUSY:                 return PROTO_RESULT_INVALID_STATE;
    case MOTOR_ERR_INVALID_AUTHORIZATION: return PROTO_RESULT_INVALID_AUTHORIZATION;
    case MOTOR_ERR_POSITION_UNCERTAIN:   return PROTO_RESULT_POSITION_UNCERTAIN;
    default:                             return PROTO_RESULT_INTERNAL;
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
                                        const char **response_out);
void proto_action_record(uint32_t id, uint8_t cmd,
                         const double *args, uint8_t nargs, const char *response);
/* Maximum cached write-command argument count (SLEW_AND_TRACK carries 5).  Every lookup and
 * record path bounds-checks nargs against this before copying or comparing (E490). */
#define PROTO_IDEM_MAX_ARGS 5
/* True when `id` is cached under a different command — a collision that must be
 * rejected regardless of which command carries it. */
bool proto_id_collides(uint32_t id, uint8_t cmd);

/* Cached write-command admission helpers (all 14 MOUNT v3 writes are cached, PROTO01_COMMON
 * §4).  `proto_action_admit` emits the recorded complete response on replay, or
 * INVALID_REQUEST on a collision, and returns false in both cases; on a miss it returns true
 * and the caller executes, builds the complete response line and calls
 * `proto_action_finish` (which records and emits it). */
bool proto_action_admit(uint32_t cmd, uint32_t id, const double *args, uint8_t nargs);
void proto_action_finish(uint32_t cmd, uint32_t id, const double *args, uint8_t nargs,
                         const char *response_line);
/* Finish a cached write whose success/failure response carries only the result code. */
void proto_action_finish_result(uint32_t cmd, uint32_t id,
                                const double *args, uint8_t nargs,
                                MotorResultCode rc);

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

void proto_handle_caps(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_state(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_get(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_config_limits(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_slew_to(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_tracking_start(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_tracking_update(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_tracking_stop(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_slew_and_track(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_move_axis(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_move_axis_renew(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_pulse_guide(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_stop(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_set_home(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_park(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_unpark(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_reset(uint32_t id, const proto_csv_field_t *fields, int n);
