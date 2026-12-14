/* Motors - motors_limits.c
 *
 * Operational axis limits: load, persist and update.  Limits are stored in NVS
 * under a per-profile namespace (one namespace per mount profile) and default to
 * the profile values on first boot.  A per-profile namespace keeps a profile
 * from recovering limits persisted by a different profile flashed on the same
 * board (a German mount with a narrower DEC envelope would otherwise reuse, say,
 * a fork profile's limits).  The UI can override them at runtime; changes are
 * committed immediately and survive reboot.
 */
#include "motors.h"
#include "motors_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nvs.h"

#include "esp_log.h"

static const char *TAG = "MOTORS_LIMITS";

/* Reinterpret a float's bits as a uint32 for NVS storage without invoking
 * undefined behavior (memcpy, not a pointer-cast). */
static uint32_t float_to_uint32(float value) {
    uint32_t result;
    memcpy(&result, &value, sizeof(float));
    return result;
}

/* Reinterpret a stored uint32 back into a float. */
static float uint32_to_float(uint32_t value) {
    float result;
    memcpy(&result, &value, sizeof(float));
    return result;
}

/* Per-profile NVS namespace (NVS namespaces are ≤ 15 chars).  "lim_" + profile
 * id: "lim_H300" (8), "lim_bft" (7), "lim_monturita" (13). */
static const char *limits_namespace(void) {
    static char ns[16];
    snprintf(ns, sizeof(ns), "lim_%s", mount_profile.id);
    return ns;
}

/*
 * Factory defaults and the mechanical envelope come from the selected mount
 * profile: default_min/max seed the operational limits on first boot and reset,
 * and hard_min/max bound every stored or runtime limit.  The envelope is
 * per-axis and may be asymmetric.
 */
static void limits_load_defaults(void) {
    motors_state.limits.ra_min  = mount_profile.hardware.axes[AXIS_RA].default_min_deg;
    motors_state.limits.ra_max  = mount_profile.hardware.axes[AXIS_RA].default_max_deg;
    motors_state.limits.dec_min = mount_profile.hardware.axes[AXIS_DEC].default_min_deg;
    motors_state.limits.dec_max = mount_profile.hardware.axes[AXIS_DEC].default_max_deg;
}

/* True when a full limit config is usable: finite, ordered, within the
 * profile's per-axis mechanical envelope. */
static bool limits_are_valid(float ra_min, float ra_max,
                             float dec_min, float dec_max) {
    if (!isfinite(ra_min) || !isfinite(ra_max)
        || !isfinite(dec_min) || !isfinite(dec_max)) {
        return false;
    }
    if (ra_min >= ra_max || dec_min >= dec_max) {
        return false;
    }
    /* Operational limits must stay inside the profile's per-axis mechanical
     * envelope (asymmetric, so compare against hard_min/hard_max directly). */
    if (ra_min < mount_profile.hardware.axes[AXIS_RA].hard_min_deg
        || ra_max > mount_profile.hardware.axes[AXIS_RA].hard_max_deg
        || dec_min < mount_profile.hardware.axes[AXIS_DEC].hard_min_deg
        || dec_max > mount_profile.hardware.axes[AXIS_DEC].hard_max_deg) {
        return false;
    }
    return true;
}

/* Apply a candidate config only if it stays valid.  Returns false to reject,
 * leaving both the runtime state and NVS untouched. */
static bool apply_limits_if_valid(float ra_min, float ra_max,
                                  float dec_min, float dec_max) {
    if (!limits_are_valid(ra_min, ra_max, dec_min, dec_max)) {
        ESP_LOGW(TAG, "Rejected invalid limits: ra[%.3f, %.3f] dec[%.3f, %.3f]",
                 (double) ra_min, (double) ra_max,
                 (double) dec_min, (double) dec_max);
        return false;
    }

    portENTER_CRITICAL(&motors_state_lock);
    if (motors_state.status == MOTORS_STATUS_ERROR) {
        /* A concurrent ERROR invalidates the operation — never mutate the limits
         * after the fault. */
        portEXIT_CRITICAL(&motors_state_lock);
        return false;
    }
    motors_state.limits.ra_min = ra_min;
    motors_state.limits.ra_max = ra_max;
    motors_state.limits.dec_min = dec_min;
    motors_state.limits.dec_max = dec_max;
    portEXIT_CRITICAL(&motors_state_lock);

    motors_limits_save();
    return true;
}

/* ── NVS persistence ─────────────────────────────────────── */

/* Load persisted limits, falling back to factory defaults on missing or invalid
 * data. */
void motors_limits_load(void) {
    limits_load_defaults();

    nvs_handle_t h;
    esp_err_t err = nvs_open(limits_namespace(), NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        /* Distinguish a first install from an upgrade that still has limits in
         * the legacy shared "mount" namespace.  The legacy values are of
         * unknown provenance (they may belong to a different profile), so they
         * are NOT adopted automatically; but neither are they discarded
         * silently — an operator can deliberately re-establish them or authorize
         * the factory defaults with `limits clear_limits`. */
        nvs_handle_t legacy;
        uint32_t v;
        bool has_legacy_limits = false;
        if (nvs_open("mount", NVS_READONLY, &legacy) == ESP_OK) {
            has_legacy_limits = (nvs_get_u32(legacy, "ra_min", &v) == ESP_OK);
            nvs_close(legacy);
        }
        if (has_legacy_limits) {
            ESP_LOGW(TAG, "legacy 'mount' limits present but not applied — using "
                          "this profile's factory defaults");
        } else {
            ESP_LOGI(TAG, "NVS not found, using factory limits");
        }
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed, using factory limits: %s", esp_err_to_name(err));
        return;
    }

    uint32_t v;
    if (nvs_get_u32(h, "ra_min", &v) == ESP_OK)  motors_state.limits.ra_min  = uint32_to_float(v);
    if (nvs_get_u32(h, "ra_max", &v) == ESP_OK)  motors_state.limits.ra_max  = uint32_to_float(v);
    if (nvs_get_u32(h, "dec_min", &v) == ESP_OK) motors_state.limits.dec_min = uint32_to_float(v);
    if (nvs_get_u32(h, "dec_max", &v) == ESP_OK) motors_state.limits.dec_max = uint32_to_float(v);

    nvs_close(h);

    /* A partially-written or corrupted NVS could yield NaN/inf, min >= max, or
     * values outside the profile's mechanical envelope (e.g. limits persisted by
     * a previous profile with a wider range).  Never boot with a broken clamp —
     * fall back to the profile's factory defaults. */
    if (!limits_are_valid(motors_state.limits.ra_min, motors_state.limits.ra_max,
                          motors_state.limits.dec_min, motors_state.limits.dec_max)) {
        ESP_LOGW(TAG, "Stored limits invalid, using factory defaults");
        limits_load_defaults();
    }
}

/* Persist the current limits. */
void motors_limits_save(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(limits_namespace(), NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS open for write failed: %s", esp_err_to_name(err));
        return;
    }

    nvs_set_u32(h, "ra_min",  float_to_uint32(motors_state.limits.ra_min));
    nvs_set_u32(h, "ra_max",  float_to_uint32(motors_state.limits.ra_max));
    nvs_set_u32(h, "dec_min", float_to_uint32(motors_state.limits.dec_min));
    nvs_set_u32(h, "dec_max", float_to_uint32(motors_state.limits.dec_max));

    err = nvs_commit(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS commit failed: %s", esp_err_to_name(err));
    }
    nvs_close(h);
}

/* Set explicit operational limits from a complete four-limit candidate (CONFIG_LIMITS,
 * C.6).  Admitted from REST and PARKED (configuration, not motion — a success from PARKED
 * preserves PARKED); rejected from SLEWING, TRACKING and ERROR (the fault is preserved).
 * Validates finite, ordered and within the per-axis mechanical envelope before applying or
 * persisting anything (atomic rejection).  Returns MOTOR_ERR_NOT_READY when not at rest or
 * parked and MOTOR_ERR_OUT_OF_RANGE on an invalid candidate.  The generator limits are
 * re-applied at the next motion (no motion runs at REST or PARKED). */
MotorResultCode motors_set_limits(float ra_min, float ra_max, float dec_min, float dec_max) {
    if (!motors_control_lock()) {
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    if (motors_state.status != MOTORS_STATUS_READY
        && motors_state.status != MOTORS_STATUS_PARKED) {
        motors_control_unlock();
        return MOTOR_ERR_NOT_READY;
    }
    bool ok = apply_limits_if_valid(ra_min, ra_max, dec_min, dec_max);
    /* A concurrent fault (terminal) is distinguished from an ordinary invalid candidate:
     * the limits were never modified, but the failure is a hardware fault, not a rejection. */
    if (!ok && motors_status_is_error(motors_state.status)) {
        motors_control_unlock();
        return MOTOR_ERR_HARDWARE_ERROR;
    }
    motors_control_unlock();
    return ok ? MOTOR_OK : MOTOR_ERR_OUT_OF_RANGE;
}
