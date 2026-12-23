# CDC-ACM protocol sources — compiled when the TinyUSB CDC class is enabled.
set(PROTO_CDC_SRCS "")
if(CONFIG_TINYUSB_CDC_ENABLED)
        set(PROTO_CDC_SRCS
        "usb_cdc/usb_cdc_init.c"
        "usb_cdc/usb_cdc_rx.c"
        "usb_cdc/usb_cdc_tx.c"

        "proto/proto_init.c"
        "proto/proto_line.c"
        "proto/proto_csv.c"
        "proto/proto_frame.c"
        "proto/proto_dispatch.c"
        "proto/proto_session.c"
        "proto/proto_capabilities.c"
        "proto/proto_state.c"
        "proto/proto_config.c"
        "proto/proto_control.c"
        "proto/proto_action.c"
        "proto/proto_stepcheck.c"
        )
endif()

# Mount profile source is resolved and validated in the top-level CMakeLists.txt
# (MOUNT_PROFILE_SRC cache variable).  The link selects a single mount_profile.

idf_component_register(
        SRCS
        "main.c"

        "tmc/tmc_uart.c"
        "tmc/tmc_driver.c"
        "tmc/tmc_hw_init.c"
        "tmc/tmc_probe.c"
        "tmc/tmc_reinit.c"
        "tmc/tmc_set_microsteps.c"
        "tmc/tmc_get_microsteps.c"
        "tmc/tmc_set_chop_mode.c"
        "tmc/tmc_set_hybrid_threshold.c"
        "tmc/tmc_get_chop_mode.c"
        "tmc/tmc_get_initialized.c"

        "led/led_init.c"
        "led/led_set_state.c"
        "led/led_update.c"
        "led/led_beacon.c"

        "buzzer/buzzer_init.c"
        "buzzer/buzzer_play.c"
        "buzzer/buzzer_update.c"

        "motors/motors_current_state.c"
        "motors/motors_curve.c"
        "motors/motors_step_generator.c"
        "motors/motors_step_generator_hw.c"
        "motors/motors_emitted_pulses.c"
        "motors/motors_enter_error_state.c"
        "motors/motors_microsteps.c"
        "motors/motors_capabilities.c"
        "motors/motors_init.c"
        "motors/motors_park.c"
        "motors/motors_unpark.c"
        "motors/motors_stop.c"
        "motors/motors_control.c"

        "motors/motors_limits.c"
        "motors/motors_reference.c"
        "motors/motors_motion_task.c"
        "motors/motors_is_slewing.c"
        "motors/motors_power.c"

        "stepcheck/stepcheck_init.c"
        "stepcheck/stepcheck_pcnt.c"
        "stepcheck/stepcheck_expect.c"
        "stepcheck/stepcheck_tick.c"
        "stepcheck/stepcheck_sample.c"

        "runtime/runtime_loop.c"
        "runtime/runtime_setup.c"

        "motors/motors_axis_units.c"

        ${PROTO_CDC_SRCS}

        ${MOUNT_PROFILE_SRC}

        INCLUDE_DIRS
        "."
        "buzzer"
        "led"
        "motors"
        "profiles"
        "runtime"
        "stepcheck"
        "tmc"
        "usb_cdc"
        "proto"

        REQUIRES
        esp_timer
        nvs_flash
        esp_driver_gpio
        esp_driver_ledc
        esp_driver_gptimer
        esp_driver_pcnt
        esp_driver_uart
)
