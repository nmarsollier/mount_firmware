"""Per-mount *expected* values, used ONLY by test_capabilities.py and identity
resolution.

These are the known-good values the firmware must declare via CAPABILITIES.  A
wrong value fails test_capabilities instead of silently shifting other tests.

Keyed by the protocol ``device_id`` (``nrm-ha``, ``bft``); ``build_profile`` maps
the build/CLI name (``nrm_ha``) to that device id in one place.  Every field the
firmware publishes through CAPABILITIES is listed and validated here; nothing
else in the suite reads these static values.
"""

# MoveAxis predefined speeds are global (not per-profile): 2x, 8x, 32x, 128x and
# 256x sidereal.  Derived here once from the sidereal constant so the three
# profiles share one reference instead of three identical tables.
_SIDEREAL_DPS = 0.004178074
MOVE_AXIS_SPEEDS_DPS = [_SIDEREAL_DPS * m for m in (2, 8, 32, 128, 256)]
MOVE_AXIS_MAX_DPS = 2.0


NRM_HA = {
    "name": "NRM-HA",
    "device_id": "nrm-ha",
    "build_profile": "nrm_ha",
    "geometry": "german",
    "gear_ratio": 300.0,
    "full_step_deg": 0.9,
    "canonical_microsteps": 256,
    "slew_speeds_dps": [1.0, 3.0, 4.5, 6.0],
    "move_axis_speeds_dps": MOVE_AXIS_SPEEDS_DPS,
    "move_axis_max_dps": MOVE_AXIS_MAX_DPS,
    "slew": {
        "accel_dps2": 2.0,
        "decel_dps2": 2.0,
        "gentle_distance_deg": 8.0,
    },
    "mechanical_limits_deg": {"ra_min": -180.0, "ra_max": 180.0,
                              "dec_min": -180.0, "dec_max": 180.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -150.0, "dec_max": 150.0},
    "meridian_flip": True,
}

BFT = {
    "name": "BFT",
    "device_id": "bft",
    "build_profile": "bft",
    "geometry": "fork",
    "gear_ratio": 500.0,
    "full_step_deg": 1.8,
    "canonical_microsteps": 256,
    # max_slew_dps 4 °/s → 4/6, 2, 3, 4 (the firmware prints 4/6 as "0.667").
    "slew_speeds_dps": [0.667, 2.0, 3.0, 4.0],
    "move_axis_speeds_dps": MOVE_AXIS_SPEEDS_DPS,
    "move_axis_max_dps": MOVE_AXIS_MAX_DPS,
    "slew": {
        "accel_dps2": 2.0,
        "decel_dps2": 2.0,
        "gentle_distance_deg": 8.0,
    },
    "mechanical_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                              "dec_min": -135.0, "dec_max": 50.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -135.0, "dec_max": 50.0},
    "meridian_flip": False,
}

# Monturita — German equatorial, same design and wiring as NRM-HA.
MONTURITA = {
    "name": "Monturita",
    "device_id": "monturita",
    "build_profile": "monturita",
    "geometry": "german",
    "gear_ratio": 4.0,
    "full_step_deg": 1.8,
    "canonical_microsteps": 256,
    # max_slew_dps 10 °/s → 10/6, 5, 7.5, 10.
    "slew_speeds_dps": [1.667, 5.0, 7.5, 10.0],
    "move_axis_speeds_dps": MOVE_AXIS_SPEEDS_DPS,
    "move_axis_max_dps": MOVE_AXIS_MAX_DPS,
    "slew": {
        "accel_dps2": 2.0,
        "decel_dps2": 2.0,
        "gentle_distance_deg": 8.0,
    },
    "mechanical_limits_deg": {"ra_min": -180.0, "ra_max": 180.0,
                              "dec_min": -180.0, "dec_max": 180.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -150.0, "dec_max": 150.0},
    "meridian_flip": True,
}

PROFILES = {"nrm-ha": NRM_HA, "bft": BFT, "monturita": MONTURITA}
