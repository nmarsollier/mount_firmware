/* Host — virtual monotonic clock + delay + error-name stubs.
 *
 * esp_timer_get_time() returns a virtual clock advanced by the gptimer mock (see
 * host_gptimer.c) by the configured GPTimer alarm period per ISR callback.  The clock is
 * a count of timer ticks (1/resolution_hz seconds) so fractional microsecond periods
 * (12.5 us at 80 kHz) are exact and never accumulate rounding drift.  Reads and updates
 * are lock-free atomics: the gptimer thread advances it while the ISR and the
 * coordinator/test threads read it concurrently.
 */
#include <stdint.h>
#include <stdatomic.h>
#include <unistd.h>

#include "esp_err.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

static _Atomic uint64_t s_virtual_ticks = 0;
static _Atomic uint32_t s_resolution_hz = 1;   /* placeholder until the timer is created */

void host_time_set_resolution(uint32_t resolution_hz) {
    atomic_store_explicit(&s_resolution_hz, resolution_hz, memory_order_relaxed);
}

void host_time_advance_ticks(uint64_t ticks) {
    atomic_fetch_add_explicit(&s_virtual_ticks, ticks, memory_order_relaxed);
}

void host_time_advance_us(uint64_t us) {
    uint32_t res = atomic_load_explicit(&s_resolution_hz, memory_order_relaxed);
    if (res == 0) {
        res = 1;
    }
    /* us -> ticks without overflowing the uint64 multiply. */
    uint64_t ticks = us / 1000000ull * res + (us % 1000000ull) * res / 1000000ull;
    host_time_advance_ticks(ticks);
}

int64_t esp_timer_get_time(void) {
    uint64_t ticks = atomic_load_explicit(&s_virtual_ticks, memory_order_relaxed);
    uint32_t res = atomic_load_explicit(&s_resolution_hz, memory_order_relaxed);
    if (res == 0) {
        res = 1;
    }
    /* ticks / res * 1e6 + (ticks % res) * 1e6 / res == ticks * 1e6 / res, computed
     * without overflowing the uint64 multiplication. */
    return (int64_t)(ticks / res * 1000000ull + (ticks % res) * 1000000ull / res);
}

void esp_rom_delay_us(uint32_t us) {
    usleep(us);
}

const char *esp_err_to_name(esp_err_t err) {
    switch (err) {
        case ESP_OK:                 return "ESP_OK";
        case ESP_FAIL:               return "ESP_FAIL";
        case ESP_ERR_NO_MEM:         return "ESP_ERR_NO_MEM";
        case ESP_ERR_INVALID_ARG:    return "ESP_ERR_INVALID_ARG";
        case ESP_ERR_INVALID_STATE:  return "ESP_ERR_INVALID_STATE";
        case ESP_ERR_TIMEOUT:        return "ESP_ERR_TIMEOUT";
        default:                     return "ESP_ERR_OTHER";
    }
}
