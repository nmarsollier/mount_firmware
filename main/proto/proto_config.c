/* Proto — proto_config.c — CONFIG_GET/SITE/GUIDE/UTC.
 *
 * The site, guide rates and clock are written through explicit commands; each
 * validates its fields before applying and bumps the persisted config revision
 * on a successful write (UTC included, unchanged from the JSON protocol).
 */
#include "proto_internal.h"

#include <stdio.h>
#include <time.h>

/* Format the current system clock as UTC ISO 8601 ("2026-09-28T02:00:00Z"). */
static void format_utc_now(char *buf, size_t cap) {
    time_t now = time(NULL);
    struct tm tm = {0};
    gmtime_r(&now, &tm);
    strftime(buf, cap, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

/* Emit a success response whose single field is the current config revision. */
static void send_config_rev(uint8_t cmd, uint32_t id) {
    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", cmd, (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_u32(&w, proto_config_rev());
    proto_send_writer(&w);
}

void proto_handle_config_get(uint32_t id, const proto_csv_field_t *fields, int n) {
    (void) fields;
    if (n != 2) {
        proto_send_result(PROTO_CMD_CONFIG_GET, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MountSettings settings = mount_get_visible_status().settings;
    MotorsGuideRates rates = mount_get_guide_rates();
    char utc[32];
    format_utc_now(utc, sizeof(utc));

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CONFIG_GET,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_u32(&w, proto_config_rev());
    proto_csv_put_f32(&w, settings.lat, 6);
    proto_csv_put_f32(&w, settings.lon, 6);
    proto_csv_put_i32(&w, settings.elevation);
    proto_csv_put_f32(&w, rates.ra, 6);
    proto_csv_put_f32(&w, rates.dec, 6);
    proto_csv_put_text(&w, utc, PROTO_TEXT_MAX_UTC);

    proto_send_writer(&w);
}

void proto_handle_config_site(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 5) {
        proto_send_result(PROTO_CMD_CONFIG_SITE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    float lat = 0.0f;
    float lon = 0.0f;
    int32_t elevation = 0;
    if (!proto_csv_field_f32(&fields[2], &lat)
        || !proto_csv_field_f32(&fields[3], &lon)
        || !proto_csv_field_i32(&fields[4], &elevation)) {
        proto_send_result(PROTO_CMD_CONFIG_SITE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MountSettings settings = {
        .lat = lat,
        .lon = lon,
        .elevation = (int) elevation,
    };
    MountResult r = mount_settings_update(settings);
    if (!r.ok) {
        proto_send_result(PROTO_CMD_CONFIG_SITE, id, proto_mount_result_code(r.message));
        return;
    }
    proto_config_rev_bump();
    send_config_rev(PROTO_CMD_CONFIG_SITE, id);
}

void proto_handle_config_guide(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 4) {
        proto_send_result(PROTO_CMD_CONFIG_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    float ra = 0.0f;
    float dec = 0.0f;
    if (!proto_csv_field_f32(&fields[2], &ra)
        || !proto_csv_field_f32(&fields[3], &dec)) {
        proto_send_result(PROTO_CMD_CONFIG_GUIDE, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }
    if (!mount_guide_rate_is_valid(ra) || !mount_guide_rate_is_valid(dec)) {
        proto_send_result(PROTO_CMD_CONFIG_GUIDE, id, PROTO_RESULT_OUT_OF_RANGE);
        return;
    }
    if (!mount_set_guide_rates(ra, dec)) {
        proto_send_result(PROTO_CMD_CONFIG_GUIDE, id, PROTO_RESULT_GUIDE_RATE_TOO_HIGH);
        return;
    }
    proto_config_rev_bump();
    send_config_rev(PROTO_CMD_CONFIG_GUIDE, id);
}

void proto_handle_config_utc(uint32_t id, const proto_csv_field_t *fields, int n) {
    if (n != 3) {
        proto_send_result(PROTO_CMD_CONFIG_UTC, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    char utc[40];
    if (!proto_csv_decode_text(&fields[2], utc, sizeof(utc))) {
        proto_send_result(PROTO_CMD_CONFIG_UTC, id, PROTO_RESULT_INVALID_REQUEST);
        return;
    }

    MountResult r = mount_set_system_time(utc);
    if (!r.ok) {
        proto_send_result(PROTO_CMD_CONFIG_UTC, id, proto_mount_result_code(r.message));
        return;
    }
    proto_config_rev_bump();

    char now[32];
    format_utc_now(now, sizeof(now));

    char buf[PROTO_RESPONSE_BUF_SIZE];
    proto_csv_writer_t w;
    proto_csv_writer_init(&w, buf, sizeof(buf));
    proto_csv_writer_append(&w, "%u,%lu,%u", PROTO_CMD_CONFIG_UTC,
                            (unsigned long) id, PROTO_RESULT_OK);
    proto_csv_put_text(&w, now, PROTO_TEXT_MAX_UTC);
    proto_send_writer(&w);
}
