#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Pure CSV field parsing, response serialization and the stable wire constants
 * (PROTO01 §4–§8).  No ESP-IDF, no mount/motors: these are the grammar
 * primitives the dispatcher and handlers compose, and the unit tests exercise
 * directly on the host.
 */

/* Wire protocol version (CSV). */
#define PROTO_VERSION 2

/* Stable command ids (§5). */
#define PROTO_CMD_HANDSHAKE      0
#define PROTO_CMD_CAPABILITIES   1
#define PROTO_CMD_STATE          2
#define PROTO_CMD_CONFIG_GET     3
#define PROTO_CMD_CONFIG_SITE    4
#define PROTO_CMD_CONFIG_GUIDE   5
#define PROTO_CMD_CONFIG_UTC     6
#define PROTO_CMD_TRACKING       7
#define PROTO_CMD_MOVE_AXIS      8
#define PROTO_CMD_MOVE_AXIS_BOTH 9
#define PROTO_CMD_STOP           10
#define PROTO_CMD_GOTO           11
#define PROTO_CMD_GUIDE          12
#define PROTO_CMD_HOME           13
#define PROTO_CMD_PARK           14
#define PROTO_CMD_UNPARK         15
#define PROTO_CMD_SYNC           16
#define PROTO_CMD_RESET          17
#define PROTO_CMD_MOVE           18
#define PROTO_CMD_LIMITS         19
#define PROTO_CMD_QUERY_SIDE     20

/* Stable result codes (§8). */
#define PROTO_RESULT_OK                       0
#define PROTO_RESULT_INVALID_REQUEST          1
#define PROTO_RESULT_HANDSHAKE_REQUIRED       2
#define PROTO_RESULT_INCOMPATIBLE_PROTOCOL    3
#define PROTO_RESULT_TIME_NOT_SYNCED          10
#define PROTO_RESULT_TARGET_UNREACHABLE       11
#define PROTO_RESULT_MERIDIAN_FLIP_UNSUPPORTED 12
#define PROTO_RESULT_ERROR_STATE              13
#define PROTO_RESULT_NOT_READY                14
#define PROTO_RESULT_GUIDE_RATE_ZERO          15
#define PROTO_RESULT_DURATION_OUT_OF_RANGE    16
#define PROTO_RESULT_DEGREES_ZERO             17
#define PROTO_RESULT_OUT_OF_RANGE             18
#define PROTO_RESULT_PARKED                   19
#define PROTO_RESULT_BUSY                     20
#define PROTO_RESULT_INVALID_AXIS             21
#define PROTO_RESULT_SYNC_UNSUPPORTED         22
#define PROTO_RESULT_GUIDE_RATE_TOO_HIGH      23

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

/* Map an internal MountResult error message to a stable wire result code.
 * `message` may be NULL (treated as an unrecoverable error). */
uint8_t proto_mount_result_code(const char *message);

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
void proto_csv_put_u64(proto_csv_writer_t *w, uint64_t v);
void proto_csv_put_i64(proto_csv_writer_t *w, int64_t v);
void proto_csv_put_i32(proto_csv_writer_t *w, int32_t v);
void proto_csv_put_f32(proto_csv_writer_t *w, float v, int decimals);
void proto_csv_put_enum(proto_csv_writer_t *w, int v);
void proto_csv_put_bool(proto_csv_writer_t *w, bool v);
/* Append a text field (comma-prefixed).  The value is validated (UTF-8, no
 * control bytes, decoded length within `max_decoded`) and percent-encodes the
 * reserved bytes.  On violation the writer is marked over-long and the response
 * is refused. */
void proto_csv_put_text(proto_csv_writer_t *w, const char *s, size_t max_decoded);
