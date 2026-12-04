#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool usb_cdc_send(const uint8_t *data, size_t len);
