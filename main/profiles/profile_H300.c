/* Profile — profile_H300.c
 *
 * H300: link-time data for a harmonic-drive German equatorial mount.
 * Motors used MOTOR_17HM19-1684S.md
 */
#include "profiles.h"

const MountProfile mount_profile = {
    .id = "H300",
    .name = "H300",
    .profile_revision = 2,
    .geometry = GEOMETRY_GERMAN,
    .ra_reference_offset_deg = 90.0f,

    .full_step_deg = 0.9f,
    .gear_ratio = 303.0f,

    .fine_mres = 64,
    .fine_max_rpm = 80.0f,
    .high_mres = 4,
    .high_max_rpm = 350.0f,
    .hybrid_threshold_rpm = 100.0f,
    .max_transition_time_s = 2.0f,

    .stepcheck_enabled = false,

    .hardware = {
        .axes = {
            [AXIS_RA] = {
                .step_gpio = 10,
                .dir_gpio = 9,
                .uart_num = 1,
                .uart_tx_gpio = 12,
                .uart_rx_gpio = 13,
                .stepcheck_gpio = -1,
                .dir_positive_level = true,
                .hard_min_deg = -180.0f,
                .hard_max_deg =  180.0f,
                .default_min_deg = -100.0f,
                .default_max_deg =  100.0f,
            },
            [AXIS_DEC] = {
                .step_gpio = 15,
                .dir_gpio = 7,
                .uart_num = 2,
                .uart_tx_gpio = 17,
                .uart_rx_gpio = 18,
                .stepcheck_gpio = -1,
                .dir_positive_level = false,
                .hard_min_deg = -180.0f,
                .hard_max_deg =  180.0f,
                .default_min_deg = -150.0f,
                .default_max_deg =  150.0f,
            },
        },
        .led_gpio = 5,
        .buzzer_gpio = 4,
        .irun = 15,
        .ihold = 8,
    },
};
