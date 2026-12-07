#pragma once
#include <stdint.h>
/* Monotonic microsecond clock.
 *
 * Host: a virtual simulated clock advanced by the gptimer mock in lockstep with the
 * configured GPTimer alarm period.  This decouples the production emission timing from
 * accidental OS scheduling delays, so a slow host scheduler does not raise
 * GEN_FAULT_EMISSION_DELAY.  The clock is integer timer ticks (1/resolution_hz seconds),
 * so fractional microsecond periods are exact with no cumulative rounding drift. */
int64_t esp_timer_get_time(void);

/* Host-only virtual-clock control (not part of the ESP-IDF API).
 *
 * - host_time_set_resolution: called once by gptimer_new_timer with config->resolution_hz.
 * - host_time_advance_ticks:  called per ISR by the gptimer mock with the alarm_count.
 * - host_time_advance_us:     test-only fast-forward, used to inject a deterministic
 *                             emission delay (E448). */
void host_time_set_resolution(uint32_t resolution_hz);
void host_time_advance_ticks(uint64_t ticks);
void host_time_advance_us(uint64_t us);
