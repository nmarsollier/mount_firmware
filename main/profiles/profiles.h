#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * Mount profile — the build-time data that distinguishes one mount from another:
 * mechanical scale, per-axis limits and speeds, and board electronics.
 *
 * Exactly one provider of `mount_profile` is compiled in (see
 * main/CMakeLists.txt); business code reads the struct and never branches on
 * mount names, so the same logic drives a German equatorial or a fork.
 * GPIO and UART numbers are plain ints so this header stays free of driver
 * dependencies.
 */

/* Axis selector used throughout the firmware. */
typedef enum { AXIS_RA = 0, AXIS_DEC = 1 } AxisId;

/* Which mount model the geometry layer implements. */
typedef enum { GEOMETRY_GERMAN = 0, GEOMETRY_FORK = 1 } GeometryKind;

/* Per-axis mechanical data — only what genuinely differs per axis.  The scale
 * (full-step angle, reduction, microstep resolutions) and the speed ceilings are
 * shared by both axes of a mount and live on MountProfile. */
typedef struct {
    bool dir_positive_level;    /* DIR level that yields positive rotation     */
    float hard_min_deg;         /* physical travel floor                       */
    float hard_max_deg;         /* physical travel ceiling                     */
    float default_min_deg;      /* operational limit until reconfigured        */
    float default_max_deg;      /* operational limit until reconfigured        */
} AxisProfile;

/* Time-based slew profile.  A finite slew is a trapezoid (a triangle for short
 * moves) that starts and ends at zero velocity; the acceleration and
 * deceleration magnitudes are constant.  The driver mode follows the fixed Slew
 * configuration (SpreadCycle), independent of distance. */
typedef struct {
    float accel_dps2;           /* slew acceleration magnitude (deg/s^2)       */
    float decel_dps2;           /* slew deceleration magnitude (deg/s^2)       */
} SlewProfile;

/* Per-axis electronics — STEP/DIR GPIO and the dedicated single-wire UART. */
typedef struct {
    int step_gpio;      /* STEP pulse GPIO                    */
    int dir_gpio;       /* DIR level GPIO                     */
    int uart_num;       /* ESP-IDF UART controller            */
    int uart_tx_gpio;   /* UART TX into the driver's PDN_UART */
    int uart_rx_gpio;   /* UART RX from the driver's PDN_UART */
} AxisHardwareProfile;

/* Board electronics shared by both axes of a mount.  The TMC2209 coil currents
 * (IRUN/IHOLD) are common to both drivers, not per axis. */
typedef struct {
    AxisHardwareProfile axes[2];   /* indexed by AxisId             */
    int led_gpio;                  /* status LED                    */
    int buzzer_gpio;               /* event buzzer                  */
    uint8_t irun;                  /* TMC2209 IRUN field (0–31)     */
    uint8_t ihold;                 /* TMC2209 IHOLD field (0–31)    */
} HardwareProfile;

/* The mount profile — a single `const` instance provided at link time. */
typedef struct {
    const char *id;                 /* stable profile identifier              */
    const char *name;               /* human-readable mount name              */
    uint32_t profile_revision;      /* revision of this profile's data        */
    GeometryKind geometry;          /* axis/sky model this mount follows      */
    float ra_reference_offset_deg;  /* RA angle from HOME to the meridian     */

    /* Mechanical scale — shared by both axes (same motor, same reduction).  The
     * full-step angle is a physical motor characteristic; the microstep
     * resolution is fixed per configuration (Fine/Dynamic/Slew, below). */
    float full_step_deg;           /* motor full-step angle                     */
    float gear_ratio;              /* total reduction, motor shaft : axis      */

    /* Speed ceiling — shared by both axes of a mount. */
    float max_slew_dps;            /* slew and HOME speed ceiling              */

    /* Experimental maximum admitted continuous velocity (deg/s), profile-owned and
     * independently configurable per profile.  It bounds the absolute value of every
     * admitted continuous-velocity combination (base, base+manual, base+timed,
     * base+manual+timed, per D22) independently on each axis.  NOT a physically validated
     * maximum safe velocity (bench validation pending). */
    float max_continuous_dps;

    /* Maximum admitted manual (MoveAxis) velocity (deg/s), profile-owned.  It is the
     * functional ceiling for the renewable manual correction, distinct from the mechanical
     * continuous ceiling above. */
    float max_manual_dps;

    /* Fixed mechanical configurations (MA09).  Each configuration pins a physical
     * microstep resolution and a maximum effective angular velocity for the whole
     * session.  The Dynamic and Slew velocity ceilings reuse max_continuous_dps and
     * max_slew_dps respectively (single source of truth); only the Fine ceiling has
     * its own field because it is finer than the continuous ceiling.  Driver mode
     * follows the configuration: StealthChop for Fine/Dynamic, SpreadCycle for Slew. */
    uint16_t fine_mres;            /* Fine resolution (tracking)                  */
    float fine_max_dps;            /* Fine maximum effective velocity             */
    uint16_t dynamic_mres;         /* Dynamic resolution (high-speed tracking)    */
    uint16_t slew_mres;            /* Slew resolution (positioning)               */

    AxisProfile axes[2];           /* per-axis mechanics, indexed by AxisId    */
    SlewProfile slew;              /* acceleration / deceleration profile      */
    HardwareProfile hardware;      /* board electronics                        */
} MountProfile;

extern const MountProfile mount_profile;
