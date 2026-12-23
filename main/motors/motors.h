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

#include "profiles.h"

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
 * Renewable MoveAxis authorization lifetime (ms).
 * The gateway renews the authorization approximately every 100 ms.
 * On expiration, the associated manual motion component is removed.
 */
#define MOTORS_MOVE_AXIS_AUTH_MS 250

/*
 * MOTORS_DPS_PER_RPM: degrees-per-second per motor revolution-per-minute
 * (360 deg/rev / 60 s/min = 6).  An axis driven at `rpm` motor turns per
 * minute moves at MOTORS_DPS_PER_RPM * rpm / gear_ratio degrees/second.
 */
#define MOTORS_DPS_PER_RPM        6.0

/*
 * MOTORS_SECONDS_PER_MINUTE: per-minute <-> per-second factor (60 s/min),
 * converting pulse rates (Hz) to/from RPM.
 */
#define MOTORS_SECONDS_PER_MINUTE 60.0

/*
 * Authoritative snapshot of the motors module's view of the mount.
 *
 * Position fields are absolute microstep counters (int64_t) for zero
 * accumulation error.  Derive the position in degrees with
 * motors_steps_to_deg().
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

/* Numeric result codes returned by motors functions. */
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
 * PCNT01 diagnostic (counter A): the generator's cumulative physical-pulse count
 * per axis, incremented once per rising edge in the ISR.  Each value is a raw
 * uint32_t that wraps modulo 2^32; the step-check module extends it to uint64_t.
 * Read as a coherent pair under the generator lock.  Independent of direction,
 * velocity, microstepping and motion mode.
 */
void motors_emitted_pulses(uint32_t *ra_out, uint32_t *dec_out);

/*
 * Derived symmetric acceleration magnitude (deg/s^2): the effective maximum MoveAxis velocity
 * (the High configuration's effective velocity) divided by the configured transition time
 * (`max_transition_time_s`).  0 for an invalid profile.  This is the single authority for curve
 * planning and braking distance, exposed so the protocol can report it without duplicating the
 * derivation.
 */
float motors_accel_dps2(void);

/*
 * Effective per-configuration capabilities (MA10), computed centrally from the physical profile
 * parameters.  `motors_<cfg>_velocity_dps` is the effective continuous velocity ceiling; `_arcsec`
 * is the nominal angular resolution (arcsec/pulse).  These are the authoritative capability values
 * the protocol exposes; the panel never recomputes them.  0 for an invalid configuration.
 */
float motors_fine_max_velocity_dps(void);
float motors_high_max_velocity_dps(void);
float motors_fine_resolution_arcsec(void);
float motors_high_resolution_arcsec(void);

/*
 * Set the continuous-motion startup policy (0 = Fine, 1 = High).  A change never directly
 * reconfigures an active session — it only affects the next continuous session started from REST
 * (a selector change does not promote or restore).  Invalid values are ignored.
 */
void motors_set_startup_policy(int policy);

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

/* True if `status` is a fatal error state (motor fault). */
static inline bool motors_status_is_error(MotorsStatus status) {
    return status == MOTORS_STATUS_ERROR;
}

/* True if `status` is the parked state (movement requires unpark first). */
static inline bool motors_status_is_parked(MotorsStatus status) {
    return status == MOTORS_STATUS_PARKED;
}

/*
 * Arm a PulseGuide correction on one axis.  Requires maintained tracking and no
 * active manual component on either axis (D28/§12); rejected with INVALID_STATE
 * otherwise, never deferred or queued.
 *
 * axis: 0 = RA, 1 = DEC
 * offset_dps: signed angular speed offset in deg/s
 * duration_ms: guide pulse duration in milliseconds
 *
 * Returns MOTOR_ERR_HARDWARE_ERROR if motors are in ERROR state,
 * MOTOR_ERR_NOT_READY without an active TRACKING session.
 */
MotorResultCode motors_pulse_guide_start(int axis, float offset_dps, uint32_t duration_ms);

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

/* Composite finite positioning + maintained tracking (SLEW_AND_TRACK, D17).  The fixed
 * Fine/Dynamic configuration selection is firmware-owned. */
MotorResultCode motors_slew_and_track(float ra_axis_deg, float dec_axis_deg,
                                      float tracking_ra_dps, float tracking_dec_dps,
                                      uint32_t operation_id);

/* Establish/update a maintained continuous tracking session (unified TRACKING, D29).  From
 * REST it establishes a new maintained session; from TRACKING it establishes/updates the base
 * velocities while preserving the admitted manual and timed components.  The complete
 * candidate (signed base velocities) is validated before any side effect.  The fixed
 * configuration selection is firmware-owned. */
MotorResultCode motors_tracking_start(float ra_dps, float dec_dps, uint32_t operation_id);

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
    float ra_velocity_dps;   /* commanded reference (base + manual + timed), signed */
    float dec_velocity_dps;
    int selected_policy;     /* startup policy: 0 Fine, 1 High                        */
    int active_config;       /* active configuration: 0 Fine, 1 High, 2 none          */
    float ra_limited_dps;    /* limited target velocity (saturated base+manual), signed */
    float dec_limited_dps;
    float ra_exec_dps;       /* instantaneous executed velocity (transition), signed    */
    float dec_exec_dps;
    uint32_t measurement_epoch; /* monotonic counter bumped on any measurement-condition
                                   change (guide arm/expiry, manual/base change); the
                                   step-check diagnostic samples it to detect a condition
                                   change between its ~1 Hz ticks. */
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

