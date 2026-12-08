"""PRK — Park, unpark and session close (PARK/UNPARK, MOUNT v3).

Verifies the D28 PARKED admission table.  While PARKED every movement is rejected with
INVALID_STATE; STOP and the read-only queries (CAPS/STATE/CONFIG_GET) remain available.
UNPARK is the only transition out of PARKED.
"""
import pytest

from client import DeviceError, RESULT_INVALID_STATE


@pytest.fixture(autouse=True)
def _unpark(proto):
    yield
    st = proto.state()
    if st["state"] == "parked":
        proto.unpark()   # UNPARK is admitted only from PARKED (D28)


def _parked_rejects(fn):
    with pytest.raises(DeviceError) as exc:
        fn()
    assert exc.value.code == RESULT_INVALID_STATE


def test_park_from_tracking(proto):
    """Parking from a tracking session stops the mount and sets PARKED."""
    proto.tracking_start(0.004, 0.0, 1.0)
    proto.park()
    assert proto.state()["state"] == "parked"


def test_park_again(proto):
    """Parking an already-parked mount is idempotent (PARK is admitted from PARKED)."""
    proto.park()
    assert proto.state()["state"] == "parked"
    proto.park()
    assert proto.state()["state"] == "parked"


def test_parked_rejects_slew_to(proto):
    proto.park()
    _parked_rejects(lambda: proto.slew_to(6.0, -60.0))


def test_parked_rejects_slew_and_track(proto):
    proto.park()
    _parked_rejects(lambda: proto.slew_and_track(6.0, -60.0, 0.004, 0.0, 1.0))


def test_parked_rejects_tracking_start(proto):
    proto.park()
    _parked_rejects(lambda: proto.tracking_start(0.004, 0.0, 1.0))


def test_parked_rejects_tracking_update(proto):
    proto.park()
    _parked_rejects(lambda: proto.tracking_update(0.004, 0.0))


def test_parked_rejects_tracking_stop(proto):
    proto.park()
    _parked_rejects(lambda: proto.tracking_stop())


def test_parked_rejects_move_axis(proto):
    """PARKED rejects MOVE_AXIS independently on both axes (D28/E501)."""
    proto.park()
    _parked_rejects(lambda: proto.move_axis("ra", 1.0))
    _parked_rejects(lambda: proto.move_axis("dec", 1.0))


def test_parked_rejects_pulse_guide(proto):
    """PARKED rejects PULSE_GUIDE with a valid duration (D28/E501)."""
    proto.park()
    _parked_rejects(lambda: proto.pulse_guide("ra", 0.5, 500))


def test_parked_rejects_set_home(proto):
    """PARKED rejects SET_HOME and must not unpark (D28/C.6/E501)."""
    proto.park()
    _parked_rejects(lambda: proto.set_home())
    assert proto.state()["state"] == "parked"


def test_stop_and_queries_allowed_while_parked(proto):
    """STOP and the read-only queries are permitted while PARKED, and STOP does not unpark."""
    proto.park()
    assert proto.state()["state"] == "parked"
    proto.stop()   # permitted; must not unpark
    assert proto.state()["state"] == "parked"
    assert proto.caps()["name"]
    assert proto.state()["state"] == "parked"
    assert proto.config_get()["config_rev"] >= 0


def test_unpark(proto):
    """Unparking returns to normal operation; only then can the mount move."""
    proto.park()
    assert proto.state()["state"] == "parked"
    proto.unpark()
    assert proto.state()["state"] != "parked"
    proto.slew_to(6.0, -60.0)
    proto.stop()
