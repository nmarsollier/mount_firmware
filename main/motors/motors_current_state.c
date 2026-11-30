/* Motors - motors_current_state.c
 *
 * Coherent snapshot of the motors state, and degree-format accessors for
 * external consumers.
 *
 * The step generator is the sole authority over the executed position and the
 * guide activity.  The snapshot reads both axes together and derives position
 * and guiding on demand — there is no periodic copy of those fields.
 */
#include "motors.h"
#include "motors_internal.h"

/*
 * Refresh the published position from the generator's authoritative executed
 * counters, so a target is planned from the live position.
 */
void motors_refresh_position(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshots(&ra, &dec);
    portENTER_CRITICAL(&motors_state_lock);
    motors_state.ra_steps = ra.executed;
    motors_state.dec_steps = dec.executed;
    portEXIT_CRITICAL(&motors_state_lock);
}

/* Return a coherent snapshot with live position and guide activity. */
MotorsState motors_current_state(void) {
    gen_axis_snapshot_t ra, dec;
    gen_hw_axis_snapshots(&ra, &dec);

    MotorsState copy;
    portENTER_CRITICAL(&motors_state_lock);
    copy = motors_state;
    portEXIT_CRITICAL(&motors_state_lock);

    copy.ra_steps = ra.executed;
    copy.dec_steps = dec.executed;
    copy.guiding = ra.guide_active || dec.guide_active;
    return copy;
}

/* Convert an absolute canonical step counter to degrees. */
float motors_steps_to_deg(int64_t steps) {
    return (float) axis_steps_to_deg(steps);
}

/* Current RA axis position in degrees. */
float motors_get_ra_deg(void) {
    gen_axis_snapshot_t ra;
    gen_hw_axis_snapshot(AXIS_RA, &ra);
    return motors_steps_to_deg(ra.executed);
}

/* Current DEC axis position in degrees. */
float motors_get_dec_deg(void) {
    gen_axis_snapshot_t dec;
    gen_hw_axis_snapshot(AXIS_DEC, &dec);
    return motors_steps_to_deg(dec.executed);
}
