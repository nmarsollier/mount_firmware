"""STATE — the coherent snapshot the app serves to its clients (MOUNT v6).

STATE exposes executed mechanical positions, the continuous-session component
indicators, the principal-operation lifecycle and the reference velocities.  It
carries no canonical steps, MRES or astronomical coordinates (D32).  A valid
accepted configuration write advances config_rev and CONFIG_GET/STATE agree; a
rejected write does not (E500).  boot identity comes from HANDSHAKE (E502).
"""
import pytest

from client import DeviceError, RESULT_OUT_OF_RANGE


def _limits_close(a, b, tol=1e-3):
    for k in ("ra_min", "ra_max", "dec_min", "dec_max"):
        assert abs(a[k] - b[k]) < tol, f"{k} {a[k]} != {b[k]}"


def test_state_coherent(proto):
    """A single STATE read reports a valid execution state."""
    st = proto.state()
    assert st["state"] in ("ready", "slewing", "tracking", "parked", "error")


def test_state_has_mechanical_position(proto):
    """STATE carries the executed mechanical position in degrees."""
    st = proto.state()
    for key in ("ra_deg", "dec_deg"):
        assert key in st, f"missing {key}"
    assert isinstance(st["ra_deg"], float)
    assert isinstance(st["dec_deg"], float)


def test_state_component_flags_present(proto):
    """The continuous-session and correction indicators are reported, not guessed."""
    st = proto.state()
    for key in ("tracking_maintained", "move_axis_ra_active", "move_axis_dec_active",
                "pulse_guide_ra_active", "pulse_guide_dec_active"):
        assert isinstance(st[key], bool), f"{key} not a bool"


def test_state_lifecycle_fields_present(proto):
    """The principal-operation lifecycle (D33/E375) is reported."""
    st = proto.state()
    assert isinstance(st["operation_id"], int)
    assert isinstance(st["positioning_completed"], bool)
    assert st["termination_reason"] in ("none", "completed", "stopped", "limit", "fault")


def test_state_safety_flags_present(proto):
    """power / at_home / position_uncertain are reported."""
    st = proto.state()
    assert isinstance(st["power"], bool)
    assert isinstance(st["at_home"], bool)
    assert isinstance(st["position_uncertain"], bool)


def test_state_boot_id_matches_handshake(proto):
    """boot_id in STATE matches the HANDSHAKE identity (E502 — CAPS has no boot_id)."""
    assert proto.state()["boot_id"] == proto.boot_id


def test_state_config_rev_is_int(proto):
    """STATE carries the persisted config revision as an integer."""
    assert isinstance(proto.state()["config_rev"], int)


def test_state_fine_high_fields_present(proto):
    """The MA10 Fine/High fields are reported, not guessed (selected policy, active
    configuration, limited target and instantaneous executed velocity)."""
    st = proto.state()
    assert st["selected_policy"] in ("fine", "high")
    assert st["active_config"] in ("fine", "high", "none")
    for key in ("ra_limited_dps", "dec_limited_dps", "ra_exec_dps", "dec_exec_dps"):
        assert isinstance(st[key], float), f"{key} not a float"


@pytest.mark.modify_limits
def test_config_rev_advances_on_accepted_write(proto):
    """A valid CONFIG_LIMITS change advances config_rev; CONFIG_GET and STATE agree (E500).

    A failed assertion must never leave modified operational limits behind: the original
    limits are restored in a finally block.
    """
    before = proto.config_get()
    lim = before["limits"]
    new_ra_min = lim["ra_min"] + 0.5
    new_ra_max = lim["ra_max"] - 0.5
    assert new_ra_min < new_ra_max, "RA operational envelope too narrow to mutate"
    new_limits = {"ra_min": new_ra_min, "ra_max": new_ra_max,
                  "dec_min": lim["dec_min"], "dec_max": lim["dec_max"]}

    try:
        rev = proto.config_limits(new_ra_min, new_ra_max, lim["dec_min"], lim["dec_max"])
        assert rev == before["config_rev"] + 1
        assert proto.config_get()["config_rev"] == rev
        assert proto.state()["config_rev"] == rev
        # Verify all four newly applied limits.
        _limits_close(proto.config_get()["limits"], new_limits)
    finally:
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], lim["dec_max"])

    assert proto.config_get()["config_rev"] == before["config_rev"] + 2
    _limits_close(proto.config_get()["limits"], lim)


@pytest.mark.modify_limits
def test_rejected_config_does_not_advance(proto):
    """A rejected CONFIG_LIMITS neither modifies limits nor advances config_rev (E500)."""
    before = proto.config_get()
    lim = before["limits"]
    with pytest.raises(DeviceError) as exc:
        proto.config_limits(10.0, -10.0, lim["dec_min"], lim["dec_max"])  # min >= max
    assert exc.value.code == RESULT_OUT_OF_RANGE
    after = proto.config_get()
    assert after["config_rev"] == before["config_rev"]
    assert proto.state()["config_rev"] == before["config_rev"]
    _limits_close(after["limits"], lim)
