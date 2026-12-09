/* Motors - motors_get_move_axis_speed.c
 *
 * The approved predefined manual speeds exposed through CAPABILITIES: 2x, 8x,
 * 32x, 128x and 256x sidereal.  They are interface options for the panel, not a
 * discrete restriction of the firmware — the continuous MoveAxis range is instead
 * bounded by mount_profile.max_manual_dps.
 */
#include "motors.h"
#include "motors_internal.h"

/* Index into this table (1..5); the value is the sidereal rate times the
 * multiplier, so there is no duplicated decimal constant. */
static const float MOVE_AXIS_SPEED_MULT[] = { 2.0f, 8.0f, 32.0f, 128.0f, 256.0f };

/* The table length and MOTORS_MOVE_AXIS_SPEED_COUNT must never diverge. */
_Static_assert(sizeof(MOVE_AXIS_SPEED_MULT) / sizeof(MOVE_AXIS_SPEED_MULT[0])
               == MOTORS_MOVE_AXIS_SPEED_COUNT,
               "MOVE_AXIS_SPEED_MULT length must match MOTORS_MOVE_AXIS_SPEED_COUNT");

float motors_get_move_axis_speed(int speed_rate) {
    if (speed_rate < 1) {
        speed_rate = 1;
    } else if (speed_rate > MOTORS_MOVE_AXIS_SPEED_COUNT) {
        speed_rate = MOTORS_MOVE_AXIS_SPEED_COUNT;
    }
    return TRACKING_SPEED_SIDEREAL_DPS * MOVE_AXIS_SPEED_MULT[speed_rate - 1];
}
