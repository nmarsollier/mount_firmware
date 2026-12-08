/* Motors — motors.h
 *
 * Public contract of the motors subsystem: mount status and tracking modes,
 * the authoritative position/state snapshot, and the motion entry points the
 * protocol layer maps to go-to/home, tracking, MoveAxis, PulseGuide, STOP,
 * park/unpark and limit configuration.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#include "mount_profile.h"

/*
 * High-level state of the motors subsystem used as the authoritative
 * source of truth for mount activity.
 */

typedef enum {
    /* Ready to accept slews/tracking requests. */
    MOTORS_STATUS_READY,
    /* Performing a user-initiated slew to coordinates. */
    MOTORS_STATUS_SLEWING,
    /* Continuous tracking is active. */
    MOTORS_STATUS_TRACKING,
    /* Parked: mount in safe parked position. */
    MOTORS_STATUS_PARKED,
    /* Unrecoverable hardware error at boot. Only reboot clears it. */
    MOTORS_STATUS_ERROR
} MotorsStatus;

/*
 * High-level tracking profiles the motors module can apply.
 */
typedef enum TrackingMode {
    /* No automatic tracking. */
    TRACKING_NONE,
    /* Sidereal tracking (stars). */
    TRACKING_SIDEREAL,
    /* Lunar tracking (moon). */
    TRACKING_LUNAR,
    /* Solar tracking (sun). */
    TRACKING_SOLAR
} TrackingMode;

/*
 * Tracking angular speeds (deg/s) — apparent sky motion at the equator.
 *
 * SIDEREAL  = 360° / 86164.0905308 s  (sidereal day)
 * SOLAR     = 360° / 86400 s          (mean solar day, annual mean)
 * LUNAR     = SIDEREAL − 360° / (27.321661 × 86400)  (sidereal month)
 */
#define TRACKING_SPEED_SIDEREAL_DPS  0.004178074f
#define TRACKING_SPEED_SOLAR_DPS     0.004166667f
#define TRACKING_SPEED_LUNAR_DPS     0.004025576f

/*
 * PulseGuide correction speed ceiling (deg/s).  This is the single source of
 * truth for the guide-rate contract: the mount layer validates configured guide
 * rates against it.  The tracking/guide resolution selection reserves the pulse
 * budget for the tracking rate plus the *configured* guide rate of each axis
 * (see motors_guide_rates_fit), not for this whole ceiling.
 */
#define MOTORS_MAX_GUIDE_RATE_DPS 1.0f

/*
 * MoveAxis (continuous manual motion) functional speed limit (deg/s), global
 * and identical for every profile.  A setpoint whose magnitude exceeds this is
 * rejected — never silently clamped.  This is the single source of truth for
 * the MoveAxis contract; it is independent of the predefined manual speeds.
 */
#define MOTORS_MOVE_AXIS_MAX_DPS 2.0f

/*
 * Experimental MoveAxis MRES-sizing speed (deg/s).  The manual session reserves
 * the pulse budget for this speed so a setpoint up to MOTORS_MOVE_AXIS_MAX_DPS
 * never needs a mid-session resolution change.  It is a sizing value, not a
 * functional limit, and may be revised after the physical tests.
 */
#define MOTORS_MOVE_AXIS_MRES_DPS 3.0f

/*
 * Renewable MoveAxis authorization validity (ms), per D24/D30 (experimental; not
 * proven).  A manual correction is authorized for this long from its admission or
 * last successful renewal; the gateway renews at its own ~100 ms cadence (the
 * firmware does not schedule renewals).  The validity interval is half-open:
 * `now < deadline` admits a renewal, `now >= deadline` is expired.
 */
#define MOTORS_MOVE_AXIS_AUTH_MS 250

/*
 * Number of predefined manual speeds announced through CAPABILITIES
 * `move_axis_speeds_dps` (2x, 8x, 32x, 128x, 256x sidereal).  These are
 * interface options for the panel, not a discrete restriction on MoveAxis — the
 * continuous range is bounded by MOTORS_MOVE_AXIS_MAX_DPS.
 */
#define MOTORS_MOVE_AXIS_SPEED_COUNT 5

/*
 * Allowed physical microstep range on the TMC2209 drivers.  The canonical
 * internal position unit (AXIS_CANONICAL_MICROSTEPS) is independent of this:
 * each emitted pulse moves AXIS_CANONICAL_MICROSTEPS / active_microsteps
 * canonical steps.  The drivers boot at the finest allowed resolution.
 */
#define MOTORS_MIN_MICROSTEPS   2
#define MOTORS_MAX_MICROSTEPS 128

/*
 * Authoritative snapshot of the motors module's view of the mount.
 *
 * Position fields are absolute microstep counters (int64_t) for zero
 * accumulation error.  Use motors_get_ra_deg() / motors_get_dec_deg()
 * to read the current position in degrees.
 */
typedef struct {
    /* Current RA axis position — absolute microstep counter. */
    int64_t ra_steps;
    /* Current DEC axis position — absolute microstep counter. */
    int64_t dec_steps;
    /* Latched: true after a power loss, when already-emitted microsteps may
     * not have moved the physical axes, so the step counters no longer provably
     * match the axes.  Cleared only when the position is re-established against
     * a physical reference (motors_set_current_as_home).  While set, clients
     * must not treat the reported position as a trustworthy absolute. */
    bool position_uncertain;
    /* High-level motors-derived status. */
    MotorsStatus status;
    /* Current requested tracking mode. */
    TrackingMode tracking;
    /* Current commanded/measured RA axis angular speed (deg/s). */
    float ra_speed;
    /* Current commanded/measured DEC axis angular speed (deg/s). */
    float dec_speed;
    /* True when a PulseGuide is active on either axis. */
    bool guiding;
    /* Latched: the most recent PulseGuide was cut short because an axis hit
     * its configured limit.  Cleared when the next guide starts, so a client
     * polling `guiding == false` can tell a limit truncation from a normal
     * completion. */
    bool guide_truncated;

    /* Operational limits enforced by the motors module. */
    struct {
        float ra_min;
        float ra_max;
        float dec_min;
        float dec_max;
    } limits;
} MotorsState;

/* Numeric result codes returned by motors functions. Mount maps these to MountResult objects. */
typedef enum {
    MOTOR_OK = 0,
    MOTOR_ERR_INVALID_AXIS = 1,
    MOTOR_ERR_OUT_OF_RANGE = 2,
    MOTOR_ERR_NOT_READY = 3,
    MOTOR_ERR_HARDWARE_ERROR = 4,
    MOTOR_ERR_PARKED = 5,
    MOTOR_ERR_BUSY = 6,
    MOTOR_ERR_INVALID_AUTHORIZATION = 7,
    MOTOR_ERR_POSITION_UNCERTAIN = 8
} MotorResultCode;

/*
 * Initialize the motors subsystem.  Returns ESP_OK on success,
 * otherwise the subsystem is left in ERROR state.
 */
esp_err_t motors_init(void);

/*
 * Put the motors subsystem into the unrecoverable ERROR state: aborts any
 * in-flight motion and sets MOTORS_STATUS_ERROR.  Used at boot when a
 * required peripheral fails to initialise.  Only a
 * reboot clears this state.
 */
void motors_enter_error_state(void);

/*
 * Update the mount's view of the TMC2209 drivers being alive (from the UART
 * probe).  When the drivers go silent the motors enter ERROR and reject all
 * motion; when they answer again the drivers are re-initialised and the motors
 * recover to READY (only if the error was caused by the power loss).
 */
void motors_update_power(bool power_ok);

/* True when both TMC2209 drivers answered the last probe (cached). */
bool motors_has_power(void);

/*
 * True when the mount is slewing (high-speed motion).  The runtime power probe
 * skips its UART read while slewing — the UART activity would disturb the
 * GPTimer step stream — but reads during tracking (slow) and idle.
 */
bool motors_is_slewing(void);

/*
 * Return a snapshot copy of the current `MotorsState`.
 */
MotorsState motors_current_state(void);

/*
 * Current axis positions in degrees — derived view over the int64_t
 * microstep counters.  No accumulation error.
 */
float motors_get_ra_deg(void);

float motors_get_dec_deg(void);

/* Convert an absolute microstep counter to degrees.  Public so the protocol
 * layer can derive degrees from a single coherent MotorsState snapshot rather
 * than re-reading each axis separately. */
float motors_steps_to_deg(int64_t steps);

/*
 * Current active microstep resolution on both drivers (the profile's canonical
 * microsteps, or the coarse slew microsteps during a large slew).  Public so the
 * protocol layer can report it in the state snapshot.
 */
uint16_t motors_microsteps_active(void);

/*
 * Stop both axes and return to READY.
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_stop(void);

/*
 * Park both axes: stop motion and set status to PARKED.
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_park(void);

/*
 * Leave the parked state and return to READY.
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_unpark(void);

/*
 * Move the mount to the home position (0, 0).
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_home(void);

/*
 * Start continuous tracking according to the chosen `TrackingMode`.
 */
MotorResultCode motors_start_tracking(TrackingMode mode);

/*
 * Move one or both axes continuously at the given rates in deg/s.
 * Positive = forward, negative = reverse, zero = stop that axis.
 * Both zero is equivalent to STOP.  Used by MoveAxis and manual controls.
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_set_move_axis_speed(float ra_speed, float dec_speed);

/*
 * Move a single axis (0 = RA, 1 = DEC) continuously at `rate` deg/s, preserving
 * the other axis's current rate.  A zero rate that leaves both axes at zero
 * finalizes the manual session.  Reading the other axis, updating this one and
 * publishing happen as one atomic step, so concurrent single-axis updates cannot
 * lose each other's rate.
 */
MotorResultCode motors_set_move_axis_rate(int axis, float rate);

/*
 * Stop the continuous MoveAxis motion only, and restore the tracking mode the
 * manual session saved if the session is still valid.  A redundant zero (no
 * manual session) is a no-op and does not cancel tracking, guiding or a goto.
 * The stop and restore are serialised against a concurrent STOP, so that STOP
 * cannot cancel the tracking this operation resumes.  Returns
 * MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_move_axis_stop(void);

/*
 * Return the slewing angular speed (deg/s) for a given speed_rate profile.
 */
float motors_get_slewing_speed(int speed_rate);

/*
 * Return the predefined manual move-axis speed (deg/s) for a given speed_rate
 * profile (1..MOTORS_MOVE_AXIS_SPEED_COUNT, the sidereal multiples 2x..256x).
 * These are interface options, not a discrete restriction: the continuous
 * MoveAxis range is bounded by MOTORS_MOVE_AXIS_MAX_DPS.
 */
float motors_get_move_axis_speed(int speed_rate);

/*
 * Canonical status and tracking name helpers.
 */
const char *motors_status_to_string(MotorsStatus status);

/* True if `status` is a fatal error state (motor fault). */
static inline bool motors_status_is_error(MotorsStatus status) {
    return status == MOTORS_STATUS_ERROR;
}

/* True if `status` is the parked state (movement requires unpark first). */
static inline bool motors_status_is_parked(MotorsStatus status) {
    return status == MOTORS_STATUS_PARKED;
}

const char *motors_tracking_to_string(TrackingMode tracking);

TrackingMode motors_tracking_from_string(const char *value);

/* Move both axes to absolute angles in degrees. */
MotorResultCode motors_slew_to_angle(float ra_deg, float dec_deg, int speed_rate);

MotorResultCode motors_slew_axis_ra(float degrees, int speed_rate);

MotorResultCode motors_slew_axis_dec(float degrees, int speed_rate);

/*
 * Arm a PulseGuide correction on one axis.  Works whether tracking is active or
 * not.
 *
 * axis: 0 = RA, 1 = DEC
 * offset_dps: signed angular speed offset in deg/s
 * duration_ms: guide pulse duration in milliseconds
 *
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state.
 */
MotorResultCode motors_pulse_guide_start(int axis, float offset_dps, uint32_t duration_ms);

/* ── Guide rates (deg/s) — per axis ──
 *
 * The tracking/guide resolution selection reserves the pulse budget for the
 * tracking rate plus the configured guide rate of each axis, so the physical
 * guide speeds live in the motors layer.  The mount layer validates the public
 * 0..ceiling range and delegates the storage here.
 */

/* Coherent pair of per-axis guide rates (read under one critical section). */
typedef struct { float ra; float dec; } MotorsGuideRates;

/* Coherent snapshot of both guide rates — every reader uses this, so RA and DEC
 * are always observed together. */
MotorsGuideRates motors_get_guide_rates(void);

/*
 * Atomically validate and set both guide rates against the active resolution.
 * Returns false — leaving BOTH rates unchanged — when the new pair would need a
 * coarser driver resolution than the one committed to an active session.  The
 * check and the write are done under the control lock, so a concurrent tracking
 * restore cannot slip between them.  A config change must call this once for
 * both axes, never the two halves separately.
 */
bool motors_set_guide_rates(float ra_rate, float dec_rate);

/*
 * True when the given per-axis guide rates fit the resolution currently in use,
 * i.e. selecting a new resolution would not need a coarser driver setting.  The
 * active resolution is committed while TRACKING or while an independent
 * PulseGuide correction is running; while idle or in a MoveAxis session the
 * resolution is re-selected later, so every admissible rate fits.
 */
bool motors_guide_rates_fit(float ra_rate, float dec_rate);

/* ── Axis limits (NVS-persisted, configurable at runtime) ── */

/* Load limits from NVS (or factory defaults on first boot). */
void motors_limits_load(void);

/* Persist current limits to NVS. */
void motors_limits_save(void);

/* Set the current physical position as the new origin (home).  Requires REST (D28/C.6):
 * returns MOTOR_ERR_NOT_READY during SLEWING/TRACKING/PARKED, never implicitly stopping an
 * active operation to re-reference it.  A failed stop returns its own result code
 * (MOTOR_ERR_NOT_READY / MOTOR_ERR_HARDWARE_ERROR), distinguishing invalid state from
 * internal failure. */
MotorResultCode motors_set_current_as_home(void);

/* Set axis limits from the current physical position.  Each returns false
 * (and changes nothing) when the new limit would make the config invalid
 * (min >= max, non-finite, or outside the mechanical range). */
bool motors_set_current_as_ra_left_limit(void);
bool motors_set_current_as_ra_right_limit(void);
bool motors_set_current_as_dec_left_limit(void);
bool motors_set_current_as_dec_right_limit(void);

/* Reset limits to factory defaults and persist. */
bool motors_limits_reset(void);

/* ── MOUNT v3 principal operations (D17/D27/D33) ─────────────────────────── */

/* Principal-operation termination reason (D33/E375); internal wire projection deferred. */
typedef enum {
    MOTORS_TERM_NONE = 0,
    MOTORS_TERM_COMPLETED,
    MOTORS_TERM_STOPPED,
    MOTORS_TERM_LIMIT,
    MOTORS_TERM_FAULT,
} motors_termination_reason_t;

/* Absolute mechanical finite positioning (SLEW_TO, D14/E358): no gateway speed
 * parameter — the firmware uses `max_slew_dps`.  `operation_id` is the originating
 * transaction id (D33).  Refused unless REST and with a valid reference. */
MotorResultCode motors_slew_to(float ra_axis_deg, float dec_axis_deg, uint32_t operation_id);

/* Composite finite positioning + maintained tracking (SLEW_AND_TRACK, D17). */
MotorResultCode motors_slew_and_track(float ra_axis_deg, float dec_axis_deg,
                                      float tracking_ra_dps, float tracking_dec_dps,
                                      float max_expected_dps, uint32_t operation_id);

/* Start a maintained continuous tracking session (TRACKING_START, D29).  The complete
 * candidate (dimensioning + signed base velocities) is validated before any side effect. */
MotorResultCode motors_tracking_start(float ra_dps, float dec_dps,
                                      float max_expected_dps, uint32_t operation_id);

/* Hot-update the base velocities of the active tracking session (TRACKING_UPDATE, D16/D22).
 * Refused unless TRACKING; never changes MRES/chopper or starts a new session. */
MotorResultCode motors_tracking_update(float ra_dps, float dec_dps);

/* Terminate the active tracking session (TRACKING_STOP, D20): stop, confirm rest, close the
 * session and return to REST.  Refused unless TRACKING. */
MotorResultCode motors_tracking_stop(void);

/* Renewable MoveAxis authorization (D24/D30). */
MotorResultCode motors_move_axis_authorize(int axis, float velocity_dps, uint32_t auth_id);
MotorResultCode motors_move_axis_renew(int axis, uint32_t auth_id);

/* Selectively invalidate renewable manual authorizations and remove only their manual
 * components (communication-session replacement, E467).  Preserves base tracking, unrelated
 * manual components and timed corrections.  Latches a hardware fault if the removal
 * publication fails. */
void motors_invalidate_move_axis_authorizations(void);

/* Explicit operational-limit configuration (CONFIG_LIMITS, C.6): validate the complete
 * four-limit candidate, persist and apply atomically.  Refused unless REST. */
MotorResultCode motors_set_limits(float ra_min, float ra_max, float dec_min, float dec_max);

/* ── Coherent STATE snapshot (D32/E483) ───────────────────────────────────── */

/* One coherent motors-level snapshot for the 18-field STATE response.  Captured in a single
 * pass under the existing locks; the caller serializes the returned copy afterwards. */
typedef struct {
    MotorsStatus status;
    int64_t ra_steps;
    int64_t dec_steps;
    bool position_uncertain;
    bool tracking_maintained;
    bool move_axis_ra_active;
    bool move_axis_dec_active;
    bool pulse_guide_ra_active;
    bool pulse_guide_dec_active;
    bool at_home;
    bool power;
    uint32_t operation_id;
    bool positioning_completed;
    motors_termination_reason_t termination_reason;
    float ra_velocity_dps;   /* admitted commanded reference (E370/E376), signed */
    float dec_velocity_dps;
} motors_state_snapshot_t;

/* Captured in a single pass under the existing locks; the caller serializes the returned
 * copy afterwards.  Returns false when the continuous-session components cannot be captured
 * coherently (the control mutex is unavailable), so the caller never substitutes
 * zero-valued components. */
bool motors_state_snapshot(motors_state_snapshot_t *out);
/* Principal-operation lifecycle observability (D33/E375). */
uint32_t motors_operation_id(void);
bool motors_positioning_completed(void);
motors_termination_reason_t motors_termination_reason(void);

