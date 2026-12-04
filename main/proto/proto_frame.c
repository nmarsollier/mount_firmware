/* Proto — proto_frame.c — CSV line framing over the CDC byte stream.
 *
 * The frame parser assembles LF-terminated lines incrementally (a USB read is
 * never a message boundary), drops CR immediately before LF, and delivers the
 * buffered prefix of a failed line so the dispatcher can still correlate by
 * cmd/id before discarding the rest.  A partial line idle past
 * PROTO_RX_STUCK_US is abandoned so its continuation is never read as a new
 * command.  No new tasks: this runs in the existing CDC RX callback.
 */
#include "proto_internal.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "usb_cdc.h"

static const char *TAG = "PROTO_FRAME";

/* Drop a partial line that fails to complete within this window. */
#define PROTO_RX_STUCK_US 1000000

static proto_line_parser_t s_parser;
static int64_t s_progress_us;

/* Called by proto_line_feed for each complete or failed line. */
static void proto_on_line(const char *line, bool valid) {
    if (valid) {
        proto_dispatch_line(line);
    } else {
        proto_dispatch_malformed(line);
    }
}

void proto_feed(const uint8_t *data, size_t len) {
    /* A partial line idle past the window is stuck — abandon it so the rest of
     * it is discarded up to the next LF, never interpreted as a new command. */
    if (s_parser.len > 0
        && (esp_timer_get_time() - s_progress_us) > PROTO_RX_STUCK_US) {
        proto_line_abandon(&s_parser);
    }
    s_progress_us = esp_timer_get_time();

    proto_line_feed(&s_parser, data, len, proto_on_line);
}

/* Drop any half-received line.  Called on host reconnect so a line split across
 * the old and new sessions cannot be completed by the new bytes. */
void proto_frame_reset(void) {
    proto_line_reset(&s_parser);
}

void proto_send_line(const char *line) {
    if (line == NULL) {
        return;
    }
    size_t len = strlen(line);
    if (len == 0 || len > PROTO_MAX_LINE) {
        ESP_LOGW(TAG, "refusing to send %u-byte line", (unsigned) len);
        return;
    }

    char buf[PROTO_MAX_LINE + 2];
    memcpy(buf, line, len);
    buf[len] = '\n';
    if (!usb_cdc_send((const uint8_t *) buf, len + 1)) {
        ESP_LOGW(TAG, "failed to queue %u-byte line", (unsigned) (len + 1));
    }
}

void proto_send_result(uint32_t cmd, uint32_t id, uint8_t result) {
    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%lu,%lu,%u",
                            (unsigned long) cmd, (unsigned long) id,
                            (unsigned) result);
    proto_send_writer(&w);
}

void proto_send_writer(proto_csv_writer_t *w) {
    if (w->overflow) {
        ESP_LOGW(TAG, "refusing to send an over-long response");
        return;
    }
    proto_send_line(w->buf);
}
