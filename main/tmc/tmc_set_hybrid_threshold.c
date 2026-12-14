/* TMC — tmc_set_hybrid_threshold.c
 *
 * Purpose: set the hybrid chopper threshold (TPWMTHRS) on both drivers.  TPWMTHRS
 * is a write-only register, so acceptance is verified through the IFCNT mechanism
 * (each valid write increments IFCNT), not a read-back.
 */

#include "tmc.h"
#include "tmc_internal.h"

#include "esp_err.h"
#include "esp_log.h"

static const char *TAG = "TMC_SET_HYBRID_THRESHOLD";

/* TPWMTHRS is a 20-bit register. */
#define TMC_TPWMTHRS_MASK 0xFFFFFu

esp_err_t tmc2209_set_hybrid_threshold(uint32_t tpwmthrs)
{
    if (tpwmthrs > TMC_TPWMTHRS_MASK) {
        ESP_LOGE(TAG, "hybrid threshold %lu out of 20-bit range", (unsigned long) tpwmthrs);
        return ESP_ERR_INVALID_ARG;
    }

    if (tmc_uart_lock() != ESP_OK) {
        return ESP_FAIL;
    }

    esp_err_t result = ESP_OK;
    for (size_t i = 0; i < TMC_AXIS_COUNT; i++) {
        if (!tmc_uart_ok[i]) {
            result = ESP_FAIL;
            break;
        }
        if (tmc_write_only_verified(i, TMC_REG_TPWMTHRS, tpwmthrs) != ESP_OK) {
            result = ESP_FAIL;
            break;
        }
    }

    if (result == ESP_OK) {
        tmc_hybrid_threshold = tpwmthrs;
        ESP_LOGI(TAG, "hybrid threshold set to %lu on both axes", (unsigned long) tpwmthrs);
    } else {
        ESP_LOGE(TAG, "hybrid threshold write to %lu failed — not trusted",
                 (unsigned long) tpwmthrs);
        tmc_hybrid_threshold = 0;
    }

    tmc_uart_unlock();
    return result;
}
