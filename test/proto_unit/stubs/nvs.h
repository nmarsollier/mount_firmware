#pragma once

#include <stdint.h>

typedef uint32_t nvs_handle_t;

#define NVS_READONLY  0
#define NVS_READWRITE 1

int nvs_open(const char *name, int mode, nvs_handle_t *out);
int nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out);
int nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value);
int nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);
