/* Proto — proto_session.c — boot identity, config revision, handshake gate and
 * action idempotency.
 *
 * `boot_id` is a random value drawn once per boot so the gateway can detect a
 * restart.  `config_rev` is persisted in NVS and bumped on every successful
 * CONFIG write (including UTC, unchanged from the JSON protocol).  The
 * idempotency ring remembers each ACTION request's (id, cmd, args) and its
 * result, so a retried request replays that result and a reused id with a
 * different command or arguments is rejected — never re-executed or confused
 * with an unrelated response.  The ring and the handshake gate are cleared on
 * disconnect.
 */
#include "proto_internal.h"

#include <stdio.h>

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"

#include "freertos/FreeRTOS.h"

static const char *TAG = "PROTO_SESSION";
static const char *NVS_NAMESPACE = "proto";
static const char *NVS_CFG_REV = "cfg_rev";

#define PROTO_SEEN_IDS 8

static uint32_t s_boot_id;
static uint32_t s_config_rev;
static bool s_handshake_done;

typedef struct {
    uint32_t id;
    uint8_t cmd;
    uint8_t nargs;
    double args[PROTO_IDEM_MAX_ARGS];
    char response[PROTO_RESPONSE_BUF_SIZE];  /* complete recorded response line */
} proto_seen_slot_t;

static proto_seen_slot_t s_seen[PROTO_SEEN_IDS];
static uint32_t s_seen_len;
static uint32_t s_seen_next;
static portMUX_TYPE s_seen_lock = portMUX_INITIALIZER_UNLOCKED;

void proto_session_init(void) {
    s_boot_id = esp_random();
    s_handshake_done = false;

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        uint32_t rev = 0;
        if (nvs_get_u32(handle, NVS_CFG_REV, &rev) == ESP_OK) {
            s_config_rev = rev;
        }
        nvs_close(handle);
    }

    ESP_LOGI(TAG, "boot_id=%lu config_rev=%lu",
             (unsigned long) s_boot_id, (unsigned long) s_config_rev);
}

uint32_t proto_boot_id(void) {
    return s_boot_id;
}

uint32_t proto_config_rev(void) {
    return s_config_rev;
}

void proto_config_rev_bump(void) {
    s_config_rev++;

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u32(handle, NVS_CFG_REV, s_config_rev);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

bool proto_session_handshake_done(void) {
    return s_handshake_done;
}

void proto_session_mark_handshake(void) {
    s_handshake_done = true;
}

void proto_session_invalidate(void) {
    s_handshake_done = false;
}

void proto_session_reset(void) {
    s_handshake_done = false;

    portENTER_CRITICAL(&s_seen_lock);
    s_seen_len = 0;
    s_seen_next = 0;
    portEXIT_CRITICAL(&s_seen_lock);
}

/* ── Idempotency ────────────────────────────────────────────────── */

static bool args_equal(const double *a, const double *b, uint8_t n) {
    for (uint8_t i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

proto_idem_result_t proto_action_lookup(uint32_t id, uint8_t cmd,
                                        const double *args, uint8_t nargs,
                                        const char **response_out) {
    if (id == 0 || nargs > PROTO_IDEM_MAX_ARGS) {
        return PROTO_IDEM_MISS;
    }

    portENTER_CRITICAL(&s_seen_lock);
    for (uint32_t i = 0; i < s_seen_len; i++) {
        if (s_seen[i].id == id) {
            if (s_seen[i].cmd == cmd && s_seen[i].nargs == nargs
                && args_equal(s_seen[i].args, args, nargs)) {
                if (response_out != NULL) {
                    *response_out = s_seen[i].response;
                }
                portEXIT_CRITICAL(&s_seen_lock);
                return PROTO_IDEM_REPLAY;
            }
            portEXIT_CRITICAL(&s_seen_lock);
            return PROTO_IDEM_COLLISION;
        }
    }
    portEXIT_CRITICAL(&s_seen_lock);
    return PROTO_IDEM_MISS;
}

bool proto_id_collides(uint32_t id, uint8_t cmd) {
    if (id == 0) {
        return false;
    }

    portENTER_CRITICAL(&s_seen_lock);
    for (uint32_t i = 0; i < s_seen_len; i++) {
        if (s_seen[i].id == id && s_seen[i].cmd != cmd) {
            portEXIT_CRITICAL(&s_seen_lock);
            return true;
        }
    }
    portEXIT_CRITICAL(&s_seen_lock);
    return false;
}

void proto_action_record(uint32_t id, uint8_t cmd,
                         const double *args, uint8_t nargs, const char *response) {
    if (id == 0 || nargs > PROTO_IDEM_MAX_ARGS) {
        return;
    }

    portENTER_CRITICAL(&s_seen_lock);

    /* Update an existing entry rather than duplicating it. */
    for (uint32_t i = 0; i < s_seen_len; i++) {
        if (s_seen[i].id == id) {
            s_seen[i].cmd = cmd;
            s_seen[i].nargs = nargs;
            for (uint8_t j = 0; j < nargs; j++) {
                s_seen[i].args[j] = args[j];
            }
            snprintf(s_seen[i].response, sizeof(s_seen[i].response), "%s", response);
            portEXIT_CRITICAL(&s_seen_lock);
            return;
        }
    }

    proto_seen_slot_t *slot = &s_seen[s_seen_next];
    slot->id = id;
    slot->cmd = cmd;
    slot->nargs = nargs;
    for (uint8_t j = 0; j < nargs; j++) {
        slot->args[j] = args[j];
    }
    snprintf(slot->response, sizeof(slot->response), "%s", response);
    s_seen_next = (s_seen_next + 1) % PROTO_SEEN_IDS;
    if (s_seen_len < PROTO_SEEN_IDS) {
        s_seen_len++;
    }

    portEXIT_CRITICAL(&s_seen_lock);
}
