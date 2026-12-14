"""FINE_HIGH — MA10 Fine/High configuration selection and immutability (MOUNT v6).

Under MA10 the continuous configuration (Fine/High) is selected once at session establishment
from the startup policy and the initial candidate, then immutable for the session: a later
update is saturated to the active ceiling, never promoted or demoted.  The startup policy is
set by SELECT_CONFIG (default Fine) and never reconfigures an active session.  These scenarios
exercise the observable surface — TRACKING, SELECT_CONFIG and STATE — never an internal
configuration field.

Owner-executed (CDC hardware).
"""
import pytest


@pytest.fixture(autouse=True)
def _stop(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def test_default_startup_policy_fine(proto):
    """The startup policy defaults to Fine."""
    assert proto.state()["selected_policy"] == "fine"


def test_tracking_within_fine_selects_fine(proto, caps):
    """A TRACKING candidate that fits Fine selects Fine."""
    proto.tracking(caps["fine_velocity_dps"] * 0.5, 0.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["active_config"] == "fine"
    assert st["tracking_maintained"] is True
    proto.tracking_stop()


def test_tracking_above_fine_selects_high(proto, caps):
    """A TRACKING candidate above the Fine ceiling selects High (never rejected)."""
    proto.tracking(caps["fine_velocity_dps"] * 1.5, 0.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["active_config"] == "high"
    assert abs(st["ra_velocity_dps"] - caps["fine_velocity_dps"] * 1.5) < 0.001
    proto.tracking_stop()


def test_tracking_above_high_saturated(proto, caps):
    """A TRACKING candidate above the High ceiling is saturated to it (never rejected)."""
    proto.tracking(caps["high_velocity_dps"] * 2.0, 0.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["active_config"] == "high"
    assert abs(st["ra_velocity_dps"]) <= caps["high_velocity_dps"] + 1e-6
    proto.tracking_stop()


def test_config_immutable_during_session(proto, caps):
    """A Fine session never promotes: an above-Fine update is saturated to the Fine ceiling."""
    proto.tracking(caps["fine_velocity_dps"] * 0.5, 0.0)   # Fine
    proto.tracking(caps["fine_velocity_dps"] * 1.5, 0.0)   # above Fine, update -> saturated
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["active_config"] == "fine", "configuration is immutable within a session"
    assert abs(st["ra_velocity_dps"]) <= caps["fine_velocity_dps"] + 1e-6
    proto.tracking_stop()


def test_select_config_high_forces_high(proto, caps):
    """SELECT_CONFIG(high) starts the next session in High even for a Fine-sized candidate."""
    proto.select_config("high")
    try:
        st = proto.state()
        assert st["selected_policy"] == "high"
        proto.tracking(caps["fine_velocity_dps"] * 0.5, 0.0)   # fits Fine
        st = proto.state()
        assert st["state"] == "tracking"
        assert st["active_config"] == "high", "High policy starts the session in High"
        proto.tracking_stop()
    finally:
        proto.select_config("fine")


def test_select_config_change_does_not_reconfigure_active(proto, caps):
    """Changing the startup policy never reconfigures an already-active session."""
    proto.tracking(caps["fine_velocity_dps"] * 0.5, 0.0)   # Fine session
    proto.select_config("high")
    try:
        st = proto.state()
        assert st["active_config"] == "fine", "the active session keeps its configuration"
    finally:
        proto.select_config("fine")
    proto.tracking_stop()


def test_active_config_none_at_rest(proto):
    """The active configuration is none while no continuous session is admitted."""
    st = proto.state()
    assert st["active_config"] == "none"
