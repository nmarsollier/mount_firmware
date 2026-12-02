/* Motors - motors_get_slewing_speed.c
 *
 * Slewing speed for a speed rate profile: the cruise rate a go-to ramp reaches.
 */
#include "motors.h"
#include "motors_internal.h"

/*
 * Map a speed_rate profile (1..4, higher = faster) to the axis angular speed in
 * degrees per second.  The intermediate rates are fixed fractions of
 * mount_profile.max_slew_dps, so they scale with the mount.
 */
float motors_get_slewing_speed(int speed_rate) {
    float max_dps = mount_profile.max_slew_dps;
    switch (speed_rate) {
        case 1: return max_dps * (1.0f / 6.0f);
        case 2: return max_dps * 0.5f;
        case 3: return max_dps * 0.75f;
        default: return max_dps;
    }
}
