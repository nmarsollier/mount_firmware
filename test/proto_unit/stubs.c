/*
 * Host stubs for the PROTO01 dispatch test: a canned mount profile, mount/motors
 * functions returning fixed results (with call counters for idempotency checks),
 * and the ESP/CDC primitives the proto layer depends on.  No hardware.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "mount.h"
#include "motors.h"
#include "proto_line.h"
#include "usb_cdc.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_random.h"
#include "nvs.h"

/* ── canned mount profile ───────────────────────────────────────── */

const MountProfile mount_profile = {
    .id = "nrm-ha",
    .name = "NRM-HA",
    .profile_revision = 2,
    .geometry = GEOMETRY_GERMAN,
    .ra_reference_offset_deg = 90.0f,
    .full_step_deg = 0.9f,
    .gear_ratio = 300.0f,
    .max_slew_dps = 6.0f,
    .max_continuous_dps = 2.5f,
    .axes = {
        [AXIS_RA] = {
            .dir_positive_level = true,
            .hard_min_deg = -180.0f, .hard_max_deg = 180.0f,
            .default_min_deg = -100.0f, .default_max_deg = 100.0f,
        },
        [AXIS_DEC] = {
            .dir_positive_level = false,
            .hard_min_deg = -180.0f, .hard_max_deg = 180.0f,
            .default_min_deg = -150.0f, .default_max_deg = 150.0f,
        },
    },
    .slew = { .gentle_distance_deg = 8.0f, .accel_dps2 = 2.0f, .decel_dps2 = 2.0f },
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

float motors_get_slewing_speed(int speed_rate) {
    return 1.0f * (float) speed_rate;
}

float motors_get_move_axis_speed(int speed_rate) {
    static const float mult[] = { 2.0f, 8.0f, 32.0f, 128.0f, 256.0f };
    if (speed_rate < 1) {
        speed_rate = 1;
    } else if (speed_rate > 5) {
        speed_rate = 5;
    }
    return 0.004178074f * mult[speed_rate - 1];
}

MotorsState motors_current_state(void) {
    MotorsState s = {
        .ra_steps = 0,
        .dec_steps = 0,
        .position_uncertain = false,
        .status = MOTORS_STATUS_READY,
        .tracking = TRACKING_NONE,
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
                                      float max_exp, uint32_t op_id) {
    (void) ra; (void) dec; (void) tra; (void) tdec; (void) max_exp; (void) op_id;
    g_slew_and_track_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_tracking_start(float ra, float dec, float max_exp, uint32_t op_id) {
    (void) ra; (void) dec; (void) max_exp; (void) op_id;
    g_tracking_start_calls++;
    return MOTOR_OK;
}

MotorResultCode motors_tracking_update(float ra, float dec) {
    (void) ra; (void) dec;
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
    return true;
}

/* ── geometry stub ──────────────────────────────────────────────── */

EquatorialCoordinates axis_to_equatorial(AxisCoordinates axis) {
    (void) axis;
    EquatorialCoordinates eq = { .ra_hours = 1.5f, .dec_deg = -33.0f };
    return eq;
}

/* ── mount stubs ────────────────────────────────────────────────── */

float mount_get_lst(void) {
    return 3.0f;
}

bool mount_time_is_valid(void) {
    return true;
}

VisibleStatusData mount_get_visible_status(void) {
    VisibleStatusData v;
    v.settings.lat = -32.5f;
    v.settings.lon = -68.5f;
    v.settings.elevation = 750;
    return v;
}

MotorsGuideRates mount_get_guide_rates(void) {
    MotorsGuideRates r = { .ra = 0.25f, .dec = 0.25f };
    return r;
}

MountResult mount_settings_update(MountSettings settings) {
    (void) settings;
    return (MountResult){ .ok = true, .message = "OK" };
}

bool mount_guide_rate_is_valid(float rate_dps) {
    return rate_dps >= 0.0f && rate_dps <= 1.0f;
}

bool mount_set_guide_rates(float ra_rate, float dec_rate) {
    (void) ra_rate;
    (void) dec_rate;
    return true;
}

MountResult mount_set_system_time(const char *iso_time) {
    (void) iso_time;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_set_tracking(TrackingMode tracking) {
    (void) tracking;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_set_move_axis_rate(int axis, float rate) {
    (void) axis;
    (void) rate;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_set_move_axis_speed(float ra_speed, float dec_speed) {
    (void) ra_speed;
    (void) dec_speed;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_stop(void) {
    g_stop_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_slew_to_coordinates(float ra, float dec, int speed_rate,
                                      PierSideRequirement required) {
    (void) ra;
    (void) dec;
    (void) speed_rate;
    (void) required;
    g_slew_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_pulse_guide(GuideDirection direction, uint32_t duration_ms) {
    (void) direction;
    (void) duration_ms;
    g_guide_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_home(void) {
    g_home_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_park(void) {
    g_park_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_unpark(void) {
    g_unpark_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_move_axis_ra(float degrees, int speed_rate) {
    (void) degrees;
    (void) speed_rate;
    g_move_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_move_axis_dec(float degrees, int speed_rate) {
    (void) degrees;
    (void) speed_rate;
    g_move_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_limits_set(const char *action) {
    (void) action;
    g_limits_calls++;
    return (MountResult){ .ok = true, .message = "OK" };
}

MountResult mount_destination_side_of_pier(float ra, float dec, int *side) {
    (void) ra;
    (void) dec;
    if (side != NULL) {
        *side = 0;
    }
    return (MountResult){ .ok = true, .message = "OK" };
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
