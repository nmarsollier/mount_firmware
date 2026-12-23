#pragma once
/* Shared state between the host mocks (gpio, generator) and the test API. */
#include <stdint.h>
#include <stdbool.h>

/* DIR GPIO level for each axis, as last written by gpio_set_level.
 * Index 0 = RA, index 1 = DEC (from the profile's DIR GPIOs). */
extern int host_dir_level[2];

/* Synchronized DIR accessors (host_gpio.c). */
int  host_dir_level_read(int axis);
void host_dir_level_set(int axis, int level);

/* One observed STEP pulse (a rising edge on the axis's STEP GPIO). */
typedef struct {
    int axis;              /* 0 = RA, 1 = DEC */
    int64_t t_us;          /* esp_timer_get_time() at the rising edge */
    int dir_gpio;          /* DIR GPIO level at emission time */
} host_step_t;

/* Recorded STEP pulses (thread-safe; written by the generator "ISR"). */
int host_step_count(void);
void host_step_get(int index, host_step_t *out);
void host_step_clear(void);

/* Per-axis STEP rising-edge count (the PCNT mock's counter B source). */
int host_step_count_axis(int axis);

/* TMC stub reset (tmc_stubs.c): reset the cached resolution/chopper mode and
 * fault-injection flags to the post-init canonical defaults. */
void host_tmc_reset(void);
