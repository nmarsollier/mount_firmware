"""TRK — Tracking start, update and stop (MOUNT v3).

Astronomical mode selection and celestial RA stability belong to Go; mechanical execution
(admitted signed velocity, displacement, termination) remains the firmware's responsibility.
"""
import time

import pytest

from client import DeviceError, RESULT_OUT_OF_RANGE
from conftest import wait_until


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def test_tracking_start_establishes_maintained_session(proto):
    proto.tracking_start(0.004, 0.0, 1.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    proto.tracking_stop()
    assert proto.state()["state"] == "ready"


def test_tracking_update_changes_base(proto):
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.tracking_update(0.008, 0.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert abs(st["ra_velocity_dps"] - 0.008) < 0.001
    proto.tracking_stop()


def test_tracking_stop_returns_to_ready(proto):
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.tracking_stop()
    st = proto.state()
    assert st["state"] == "ready"
    assert st["tracking_maintained"] is False


def test_tracking_restart_after_stop(proto):
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.tracking_stop()
    assert proto.state()["state"] == "ready"
    proto.tracking_start(0.004, 0.0, 1.0)
    assert proto.state()["state"] == "tracking"
    proto.tracking_stop()


def _assert_displacement(proto, velocity, window):
    """Assert the executed displacement matches `velocity * window` within ±3% (E510).

    Uses an absolute-error form so negative (signed) velocities have the same bounds.
    """
    proto.tracking_start(velocity, 0.0, 1.0)
    start = proto.state()["ra_deg"]
    time.sleep(window)
    end = proto.state()["ra_deg"]
    proto.tracking_stop()
    delta = end - start
    expected = velocity * window
    assert abs(delta - expected) <= 0.03 * abs(expected), \
        f"RA displaced {delta:.6f}°, expected ~{expected:.6f}° (±3%)"


def test_tracking_executed_displacement(proto):
    """Tracking executes the admitted signed velocity (mechanical displacement, ±3%)."""
    _assert_displacement(proto, 0.5, 3.0)


def test_tracking_low_velocity_displacement(proto):
    """A low tracking velocity still produces measurable mechanical displacement (±3%)."""
    _assert_displacement(proto, 0.02, 5.0)


def test_tracking_signed_velocity(proto):
    """A negative admitted base velocity produces signed displacement (RA decreases)."""
    _assert_displacement(proto, -0.5, 2.0)


def test_tracking_sustained_with_state_queries(proto):
    """Tracking survives the historical ~5 s of interleaved STATE queries."""
    proto.tracking_start(0.004, 0.0, 1.0)
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        assert proto.state()["state"] == "tracking"
        time.sleep(0.25)
    proto.tracking_stop()


def test_rejected_update_preserves_session(proto):
    """A rejected TRACKING_UPDATE preserves the active session and the admitted velocity."""
    proto.tracking_start(0.004, 0.0, 1.0)
    with pytest.raises(DeviceError) as exc:
        proto.tracking_update(10.0, 0.0)   # > 2.5 deg/s ceiling
    assert exc.value.code == RESULT_OUT_OF_RANGE
    st = proto.state()
    assert st["state"] == "tracking", "a rejected update must not end the session"
    assert abs(st["ra_velocity_dps"] - 0.004) < 0.001, \
        "a rejected update must preserve the admitted velocity"
    proto.tracking_stop()


@pytest.mark.modify_limits
def test_tracking_terminates_at_limit(proto):
    """Tracking toward a narrowed operational limit terminates at REST with LIMIT (D18/E508)."""
    cfg = proto.config_get()
    lim = cfg["limits"]
    pos = proto.state()["ra_deg"]
    new_ra_max = pos + 2.0
    assert new_ra_max < lim["ra_max"], "the test limit must genuinely narrow the envelope"
    try:
        proto.config_limits(lim["ra_min"], new_ra_max, lim["dec_min"], lim["dec_max"])
        proto.tracking_start(0.5, 0.0, 1.0)   # drive RA positive toward the limit
        wait_until(lambda: proto.state(),
                   lambda st: st["state"] == "ready" and st["termination_reason"] == "limit",
                   20, "tracking to terminate at the operational limit")
        st = proto.state()
        assert st["state"] == "ready"
        assert st["tracking_maintained"] is False
        assert st["termination_reason"] == "limit"
        assert st["ra_deg"] <= new_ra_max + 0.1, f"RA passed the limit: {st['ra_deg']}"
    finally:
        proto.stop()
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], lim["dec_max"])
