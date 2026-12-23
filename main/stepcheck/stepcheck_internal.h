#pragma once

#include "stepcheck.h"

#include "motors.h"
#include "profiles.h"

#include "freertos/FreeRTOS.h"

/* Constant-velocity / settled-velocity epsilon (deg/s): below any meaningful
 * commanded change (guide/manual offsets are >= 1e-3) yet well above float noise
 * around the ~1e-2 .. 1e-5 deg/s tracking rates. */
#define STEPCHECK_VELOCITY_EPSILON_DPS 1e-6

/* Per-axis diagnostic state, owned by the 1 Hz tick and guarded by the module
 * spinlock (stepcheck_lock). */
typedef struct {
    /* Absolute cumulative counters (never reset; advance in every motion mode). */
    uint32_t emitted_raw;       /* last raw 32-bit generator counter A           */
    uint64_t emitted_total;     /* A: cumulative emitted physical pulses         */
    uint32_t detected_raw;      /* last raw 32-bit PCNT counter B                */
    uint64_t detected_total;    /* B: cumulative detected physical pulses        */

    /* Valid-period accumulators (advance only during Fine constant velocity). */
    double   expected;          /* C: fractional expected physical pulses        */
    int64_t  emitted_valid;     /* emitted pulses over valid periods (A)         */
    int64_t  detected_valid;    /* detected pulses over valid periods (B)        */
    int64_t  elapsed_us;        /* valid measuring elapsed                       */

    /* Current validity, its baseline, and the motors measurement epoch last seen. */
    stepcheck_valid_t valid;    /* NONE / MEASURING / INVALIDATED                */
    double   velocity_dps;      /* commanded velocity baseline                   */
    int      dir;               /* direction baseline (+1 / -1)                  */
    uint32_t epoch;             /* motors measurement epoch at the last tick      */
} stepcheck_axis_t;

/* Module-global state. */
extern stepcheck_axis_t stepcheck_axes[2];
extern bool stepcheck_running;          /* set once init succeeds (all profiles)      */
extern bool stepcheck_pcnt_available;   /* PCNT detection present (per profile)       */
extern int64_t stepcheck_last_tick_us;  /* monotonic µs of the previous tick           */
extern portMUX_TYPE stepcheck_lock;     /* guards the per-axis state                   */

/* ── Pure math (stepcheck_expect.c, no ESP-IDF calls) ─────────────────── */

/* Unsigned modular difference cur - prev, wrap-correct over uint32_t. */
uint32_t stepcheck_u32_delta(uint32_t prev, uint32_t cur);

/* Expected STEP frequency (Hz) for a commanded axis velocity.  Reuses the
 * pulse-budget identity f_step = |v|·gear_ratio·mres / full_step_deg, independent
 * of the generator's accumulators. */
double stepcheck_expected_hz(double velocity_dps, uint16_t mres,
                             double gear_ratio, double full_step_deg);

/* True when an axis is in a valid constant-velocity Fine measuring state.
 * `active_config` uses the motors_state_snapshot_t encoding (0 Fine / 1 High /
 * 2 none); a valid state is TRACKING + Fine + no timed/manual correction + a
 * nonzero target settled to the instantaneous executed velocity. */
bool stepcheck_measure_condition(MotorsStatus status, int active_config,
                                 bool guide_active, bool move_axis_active,
                                 double target_dps, double exec_dps,
                                 double velocity_epsilon);

/* ── PCNT hardware (stepcheck_pcnt.c) ─────────────────────────────────── */

/* Configure the two PCNT units and their feedback GPIOs (GPIO41 RA / GPIO42 DEC).
 * The counter counts rising edges only; the hardware resets to zero at the high/low
 * limit, and the native accum_count mechanism (with watch points on the limits) extends
 * the read to a 32-bit accumulated count.  Returns ESP_OK, or an error that leaves the
 * diagnostic disabled. */
esp_err_t stepcheck_pcnt_init(void);

/* Read one axis's accumulated PCNT count (32-bit, overflow-extended). */
esp_err_t stepcheck_pcnt_read(int axis, int *out);
