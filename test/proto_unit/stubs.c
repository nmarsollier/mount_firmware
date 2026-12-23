/*
 * Host stubs for the PROTO01 dispatch test: a canned mount profile, mount/motors
 * functions returning fixed results (with call counters for idempotency checks),
 * and the ESP/CDC primitives the proto layer depends on.  No hardware.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "motors.h"
#include "proto_internal.h"
#include "stepcheck.h"
#include "usb_cdc.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_random.h"
#include "nvs.h"

/* ── canned mount profile ───────────────────────────────────────── */

const MountProfile mount_profile = {
    .id = "H300",
    .name = "H300",
    .profile_revision = 2,
    .geometry = GEOMETRY_GERMAN,
    .ra_reference_offset_deg = 90.0f,
    .full_step_deg = 0.9f,
    .gear_ratio = 300.0f,
    .fine_mres = 32,
    .fine_max_rpm = 80.0f,
    .high_mres = 4,
    .high_max_rpm = 500.0f,
    .hybrid_threshold_rpm = 100.0f,
    .max_transition_time_s = 2.0f,
    .hardware = {
        .axes = {
            [AXIS_RA] = {
                .step_gpio = 10, .dir_gpio = 9, .uart_num = 1,
                .uart_tx_gpio = 12, .uart_rx_gpio = 13, .dir_positive_level = true,
                .hard_min_deg = -180.0f, .hard_max_deg = 180.0f,
                .default_min_deg = -100.0f, .default_max_deg = 100.0f,
            },
            [AXIS_DEC] = {
                .step_gpio = 15, .dir_gpio = 7, .uart_num = 2,
                .uart_tx_gpio = 17, .uart_rx_gpio = 18, .dir_positive_level = false,
                .hard_min_deg = -180.0f, .hard_max_deg = 180.0f,
                .default_min_deg = -150.0f, .default_max_deg = 150.0f,
            },
        },
        .led_gpio = 5, .buzzer_gpio = 4, .irun = 15, .ihold = 8,
    },
};

/* ── call counters (asserted by the test driver) ────────────────── */

int g_home_calls = 0;
int g_slew_calls = 0;
int g_park_calls = 0;
int g_unpark_calls = 0;
int g_stop_calls = 0;
int g_guide_calls = 0;
int g_move_calls = 0;
int g_limits_calls = 0;
int g_reset_calls = 0;

/* ── motors stubs ───────────────────────────────────────────────── */

MotorsState motors_current_state(void) {
    MotorsState s = {
        .ra_steps = 0,
        .dec_steps = 0,
        .position_uncertain = false,
        .status = MOTORS_STATUS_READY,
        .ra_speed = 0.0f,
        .dec_speed = 0.0f,
        .guiding = false,
        .guide_truncated = false,
        .limits = { .ra_min = -100.0f, .ra_max = 100.0f,
                    .dec_min = -150.0f, .dec_max = 150.0f },
    };
    return s;
}

float motors_steps_to_deg(int64_t steps) {
    return (float) steps / 1000.0f;
}

uint16_t motors_microsteps_active(void) {
    return 128;
}

float motors_accel_dps2(void) {
    return 5.0f;
}

float motors_fine_max_velocity_dps(void) {
    return 1.5f;
}

float motors_high_max_velocity_dps(void) {
    return 10.0f;
}

float motors_fine_resolution_arcsec(void) {
    return 0.3375f;
}

float motors_high_resolution_arcsec(void) {
    return 2.7f;
}

int g_set_policy_calls = 0;
static int s_policy = 0;

void motors_set_startup_policy(int policy) {
    g_set_policy_calls++;
    s_policy = policy;
}

int stub_policy(void) { return s_policy; }
void stub_policy_reset(void) { s_policy = 0; }

bool motors_has_power(void) {
    return true;
}

/* ── MOUNT v3 motors entry-point stubs (fixed results + call counters) ── */

int g_slew_to_calls = 0;
int g_slew_and_track_calls = 0;
int g_tracking_start_calls = 0;
int g_tracking_stop_calls = 0;
int g_move_axis_calls = 0;
int g_renew_calls = 0;
int g_set_home_calls = 0;

/* Controllable per-axis renewal results (E492: independent RA/DEC outcomes). */
static MotorResultCode s_renew_ra_result = MOTOR_OK;
static MotorResultCode s_renew_dec_result = MOTOR_OK;
static MotorResultCode s_slew_to_result = MOTOR_OK;
static uint32_t s_renew_last_ra_id = 0;
static uint32_t s_renew_last_dec_id = 0;

void stub_set_renew_results(MotorResultCode ra, MotorResultCode dec) {
    s_renew_ra_result = ra;
    s_renew_dec_result = dec;
}

void stub_set_slew_to_result(MotorResultCode rc) {
    s_slew_to_result = rc;
}

MotorResultCode motors_slew_to(float ra, float dec, uint32_t op_id) {
    (void) ra; (void) dec; (void) op_id;
    g_slew_to_calls++;
    return s_slew_to_result;
}

MotorResultCode motors_slew_and_track(float ra, float dec, float tra, float tdec,
                                      uint32_t op_id) {
    (void) ra; (void) dec; (void) tra; (void) tdec; (void) op_id;
    g_slew_and_track_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_tracking_start(float ra, float dec, uint32_t op_id) {
    (void) ra; (void) dec; (void) op_id;
    g_tracking_start_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_tracking_stop(void) {
    g_tracking_stop_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_move_axis_authorize(int axis, float vel, uint32_t auth_id) {
    (void) axis; (void) vel; (void) auth_id;
    g_move_axis_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_move_axis_renew(int axis, uint32_t auth_id) {
    g_renew_calls++;
    if (axis == AXIS_RA) {
        s_renew_last_ra_id = auth_id;
    } else {
        s_renew_last_dec_id = auth_id;
    }
    return (axis == AXIS_RA) ? s_renew_ra_result : s_renew_dec_result;
}

uint32_t stub_last_ra_renew_id(void) { return s_renew_last_ra_id; }
uint32_t stub_last_dec_renew_id(void) { return s_renew_last_dec_id; }

MotorResultCode motors_pulse_guide_start(int axis, float offset, uint32_t duration) {
    (void) axis; (void) offset; (void) duration;
    return MOTOR_OK;
}

MotorResultCode motors_stop(void) {
    g_stop_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_set_current_as_home(void) {
    g_set_home_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_park(void) {
    g_park_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_unpark(void) {
    g_unpark_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_set_limits(float ra_min, float ra_max, float dec_min, float dec_max) {
    (void) ra_min; (void) ra_max; (void) dec_min; (void) dec_max;
    return MOTOR_OK;
}

bool motors_state_snapshot(motors_state_snapshot_t *out) {
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->status = MOTORS_STATUS_READY;
    out->power = true;
    out->at_home = true;   /* ra_steps == 0 && dec_steps == 0 && !position_uncertain */
    out->selected_policy = s_policy;
    out->active_config = 2;   /* none */
    return true;
}

/* PCNT01 step-check stub: no PCNT detection, so STEP_CHECK reports available == 0 with the
 * detected counters at the −1 sentinel and the mathematical counters zeroed. */
bool stepcheck_sample(stepcheck_sample_t *out) {
    if (out != NULL) {
        out->available = false;
        for (int a = 0; a < 2; a++) {
            out->axis[a] = (stepcheck_axis_sample_t){0};
            out->axis[a].detected_valid = -1;
            out->axis[a].detected_total = -1;
        }
    }
    return false;
}

/* ── ESP / CDC stubs ────────────────────────────────────────────── */

uint32_t esp_random(void) {
    return 0xDEADBEEFu;
}

static uint32_t s_nvs_rev = 0;

void stub_nvs_reset(void) {
    s_nvs_rev = 0;
}

int nvs_open(const char *name, int mode, nvs_handle_t *out) {
    (void) name;
    (void) mode;
    if (out != NULL) {
        *out = 1;
    }
    return 0;
}

int nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out) {
    (void) handle;
    (void) key;
    if (out != NULL) {
        *out = s_nvs_rev;
    }
    return 0;
}

int nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
    (void) handle;
    (void) key;
    s_nvs_rev = value;
    return 0;
}

int nvs_commit(nvs_handle_t handle) {
    (void) handle;
    return 0;
}

void nvs_close(nvs_handle_t handle) {
    (void) handle;
}

/* usb_cdc_send accumulates responses so the tests can assert count and order. */
#define STUB_MAX_RESPONSES 64
static char s_responses[STUB_MAX_RESPONSES][PROTO_MAX_LINE + 2];
static int s_response_count;

bool usb_cdc_send(const uint8_t *data, size_t len) {
    if (len + 1 > sizeof(s_responses[0]) || s_response_count >= STUB_MAX_RESPONSES) {
        return false;
    }
    memcpy(s_responses[s_response_count], data, len);
    s_responses[s_response_count][len] = '\0';
    s_response_count++;
    return true;
}

const char *stub_response_at(int i) {
    return (i >= 0 && i < s_response_count) ? s_responses[i] : "";
}

const char *stub_response(void) {
    return s_response_count > 0 ? s_responses[s_response_count - 1] : "";
}

int stub_response_count(void) {
    return s_response_count;
}

void stub_response_clear(void) {
    s_response_count = 0;
}

static int64_t s_clock_us = 0;

int64_t esp_timer_get_time(void) {
    return s_clock_us;
}

void stub_set_time(int64_t us) {
    s_clock_us = us;
}

int g_timer_create_calls = 0;

int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
    (void) args;
    g_timer_create_calls++;
    if (out != NULL) {
        *out = (esp_timer_handle_t) 1;
    }
    return 0;
}

int esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us) {
    (void) timer;
    (void) timeout_us;
    return 0;
}

void esp_restart(void) {
    g_reset_calls++;
}

/* Pin the wall clock so CONFIG responses carry a deterministic UTC timestamp. */
time_t time(time_t *t) {
    if (t != NULL) {
        *t = 0;
    }
    return 0;
}
