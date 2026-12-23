#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "motors.h"

/* ── Wire constants and pure CSV grammar (PROTO01 §4–§8) ─────────────
 *
 * The grammar primitives below are pure (no ESP-IDF calls): the dispatcher and
 * handlers compose them, and the unit tests exercise them directly on the host. */

/* Wire protocol version (CSV). MOUNT v6 (MA10 CP4): the Fine/High architecture is exposed — CAPS
 * reports the effective Fine/High velocity and resolution capabilities and the derived symmetric
 * acceleration; STATE reports the selected startup policy, active configuration, limited target and
 * instantaneous executed velocity; and a new SELECT_CONFIG command sets the startup policy.  The
 * v5→v6 change is a breaking revision: the handshake rejects an incompatible version with
 * INCOMPATIBLE_PROTOCOL.
 *
 * PCNT01 adds an additive read-only STEP_CHECK command (id 19) without a version bump: it is
 * non-breaking (an older client never sends id 19; a newer client discovers availability from the
 * command's `available` field, treating an old firmware's INVALID_REQUEST as "not available"). */
#define PROTO_VERSION 6

/* Stable command ids (MOUNT v4, ASTRO01_AUDIT.md I.2).  id 6 is the unified TRACKING; id 7 is
 * retired (unassigned). */
#define PROTO_CMD_HANDSHAKE         0
#define PROTO_CMD_CAPS              1
#define PROTO_CMD_STATE             2
#define PROTO_CMD_CONFIG_GET        3
#define PROTO_CMD_CONFIG_LIMITS     4
#define PROTO_CMD_SLEW_TO           5
#define PROTO_CMD_TRACKING          6
#define PROTO_CMD_TRACKING_STOP     8
#define PROTO_CMD_SLEW_AND_TRACK    9
#define PROTO_CMD_MOVE_AXIS         10
#define PROTO_CMD_MOVE_AXIS_RENEW   11
#define PROTO_CMD_PULSE_GUIDE       12
#define PROTO_CMD_STOP              13
#define PROTO_CMD_SET_HOME          14
#define PROTO_CMD_PARK              15
#define PROTO_CMD_UNPARK            16
#define PROTO_CMD_RESET             17
#define PROTO_CMD_SELECT_CONFIG     18
#define PROTO_CMD_STEP_CHECK        19

/* Stable result codes (MOUNT v4, ASTRO01_AUDIT.md I.5). */
#define PROTO_RESULT_OK                    0
#define PROTO_RESULT_INVALID_REQUEST       1
#define PROTO_RESULT_HANDSHAKE_REQUIRED    2
#define PROTO_RESULT_INCOMPATIBLE_PROTOCOL 3
#define PROTO_RESULT_INTERNAL              4
#define PROTO_RESULT_OUT_OF_RANGE          10
#define PROTO_RESULT_INVALID_STATE         11
#define PROTO_RESULT_POSITION_UNCERTAIN    12
#define PROTO_RESULT_INVALID_AUTHORIZATION 13

#define PROTO_CSV_MAX_FIELDS 8

/* Field-specific decoded text bounds (§9).  Enforced by both the encoder (a
 * value longer than its bound refuses the response) and the decoder (the decode
 * buffer is sized to the bound). */
#define PROTO_TEXT_MAX_NAME             16
#define PROTO_TEXT_MAX_DEVICE_ID        16
#define PROTO_TEXT_MAX_FIRMWARE_VERSION 32
#define PROTO_TEXT_MAX_UTC              40

typedef struct {
    const char *start;
    size_t len;
} proto_csv_field_t;

/* Split a line into comma-separated fields.  Returns the field count, or -1
 * when the line is malformed (empty field, leading/trailing comma, too many). */
int proto_csv_split(const char *line, proto_csv_field_t *fields, size_t max);

/*
 * Strict numeric field parsers.  Each returns false (and writes nothing) on a
 * malformed, out-of-range, non-finite or overflow value.  Grammar per §10.2:
 * unsigned `[0-9]+`, signed `-?[0-9]+`, float `-?[0-9]+(\.[0-9]+)?` (no `+`,
 * no exponent).  Leading zeros are permitted.
 */
bool proto_csv_field_u32(const proto_csv_field_t *f, uint32_t *out);
bool proto_csv_field_u64(const proto_csv_field_t *f, uint64_t *out);
bool proto_csv_field_i64(const proto_csv_field_t *f, int64_t *out);
bool proto_csv_field_i32(const proto_csv_field_t *f, int32_t *out);
bool proto_csv_field_f32(const proto_csv_field_t *f, float *out);

/* Percent-decode a text field into `out` (NUL-terminated).  Only the four
 * reserved escapes (%2C %25 %0A %0D) are accepted; any other escape, an
 * embedded NUL, or a decoded length that does not fit `cap` is rejected. */
bool proto_csv_decode_text(const proto_csv_field_t *f, char *out, size_t cap);

/* Bounded response writer — snprintf-based with truncation detection. */
typedef struct {
    char *buf;
    size_t cap;   /* buffer size including the terminating NUL */
    size_t len;   /* bytes written so far, excluding NUL */
    bool overflow;
} proto_csv_writer_t;

void proto_csv_writer_init(proto_csv_writer_t *w, char *buf, size_t cap);

/* Append formatted text.  Sets `overflow` (and stops writing) on truncation. */
void proto_csv_writer_append(proto_csv_writer_t *w, const char *fmt, ...);

/* Append typed fields, each prefixed with a comma when not the first field. */
void proto_csv_put_u32(proto_csv_writer_t *w, uint32_t v);
void proto_csv_put_i64(proto_csv_writer_t *w, int64_t v);
void proto_csv_put_f32(proto_csv_writer_t *w, float v, int decimals);
void proto_csv_put_enum(proto_csv_writer_t *w, int v);
void proto_csv_put_bool(proto_csv_writer_t *w, bool v);
/* Append a text field (comma-prefixed).  The value is validated (UTF-8, no
 * control bytes, decoded length within `max_decoded`) and percent-encodes the
 * reserved bytes.  On violation the writer is marked over-long and the response
 * is refused. */
void proto_csv_put_text(proto_csv_writer_t *w, const char *s, size_t max_decoded);

/* ── CSV line framing ────────────────────────────────────────────────
 *
 * Assembles LF-terminated lines from a raw byte stream.
 *
 * Pure (no ESP-IDF, no hardware): the CDC RX task feeds bytes here and the
 * caller receives complete lines.  A USB read is never a message boundary.
 *
 * Rules (PROTO01 §10.1): a line ends with LF; CR immediately before LF is
 * discarded (CRLF); any other CR, an embedded NUL, or a line longer than
 * PROTO_MAX_LINE is a framing error.  On such an error the buffered prefix is
 * still delivered (marked invalid) so the dispatcher can recover the command/id
 * for correlation, and the rest of the line is discarded up to the next LF. */

/* Maximum payload bytes in one line, excluding CR, LF and the terminating NUL. */
#define PROTO_MAX_LINE 512

/* Framing outcome for one feed call. */
typedef enum {
    PROTO_LINE_OK = 0,        /* no error this feed (lines may have been emitted) */
    PROTO_LINE_OVERSIZE,      /* a line exceeded PROTO_MAX_LINE (discarded to LF) */
    PROTO_LINE_EMBEDDED_NUL,  /* a NUL byte appeared before LF */
    PROTO_LINE_BAD_CR,        /* a CR not immediately followed by LF */
} proto_line_result_t;

typedef struct {
    char buf[PROTO_MAX_LINE + 1];
    size_t len;
    bool saw_cr;     /* last accepted byte was CR (awaiting LF) */
    bool skipping;   /* discarding a rejected line until the next LF */
} proto_line_parser_t;

/*
 * Callback invoked with each emitted line (NUL-terminated).  `valid` is true for
 * a complete LF-terminated line and false for the buffered prefix of a line that
 * failed framing (NUL / bad CR / over-long), still delivered for correlation.
 */
typedef void (*proto_line_emit_fn)(const char *line, bool valid);

void proto_line_reset(proto_line_parser_t *p);

/*
 * Feed received bytes.  Emits every complete or failed line through `emit`.
 * Returns the first framing error seen in this call (or OK).
 */
proto_line_result_t proto_line_feed(proto_line_parser_t *p,
                                    const uint8_t *data, size_t len,
                                    proto_line_emit_fn emit);

/*
 * Abandon the partial line currently buffered: discard its remainder up to and
 * including the next LF without emitting it.  Used by the idle-timeout path so
 * the continuation of a stuck line is never interpreted as a new command.
 */
void proto_line_abandon(proto_line_parser_t *p);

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

/* Map an internal MotorResultCode to the stable MOUNT v4 wire result code.  The internal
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
/* Maximum cached write-command argument count (SLEW_AND_TRACK carries 4).  Every lookup and
 * record path bounds-checks nargs against this before copying or comparing (E490). */
#define PROTO_IDEM_MAX_ARGS 4
/* True when `id` is cached under a different command — a collision that must be
 * rejected regardless of which command carries it. */
bool proto_id_collides(uint32_t id, uint8_t cmd);

/* Cached write-command admission helpers (all 13 MOUNT v4 writes are cached, PROTO01_COMMON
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
void proto_handle_tracking(uint32_t id, const proto_csv_field_t *fields, int n);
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
void proto_handle_select_config(uint32_t id, const proto_csv_field_t *fields, int n);
void proto_handle_step_check(uint32_t id, const proto_csv_field_t *fields, int n);
