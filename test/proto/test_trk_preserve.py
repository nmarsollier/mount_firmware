"""TRK_PRESERVE — auxiliary corrections never lose the maintained tracking session.

During a maintained session, MOVE_AXIS (manual) and PULSE_GUIDE (timed) compose with the
base velocity without ending the session (E512).
"""
import pytest

from conftest import wait_until


@pytest.fixture(autouse=True)
def _stop(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_manual_correction_preserves_tracking(proto, axis):
    """A manual correction on either axis preserves the maintained session."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.move_axis(axis, 0.5)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    proto.move_axis(axis, 0.0)
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


def test_simultaneous_manual_corrections(proto):
    """Simultaneous manual corrections on both axes preserve the session."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.move_axis("ra", 0.3)
    proto.move_axis("dec", -0.3)
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st["move_axis_ra_active"] is True
    assert st["move_axis_dec_active"] is True
    proto.move_axis("ra", 0.0)
    proto.move_axis("dec", 0.0)
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


@pytest.mark.parametrize("axis,vel", [("ra", 0.5), ("ra", -0.5), ("dec", 0.5), ("dec", -0.5)])
def test_signed_timed_correction_preserves_tracking(proto, axis, vel):
    """A signed timed correction on either axis preserves the maintained session."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.pulse_guide(axis, vel, 200)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    active = st["pulse_guide_ra_active"] if axis == "ra" else st["pulse_guide_dec_active"]
    assert active is True
    proto.tracking_stop()


def test_manual_cancellation_preserves_tracking(proto):
    """Manual cancellation (and redundant cancellation) preserves the maintained session."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.move_axis("ra", 0.5)
    proto.move_axis("ra", 0.0)   # cancel; tracking remains
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st["move_axis_ra_active"] is False
    proto.move_axis("ra", 0.0)   # redundant cancellation is harmless
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


@pytest.mark.parametrize("axis,key", [("ra", "pulse_guide_ra_active"),
                                      ("dec", "pulse_guide_dec_active")])
def test_pulse_guide_expiry_preserves_tracking(proto, axis, key):
    """A timed correction that runs to its natural end leaves the maintained session intact."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.pulse_guide(axis, 0.5, 300)
    wait_until(lambda: proto.state(),
               lambda st: st[key] is False,
               2.0, f"{axis} timed correction to expire")
    st = proto.state()
    assert st["state"] == "tracking", "timed-correction expiry must not end the session"
    assert st["tracking_maintained"] is True
    proto.tracking_stop()


def test_manual_cancellation_preserves_timed_correction(proto):
    """Cancelling a manual correction does not cancel an unrelated timed correction (E512)."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.pulse_guide("dec", 0.5, 1000)   # timed correction on DEC
    proto.move_axis("ra", 0.5)            # manual correction on RA
    proto.move_axis("ra", 0.0)            # cancel the manual correction (RA only)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    assert st["pulse_guide_dec_active"] is True, \
        "cancelling the RA manual correction must not cancel the DEC timed correction"
    proto.tracking_stop()
