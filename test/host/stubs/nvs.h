/* nvs.h — host no-op stub for the ESP-IDF NVS flash store.
 *
 * The host harness has no FLASH; limits always fall back to the profile defaults.
 * `nvs_open` reports ESP_ERR_NVS_NOT_FOUND so the production `motors_limits_load`
 * uses the factory defaults and `motors_limits_save` is a no-op, while the real
 * production conversion/validation logic still runs.
 */
#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef uint32_t nvs_handle_t;

#define NVS_READONLY  1
#define NVS_READWRITE 2

static inline esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *out_handle) {
    (void) name;
    (void) mode;
    if (out_handle != NULL) {
        *out_handle = 0;
    }
    return ESP_ERR_NVS_NOT_FOUND;   /* no storage */
}

static inline esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out) {
    (void) handle;
    (void) key;
    (void) out;
    return ESP_ERR_NVS_NOT_FOUND;
}

static inline esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
    (void) handle;
    (void) key;
    (void) value;
    return ESP_OK;
}

static inline esp_err_t nvs_commit(nvs_handle_t handle) {
    (void) handle;
    return ESP_OK;
}

static inline void nvs_close(nvs_handle_t handle) {
    (void) handle;
}
