"""CAPS — device identity and capabilities for the gateway translation (MOUNT v6).

This is the ONE test that knows the specific mount it is validating: it checks
every parameter the firmware declares against the independent expected values in
profiles.py (``expected_profile``).  If the firmware reports a wrong capability or
parameter this test fails — which is why it is never subject to capability-driven
deselection, and why a wrongly-declared capability cannot silently hide a
regression by excluding other tests.  MOUNT v6 exposes mechanical capabilities only
(D31): no gear reduction, full-step angle, canonical resolution, MRES or speed tables.
"""


def _assert_close(got, want, label, tol=1e-3):
    assert abs(got - want) < tol, f"{label} {got} != expected {want}"


def _assert_dict_close(got, want, label):
    for k, w in want.items():
        assert abs(got[k] - w) < 1e-3, f"{label}.{k} {got[k]} != expected {w}"


def test_capabilities_identity(expected_profile, caps):
    """CAPS reports the profile's identity and protocol version."""
    assert caps["proto"] == 6
    assert caps["device_type"] == "mount"
    assert caps["name"] == expected_profile["name"]
    assert caps["device_id"] == expected_profile["device_id"]
    assert isinstance(caps["boot_id"], int) and caps["boot_id"] != 0
    assert isinstance(caps["firmware_version"], str) and caps["firmware_version"]


def test_capabilities_geometry(expected_profile, caps):
    """CAPS reports the mount geometry."""
    assert caps["geometry"] == expected_profile["geometry"]


def test_capabilities_reference_offset(expected_profile, caps):
    """CAPS reports the mechanical RA reference offset (D01)."""
    _assert_close(caps["ra_reference_offset_deg"],
                  expected_profile["ra_reference_offset_deg"], "ra_reference_offset_deg")


def test_capabilities_fine_high_velocity(expected_profile, caps):
    """CAPS reports the effective Fine/High continuous velocity ceilings (MA10)."""
    _assert_close(caps["fine_velocity_dps"],
                  expected_profile["fine_velocity_dps"], "fine_velocity_dps")
    _assert_close(caps["high_velocity_dps"],
                  expected_profile["high_velocity_dps"], "high_velocity_dps")


def test_capabilities_fine_high_resolution(expected_profile, caps):
    """CAPS reports the nominal Fine/High angular resolution (arcsec/pulse, MA10)."""
    _assert_close(caps["fine_resolution_arcsec"],
                  expected_profile["fine_resolution_arcsec"], "fine_resolution_arcsec")
    _assert_close(caps["high_resolution_arcsec"],
                  expected_profile["high_resolution_arcsec"], "high_resolution_arcsec")


def test_capabilities_acceleration(expected_profile, caps):
    """CAPS reports the derived symmetric acceleration (MA10)."""
    _assert_close(caps["accel_dps2"], expected_profile["accel_dps2"], "accel_dps2")


def test_capabilities_limits(expected_profile, caps):
    """CAPS reports the mechanical and default operational limits."""
    _assert_dict_close(caps["mechanical_limits_deg"],
                       expected_profile["mechanical_limits_deg"], "mechanical_limits_deg")
    _assert_dict_close(caps["default_limits_deg"],
                       expected_profile["default_limits_deg"], "default_limits_deg")


def test_capabilities_boot_id_stable(proto, caps):
    """boot_id is stable across requests within a boot."""
    assert proto.caps()["boot_id"] == caps["boot_id"]
