#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * Mount profile — the build-time data that distinguishes one mount from another:
 * mechanical scale, per-axis hardware/limits, and board electronics.
 *
 * Exactly one provider of `mount_profile` is compiled in (see main/CMakeLists.txt);
 * business code reads the struct and never branches on mount names, so the same
 * logic drives a German equatorial or a fork.
 * GPIO and UART numbers are plain ints so this header stays free of driver
 * dependencies.
 */

/* Axis selector used throughout the firmware. */
typedef enum { AXIS_RA = 0, AXIS_DEC = 1 } AxisId;

/* Which mount model the geometry layer implements. */
typedef enum { GEOMETRY_GERMAN = 0, GEOMETRY_FORK = 1 } GeometryKind;

/* Per-axis electronics and mechanics: STEP/DIR GPIO, the dedicated single-wire
 * UART, positive-direction polarity, and the physical + default operational
 * travel limits.  The runtime-configured operational limits are separate and
 * persisted per profile in NVS. */
typedef struct {
    int step_gpio;          /* STEP pulse GPIO                            */
    int dir_gpio;           /* DIR level GPIO                             */
    int uart_num;           /* ESP-IDF UART controller                    */
    int uart_tx_gpio;       /* UART TX into the driver's PDN_UART         */
    int uart_rx_gpio;       /* UART RX from the driver's PDN_UART         */
    int stepcheck_gpio;     /* PCNT step-feedback input GPIO (-1 unused)  */
    bool dir_positive_level;/* DIR level that yields positive rotation    */
    float hard_min_deg;     /* physical travel floor                      */
    float hard_max_deg;     /* physical travel ceiling                    */
    float default_min_deg;  /* operational limit until reconfigured       */
    float default_max_deg;  /* operational limit until reconfigured       */
} AxisHardwareProfile;

/* Board electronics shared by both axes.  The TMC2209 coil currents (IRUN/IHOLD)
 * are common to both drivers, not per axis. */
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

    /* MA10 physical motion parameters (experimental design targets, NOT
     * physically validated).  Effective capabilities are derived centrally from
     * these; the panel consumes the result without duplicating the formulas. */
    float full_step_deg;           /* motor full-step angle                    */
    float gear_ratio;              /* total reduction, motor shaft : axis     */
    uint16_t fine_mres;            /* Fine resolution (external microsteps)   */
    float fine_max_rpm;            /* Fine maximum motor RPM                  */
    uint16_t high_mres;            /* High resolution (external microsteps)   */
    float high_max_rpm;            /* High maximum motor RPM                  */
    float hybrid_threshold_rpm;    /* nominal hybrid chopper return threshold */
    float max_transition_time_s;   /* full 0→max-velocity transition time     */

    bool stepcheck_enabled;        /* PCNT01 step-diagnostic availability      */

    HardwareProfile hardware;       /* board electronics + per-axis data        */
} MountProfile;

extern const MountProfile mount_profile;
