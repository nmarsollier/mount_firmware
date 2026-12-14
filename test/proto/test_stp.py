"""STP — Stop and cancellation (STOP, MOUNT v6)."""
import pytest

from client import DeviceError, RESULT_INVALID_STATE
from conftest import axis_position, wait_not_moving, wait_slewing, wait_until


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def test_stop_stops_slew(proto):
    """STOP halts an in-progress slew."""
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    proto.stop()
    wait_not_moving(proto)
    assert proto.state()["state"] != "slewing"


def test_repeat_stop_when_quiet(proto):
    """Repeating STOP while quiet is safe and idempotent."""
    for _ in range(3):
        proto.stop()
    assert proto.state()["state"] != "slewing"


def test_move_again_after_stop(proto):
    """After a STOP the mount can move again."""
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    proto.stop()
    wait_not_moving(proto)
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    proto.stop()
    wait_not_moving(proto)


def test_stop_clears_tracking(proto):
    """STOP clears an active tracking session."""
    proto.tracking(0.004, 0.0)
    proto.stop()
    st = proto.state()
    assert st["state"] == "ready"
    assert st["tracking_maintained"] is False


def test_stop_preserves_position(proto):
    """A graceful STOP drains the in-flight trajectory and keeps position_uncertain false.

    The precondition — actual displacement before STOP — is established so the STOP
    interrupts a move that is genuinely in progress (E509).
    """
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    start = axis_position(proto)["ra_deg"]
    wait_until(lambda: axis_position(proto)["ra_deg"], lambda p: p != start, 10,
               "RA to actually move")
    proto.stop()
    wait_not_moving(proto)
    assert proto.state()["position_uncertain"] is False, \
        "a graceful STOP must keep the executed position exact"


def test_stop_controlled_deceleration_defers_next_op(proto):
    """A STOP during a rapid slew installs a controlled deceleration (MA10 CP3), so a new finite
    operation is rejected (INVALID_STATE) until the deceleration completes and the mount rests."""
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    start = axis_position(proto)["ra_deg"]
    wait_until(lambda: axis_position(proto)["ra_deg"], lambda p: p != start, 10,
               "RA to actually move")
    proto.stop()
    # The controlled stop is still decelerating: a new finite operation is rejected, never
    # silently overwriting the stopping trajectory.
    with pytest.raises(DeviceError) as exc:
        proto.slew_to(30.0, 0.0)
    assert exc.value.code == RESULT_INVALID_STATE
    wait_not_moving(proto)
    # Once the controlled stop completes, a new finite operation runs cleanly.
    proto.slew_to(30.0, 0.0)
    wait_slewing(proto)
    proto.stop()
    wait_not_moving(proto)
    assert proto.state()["state"] != "slewing"


def test_repeat_idle_stop_preserves_lifecycle(proto):
    """Repeated idle STOP does not move the mount or fabricate a termination outcome."""
    proto.slew_to(5.0, 0.0)
    wait_not_moving(proto)
    term = proto.state()["termination_reason"]
    for _ in range(3):
        proto.stop()
    st = proto.state()
    assert st["state"] == "ready"
    assert st["termination_reason"] == term, "idle STOP must not rewrite the outcome"


def test_stop_then_park(proto):
    """STOP followed by PARK leaves the mount parked."""
    proto.tracking(0.004, 0.0)
    proto.stop()
    proto.park()
    assert proto.state()["state"] == "parked"
    proto.unpark()
