"""GUI — timed corrections (PULSE_GUIDE, MOUNT v6).

PULSE_GUIDE is the signed-velocity timed correction on one axis, admitted while a maintained
tracking session is active (D28).  Celestial direction (north/south/east/west) and guide-rate
configuration moved to the gateway (D34); the firmware executes the explicit signed velocity.
The per-axis active indicator (``pulse_guide_*_active``) replaces the removed ``guiding`` flag.

MA10: ordinary sidereal tracking selects the Fine configuration, so a guide correction above
the active Fine ceiling is rejected.  These tests use a Fine-compatible guide velocity
(GUIDE_DPS); a correction above the Fine ceiling is covered separately.
"""
import pytest

from client import DeviceError, RESULT_INVALID_STATE, RESULT_OUT_OF_RANGE
from conftest import wait_until

GUIDE_DPS = 0.2  # Fine-compatible guide velocity (deg/s), below the Fine ceiling


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def _tracking(proto):
    proto.tracking(0.004, 0.0)
    assert proto.state()["state"] == "tracking"


@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_pulse_guide_axis(proto, axis):
    """A signed timed correction on either axis is accepted during tracking."""
    _tracking(proto)
    proto.pulse_guide(axis, GUIDE_DPS, 100)
    st = proto.state()
    assert st["state"] == "tracking", "timed correction must not end the session"
    proto.tracking_stop()


@pytest.mark.parametrize("velocity", [GUIDE_DPS, -GUIDE_DPS])
def test_pulse_guide_signed_velocity(proto, velocity):
    """Positive and negative signed velocities are both accepted (direction = sign)."""
    _tracking(proto)
    proto.pulse_guide("ra", velocity, 100)
    assert proto.state()["state"] == "tracking"
    proto.tracking_stop()


def test_pulse_duration_controls_correction(proto):
    """A timed correction of valid duration ends (the axis becomes inactive again)."""
    _tracking(proto)
    proto.pulse_guide("ra", GUIDE_DPS, 300)
    wait_until(lambda: proto.state(),
               lambda st: st["pulse_guide_ra_active"] is False,
               2.0, "timed correction to end")
    assert proto.state()["state"] == "tracking"
    proto.tracking_stop()


def test_pulse_guide_ra_and_dec(proto):
    """Simultaneous signed corrections on both axes are accepted."""
    _tracking(proto)
    proto.pulse_guide("ra", GUIDE_DPS, 200)
    proto.pulse_guide("dec", -GUIDE_DPS, 200)
    st = proto.state()
    assert st["state"] == "tracking"
    proto.tracking_stop()


def test_guide_when_parked_rejected(proto):
    """PULSE_GUIDE while parked is rejected (INVALID_STATE)."""
    proto.park()
    with pytest.raises(DeviceError) as exc:
        proto.pulse_guide("ra", GUIDE_DPS, 100)
    assert exc.value.code == RESULT_INVALID_STATE
    proto.unpark()


def test_guide_without_tracking_rejected(proto):
    """PULSE_GUIDE requires an active tracking session (D28)."""
    with pytest.raises(DeviceError) as exc:
        proto.pulse_guide("ra", GUIDE_DPS, 100)
    assert exc.value.code == RESULT_INVALID_STATE


def test_guide_above_fine_ceiling_rejected(proto, caps):
    """A signed velocity above the active Fine ceiling is rejected (OUT_OF_RANGE) during Fine
    tracking; the correction is never silently saturated and never changes the configuration."""
    _tracking(proto)
    with pytest.raises(DeviceError) as exc:
        proto.pulse_guide("ra", caps["fine_velocity_dps"] * 1.5, 100)
    assert exc.value.code == RESULT_OUT_OF_RANGE
    proto.tracking_stop()


def test_guide_velocity_above_ceiling_rejected(proto, caps):
    """A signed velocity above every configuration ceiling is rejected (OUT_OF_RANGE)."""
    _tracking(proto)
    with pytest.raises(DeviceError) as exc:
        proto.pulse_guide("ra", caps["high_velocity_dps"] * 1.5, 100)
    assert exc.value.code == RESULT_OUT_OF_RANGE
    proto.tracking_stop()
