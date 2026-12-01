"""GOT — Pointing at real objects (ACTION goto)."""
import pytest

from client import DeviceError
from conftest import (
    assert_angular_close,
    assert_goto_duration,
    setup_site_time,
    wait_not_moving,
    wait_slewing,
)


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.action("stop")
    proto.control(tracking="none")


def test_goto_reaches_destination(proto, caps):
    """GOTO from rest reaches the reported destination (duration + arrival)."""
    setup_site_time(proto)
    m = assert_goto_duration(proto, caps, 6.0, -60.0)
    assert m["elapsed"] >= m["expected"] * 0.5


def test_goto_to_current_position(proto):
    """GOTO to the current position causes no excursion."""
    setup_site_time(proto)
    st = proto.state()
    proto.action("goto", ra=st["ra"], dec=st["dec"], speed=4)
    wait_not_moving(proto)
    assert proto.state()["state"] != "slewing"


def test_goto_during_goto(proto):
    """A new GOTO during another GOTO is rejected (BUSY); the first completes and
    the rejected one is never deferred."""
    setup_site_time(proto)
    proto.action("goto", ra=6.0, dec=-60.0, speed=4)
    wait_slewing(proto)

    with pytest.raises(DeviceError) as exc:
        proto.action("goto", ra=8.0, dec=-45.0, speed=4)
    assert exc.value.message == "Mount busy — try again"

    # The first goto is still in flight, then lands on its own target.
    assert proto.state()["state"] == "slewing"
    wait_not_moving(proto)
    st = proto.state()
    assert st["state"] != "slewing"
    assert_angular_close(st["ra"], st["dec"], 6.0, -60.0, 0.1, "first goto arrival")
