/* TMC — tmc_get_mscnt.c
 *
 * Read the microstep counter (MSCNT, 10-bit, 0..1023) of one axis.  The counter
 * indexes the driver's electrical sine table and is used to observe the
 * electrical position across MRES transitions.  It is a read-only register, so
 * no write-back verification is needed.
 */

#include "tmc.h"
#include "tmc_internal.h"

#include "esp_err.h"

esp_err_t tmc2209_get_mscnt(int axis, uint32_t *out)
{
    if (axis < 0 || axis >= TMC_AXIS_COUNT || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!tmc_uart_ok[axis]) {
        return ESP_FAIL;
    }

    if (tmc_uart_lock() != ESP_OK) {
        return ESP_FAIL;
    }

    uint32_t value = 0;
    esp_err_t result = tmc_read_register(axis, TMC_REG_MSCNT, &value);
    tmc_uart_unlock();

    if (result == ESP_OK) {
        *out = value & 0x3FFu;   /* MSCNT is bits [9:0] */
    }
    return result;
}
