/* Motors - motors_slew_to_angle.c — move both axes to absolute angles. */
#include "motors.h"
#include "motors_internal.h"

#include "esp_log.h"

static const char *TAG = "MOTORS_SLEW_TO_ANGLE";

/* Validate the target against the axis limits and publish an absolute both-axis
 * go-to. */
MotorResultCode motors_slew_to_angle(float ra_deg, float dec_deg, int speed_rate) {
    if (motors_status_is_error(motors_state.status)) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_parked(motors_state.status)) {
        return MOTOR_ERR_PARKED;
    }
    if (!motors_is_valid_ra(ra_deg)) {
        ESP_LOGW(TAG, "Rejected slew: RA out of range (%.3f)", ra_deg);
        return MOTOR_ERR_OUT_OF_RANGE;
    }
    if (!motors_is_valid_dec(dec_deg)) {
        ESP_LOGW(TAG, "Rejected slew: DEC out of range (%.3f)", dec_deg);
        return MOTOR_ERR_OUT_OF_RANGE;
    }

    float speed = motors_get_slewing_speed(speed_rate);
    return motors_motion_slew(ra_deg, dec_deg, speed, speed, false, 0.0f, 0.0f, false);
}
