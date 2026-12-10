/* Motors - motors_control.c
 *
 * Package-wide mechanical operation serialization.
 *
 * The control mutex serialises complete control operations (STOP/PARK/limits)
 * against each other, so one operation cannot reopen admission while another is
 * still finalising.  A FreeRTOS mutex (not a spinlock): held across the bounded
 * rest-wait, never across UART/NVS.
 */
#include "motors_internal.h"

#include "freertos/semphr.h"

/* The single control mutex, private to this translation unit. */
static SemaphoreHandle_t s_control_mutex = NULL;

/* Create the control mutex once. */
esp_err_t motors_control_init(void) {
    if (s_control_mutex == NULL) {
        s_control_mutex = xSemaphoreCreateMutex();
        if (s_control_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

/* Acquire the control mutex. */
bool motors_control_lock(void) {
    return (s_control_mutex != NULL)
           && (xSemaphoreTake(s_control_mutex, portMAX_DELAY) == pdTRUE);
}

/* Release the control mutex. */
void motors_control_unlock(void) {
    if (s_control_mutex != NULL) {
        xSemaphoreGive(s_control_mutex);
    }
}
