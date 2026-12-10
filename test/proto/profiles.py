"""Per-mount *expected* values, used ONLY by test_capabilities.py and identity
resolution.

These are the known-good values the firmware must declare via CAPS (MOUNT v4,
ASTRO01_AUDIT.md I.6).  A wrong value fails test_capabilities instead of silently
shifting other tests.  The mechanical scale (gear ratio, full-step angle, canonical
resolution) is internal and deliberately absent — no test derives a step scale from
these expected values.

Keyed by the protocol ``device_id`` (``H300``, ``bft``); ``build_profile`` maps the
build/CLI name (``H300``) to that device id in one place.  Every field the firmware
publishes through CAPS is listed and validated here.
"""


H300 = {
    "name": "H300",
    "device_id": "H300",
    "build_profile": "H300",
    "geometry": "german",
    "ra_reference_offset_deg": 90.0,
    "max_slew_dps": 6.0,
    "max_continuous_dps": 2.5,
    "max_manual_dps": 2.0,
    "slew": {"accel_dps2": 2.0, "decel_dps2": 2.0},
    "mechanical_limits_deg": {"ra_min": -180.0, "ra_max": 180.0,
                              "dec_min": -180.0, "dec_max": 180.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -150.0, "dec_max": 150.0},
}

BFT = {
    "name": "BFT",
    "device_id": "bft",
    "build_profile": "bft",
    "geometry": "fork",
    "ra_reference_offset_deg": 0.0,
    "max_slew_dps": 4.0,
    "max_continuous_dps": 2.5,
    "max_manual_dps": 2.0,
    "slew": {"accel_dps2": 2.0, "decel_dps2": 2.0},
    "mechanical_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                              "dec_min": -135.0, "dec_max": 50.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -135.0, "dec_max": 50.0},
}

# Monturita — German equatorial, same design and wiring as H300.
MONTURITA = {
    "name": "Monturita",
    "device_id": "monturita",
    "build_profile": "monturita",
    "geometry": "german",
    "ra_reference_offset_deg": 90.0,
    "max_slew_dps": 10.0,
    "max_continuous_dps": 2.5,
    "max_manual_dps": 2.0,
    "slew": {"accel_dps2": 2.0, "decel_dps2": 2.0},
    "mechanical_limits_deg": {"ra_min": -180.0, "ra_max": 180.0,
                              "dec_min": -180.0, "dec_max": 180.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -150.0, "dec_max": 150.0},
}

PROFILES = {"H300": H300, "bft": BFT, "monturita": MONTURITA}
