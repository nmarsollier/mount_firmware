/* Step-check - stepcheck_sample.c
 *
 * Build the protocol-facing diagnostic snapshot from the internal per-axis state.
 * Only raw counters are exposed: the valid-period accumulators (expected / emitted_valid /
 * detected_valid) for the coherent A−C / B−A / B−C evaluations, and the absolute totals
 * (emitted_total / detected_total) for the permanent all-modes emission check.  The mathematical
 * counters (expected/emitted) are always present; the detected counters are present only when the
 * PCNT physical detection is available, otherwise they carry the sentinel −1 (never emitted's
 * value).  The host derives every frequency and relative error from these raw counters.
 */

#include "stepcheck_internal.h"

static void stepcheck_fill_axis(const stepcheck_axis_t *ax,
                                stepcheck_axis_sample_t *out) {
    out->valid = ax->valid;
    out->elapsed_us = (uint64_t) ax->elapsed_us;
    out->expected = ax->expected;
    out->emitted_valid = ax->emitted_valid;
    out->emitted_total = (int64_t) ax->emitted_total;
    if (stepcheck_pcnt_available) {
        out->detected_valid = ax->detected_valid;
        out->detected_total = (int64_t) ax->detected_total;
    } else {
        out->detected_valid = -1;   /* sentinel: detection unavailable */
        out->detected_total = -1;
    }
}

bool stepcheck_sample(stepcheck_sample_t *out) {
    if (out == NULL) {
        return false;
    }

    out->available = stepcheck_pcnt_available;
    out->axis[AXIS_RA] = (stepcheck_axis_sample_t){0};
    out->axis[AXIS_DEC] = (stepcheck_axis_sample_t){0};

    if (!stepcheck_running) {
        return false;   /* zeros + available == false */
    }

    portENTER_CRITICAL(&stepcheck_lock);
    stepcheck_fill_axis(&stepcheck_axes[AXIS_RA], &out->axis[AXIS_RA]);
    stepcheck_fill_axis(&stepcheck_axes[AXIS_DEC], &out->axis[AXIS_DEC]);
    portEXIT_CRITICAL(&stepcheck_lock);
    return true;
}
