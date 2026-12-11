/* Profile — profile_bft.c
 *
 * BFT: link-time data for a fork equatorial mount.
 */
#include "profiles.h"

const MountProfile mount_profile = {
    .id = "bft",
    .name = "BFT",
    .profile_revision = 1,
    .geometry = GEOMETRY_FORK,
    .ra_reference_offset_deg = 0.0f,

    .full_step_deg = 0.9f,
    .gear_ratio = 500.0f,
    .max_slew_dps = 4.0f,
    .max_continuous_dps = 2.5f,
    .max_manual_dps = 2.0f,

    .fine_mres = 128,
    .fine_max_dps = 0.26f,
    .dynamic_mres = 8,
    .slew_mres = 8,

    .axes = {
        [AXIS_RA] = {
            .dir_positive_level = false,
            .hard_min_deg = -100.0f,
            .hard_max_deg = 100.0f,
            .default_min_deg = -100.0f,
            .default_max_deg = 100.0f,
        },
        [AXIS_DEC] = {
            .dir_positive_level = false,
            .hard_min_deg = -135.0f,
            .hard_max_deg = 50.0f,
            .default_min_deg = -135.0f,
            .default_max_deg = 50.0f,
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
