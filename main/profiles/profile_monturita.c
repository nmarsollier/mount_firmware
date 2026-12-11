/* Profile — profile_monturita.c
 *
 * Monturita: link-time data for a German equatorial mount.
 */
#include "profiles.h"

const MountProfile mount_profile = {
    .id = "monturita",
    .name = "Monturita",
    .profile_revision = 1,
    .geometry = GEOMETRY_GERMAN,
    .ra_reference_offset_deg = 90.0f,

    .full_step_deg = 1.8f,
    .gear_ratio = 4.0f,
    .max_slew_dps = 20.0f,
    .max_continuous_dps = 2.5f,
    .max_manual_dps = 2.0f,

    .fine_mres = 128,
    .fine_max_dps = 0.26f,
    .dynamic_mres = 128,
    .slew_mres = 16,

    .axes = {
        [AXIS_RA] = {
            .dir_positive_level = false,
            .hard_min_deg = -180.0f,
            .hard_max_deg =  180.0f,
            .default_min_deg = -100.0f,
            .default_max_deg =  100.0f,
        },
        [AXIS_DEC] = {
            .dir_positive_level = true,
            .hard_min_deg = -180.0f,
            .hard_max_deg =  180.0f,
            .default_min_deg = -150.0f,
            .default_max_deg =  150.0f,
        },
    },

    .slew = {
        .accel_dps2 = 2.0f,
        .decel_dps2 = 2.0f,
    },

    .hardware = {
        .axes = {
            [AXIS_RA] = {
                .step_gpio = 10,
                .dir_gpio = 9,
                .uart_num = 1,
                .uart_tx_gpio = 12,
                .uart_rx_gpio = 13,
            },
            [AXIS_DEC] = {
                .step_gpio = 15,
                .dir_gpio = 7,
                .uart_num = 2,
                .uart_tx_gpio = 17,
                .uart_rx_gpio = 18,
            },
        },
        .led_gpio = 5,
        .buzzer_gpio = 4,
        .irun = 15,
        .ihold = 10,
    },
};
