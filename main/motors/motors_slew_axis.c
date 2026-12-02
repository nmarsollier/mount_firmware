/* Motors - motors_slew_axis.c — relative single-axis slews. */
#include "motors.h"
#include "motors_internal.h"

#include "esp_log.h"

static const char *TAG = "MOTORS_SLEW_AXIS";

/* Validate and publish a relative single-axis slew. */
static MotorResultCode motors_slew_axis_impl(float ra_delta_deg, float dec_delta_deg,
                                             float ra_speed, float dec_speed) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }
    return motors_motion_slew(0.0f, 0.0f, ra_speed, dec_speed, true,
                              ra_delta_deg, dec_delta_deg, false);
}

/* Relative RA slew, rejected when the destination is outside the axis limits. */
MotorResultCode motors_slew_axis_ra(float degrees, int speed_rate) {
    if (!motors_is_valid_ra(motors_get_ra_deg() + degrees)) {
        ESP_LOGW(TAG, "Rejected RA move: out of range (%.3f)",
                 motors_get_ra_deg() + degrees);
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    return motors_slew_axis_impl(degrees, 0.0f,
                                 motors_get_slewing_speed(speed_rate), 0.0f);
}

/* Relative DEC slew, rejected when the destination is outside the axis limits. */
MotorResultCode motors_slew_axis_dec(float degrees, int speed_rate) {
    if (!motors_is_valid_dec(motors_get_dec_deg() + degrees)) {
        ESP_LOGW(TAG, "Rejected DEC move: out of range (%.3f)",
                 motors_get_dec_deg() + degrees);
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    return motors_slew_axis_impl(0.0f, degrees, 0.0f,
                                 motors_get_slewing_speed(speed_rate));
}
