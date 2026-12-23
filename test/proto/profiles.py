"""Per-mount *expected* values, used ONLY by test_capabilities.py and identity
resolution.

These are the known-good values the firmware must declare via CAPS (MOUNT v6,
ASTRO01_AUDIT.md I.6).  A wrong value fails test_capabilities instead of silently
shifting other tests.  The mechanical scale (gear ratio, full-step angle, canonical
resolution, MRES) is internal and deliberately absent — no test derives a step scale from
these expected values.

The MA10 effective capabilities are the centralized `V_eff` values (minimum of the
configured motor RPM and the STEP-generation budget) and the derived symmetric
acceleration (`high_velocity_dps / max_transition_time_s`); the gateway consumes them
without recomputing the formulas.

`rapid_threshold_dps` is the nominal hybrid-chopper threshold (`6 * hybrid_threshold_rpm /
gear_ratio`).  It is NOT reported by MOUNT v6 (test-only metadata): the continuous-motion test
model uses it to classify each velocity transition as acceleration-limited (rapid) or direct
(fine), matching the firmware's per-axis, per-transition decision.  It must never be treated as a
CAPS field or as a production capability.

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
    "fine_velocity_dps": 0.9282178,
    "high_velocity_dps": 6.9306931,
    "fine_resolution_arcsec": 0.1670792,
    "high_resolution_arcsec": 2.6732673,
    "accel_dps2": 3.4653465,
    "rapid_threshold_dps": 1.9801980,
    "stepcheck_enabled": True,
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
    "fine_velocity_dps": 0.96,
    "high_velocity_dps": 4.2,
    "fine_resolution_arcsec": 0.2025,
    "high_resolution_arcsec": 1.62,
    "accel_dps2": 2.1,
    "rapid_threshold_dps": 1.2,
    "stepcheck_enabled": False,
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
    "fine_velocity_dps": 1.0,
    "high_velocity_dps": 20.0,
    "fine_resolution_arcsec": 6.328125,
    "high_resolution_arcsec": 6.328125,
    "accel_dps2": 10.0,
    "rapid_threshold_dps": 150.0,
    "stepcheck_enabled": False,
    "mechanical_limits_deg": {"ra_min": -180.0, "ra_max": 180.0,
                              "dec_min": -180.0, "dec_max": 180.0},
    "default_limits_deg": {"ra_min": -100.0, "ra_max": 100.0,
                           "dec_min": -150.0, "dec_max": 150.0},
}

# Test — H300 content with the reduction corrected to 300:1 (100:1 harmonic × 3:1 GT2)
# and the PCNT feedback bridge enabled for the stepcheck diagnostic.  Only the
# scale-dependent capability values the reduction drives are overridden; everything
# else is shared with H300.
TEST = dict(H300)
TEST["name"] = "test"
TEST["device_id"] = "test"
TEST["build_profile"] = "test"
TEST["fine_velocity_dps"] = 0.9375
TEST["high_velocity_dps"] = 7.0
TEST["fine_resolution_arcsec"] = 0.16875
TEST["high_resolution_arcsec"] = 2.7
TEST["accel_dps2"] = 3.5
TEST["rapid_threshold_dps"] = 2.0

PROFILES = {"H300": H300, "bft": BFT, "monturita": MONTURITA, "test": TEST}
