/* TMC — tmc_get_intpol.c
 *
 * Read the interpolation-to-256 flag (CHOPCONF.INTPOL, bit 28) of one axis.  The
 * MSCNT probe records it so the electrical-position observations can be
 * interpreted with the effective MicroPlyer state.
 */

#include "tmc.h"
#include "tmc_internal.h"

#include "esp_err.h"

esp_err_t tmc2209_get_intpol(int axis, bool *out)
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

    uint32_t chopconf = 0;
    esp_err_t result = tmc_read_register(axis, TMC_REG_CHOPCONF, &chopconf);
    tmc_uart_unlock();

    if (result == ESP_OK) {
        *out = (chopconf & (1u << 28)) != 0;   /* CHOPCONF.INTPOL */
    }
    return result;
}
