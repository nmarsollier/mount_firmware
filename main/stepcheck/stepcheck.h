/* Step-check — stepcheck.h
 *
 * PCNT01 diagnostic: an independent, read-only verification of the STEP pulse
 * stream.  The ESP32-S3 PCNT peripheral counts the rising edges fed back from the
 * STEP outputs over external wires (one PCNT unit per axis), and this module
 * cross-checks three references per axis — expected (from the commanded velocity),
 * emitted (from the generator's executed counter) and detected (PCNT) — so a host
 * can observe calculation errors, timing differences and physical emission
 * discrepancies.
 *
 * The diagnostic never alters velocity, corrects position, stops the mount or
 * disturbs STEP timing: it only samples counters at ~1 Hz and reports.  It is
 * enabled per profile (H300 only today).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Measurement-validity state of one axis's evaluation window. */
typedef enum {
    STEPCHECK_VALID_NONE = 0,        /* not measuring (disabled / no motion)   */
    STEPCHECK_VALID_MEASURING = 1,   /* valid constant-velocity Fine window    */
    STEPCHECK_VALID_INVALIDATED = 2, /* a measurement condition changed mid-run */
} stepcheck_valid_t;

/*
 * Coherent per-axis diagnostic sample — raw counters only, no derived data.
 *
 * `expected`, `emitted_valid` and `detected_valid` are all accumulated over the SAME valid
 * measuring periods (Fine constant-velocity only), so the host can compute coherent evaluations:
 * A−C (`emitted_valid − expected`, generation error), B−A (`detected_valid − emitted_valid`,
 * emission error over the window) and B−C (`detected_valid − expected`, total error).  `expected`
 * is fractional.  `emitted_total` and `detected_total` are the absolute counters over EVERY motion
 * mode (never reset), so the host can compute the permanent physical-emission discrepancy B−A in
 * any mode.  The host derives every frequency and relative error from these raw counters.
 */
typedef struct {
    stepcheck_valid_t valid;   /* current window validity                        */
    uint64_t elapsed_us;       /* monotonic µs of valid measuring time           */
    double   expected;         /* fractional expected physical pulses (C)        */
    int64_t  emitted_valid;    /* emitted pulses over valid periods (A)          */
    int64_t  detected_valid;   /* detected pulses over valid periods (B)         */
    int64_t  emitted_total;    /* absolute emitted pulses, every mode (A)        */
    int64_t  detected_total;   /* absolute detected pulses, every mode (B)       */
} stepcheck_axis_sample_t;

typedef struct {
    bool available;               /* PCNT physical detection available (detected valid)  */
    stepcheck_axis_sample_t axis[2];   /* indexed by AxisId (RA, DEC)                    */
} stepcheck_sample_t;

/* True when the PCNT physical detection is available (the profile enables the feedback bridge
 * and PCNT init succeeded).  The mathematical reference (expected/emitted) is always present
 * once the module is initialised, regardless of this. */
bool stepcheck_available(void);

/*
 * Initialize the PCNT units, the feedback GPIOs and the module state.  A no-op
 * (returns ESP_OK, leaving the diagnostic unavailable) when the profile disables
 * it.  A failure leaves the module unavailable but never faults the mount — the
 * diagnostic is non-essential.
 */
esp_err_t stepcheck_init(void);

/*
 * One ~1 Hz evaluation tick, driven by the runtime loop.  Samples the motors
 * snapshot and the PCNT counters, reconstructs the emitted/detected deltas, and
 * updates the validity windows and session accumulators.  A cheap no-op when
 * disabled.
 */
void stepcheck_tick(void);

/* Capture the current diagnostic snapshot.  Returns false when the internal
 * state cannot be captured coherently or the diagnostic is unavailable. */
bool stepcheck_sample(stepcheck_sample_t *out);
