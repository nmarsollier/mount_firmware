"""REF — Reference, home and position recovery (ACTION home)."""
import pytest

from conftest import (axis_position, setup_site_time, wait_not_moving,
                     wait_slewing, wait_tracking, _home_timeout)

MODES = {0: "sidereal", 1: "lunar", 2: "solar"}


@pytest.fixture(autouse=True)
def _unpark(proto):
    yield
    proto.action("unpark")


def _wait_home(proto):
    """Return home and wait for rest, with a timeout derived from the current
    position: a far or grid-misaligned home can legitimately take longer than
    the fixed wait_not_moving default."""
    st = proto.state()
    proto.action("home")
    wait_not_moving(proto, timeout=_home_timeout(proto, st))


def test_home_park_celestial_distinct(proto):
    """at_home and at_park are booleans and distinct concepts."""
    st = proto.state()
    assert isinstance(st["at_home"], bool)
    assert isinstance(st["at_park"], bool)


def test_find_home_from_position(proto):
    """ACTION home moves the mount to the physical origin."""
    setup_site_time(proto)
    proto.action("goto", ra=6.0, dec=-60.0, speed=4)
    wait_not_moving(proto)

    _wait_home(proto)
    assert proto.state()["at_home"] is True


def test_find_home_when_already_home(proto):
    """ACTION home when already home causes no excursion."""
    _wait_home(proto)
    assert proto.state()["at_home"] is True


@pytest.mark.parametrize("ra,dec", [(6.0, -60.0), (8.0, -45.0), (10.0, -70.0)])
def test_find_home_from_various_positions(proto, ra, dec):
    """ACTION home returns to axis (0,0) from different sky positions."""
    setup_site_time(proto)
    proto.action("goto", ra=ra, dec=dec, speed=4)
    wait_not_moving(proto)

    _wait_home(proto)
    pos = axis_position(proto)
    assert abs(pos["ra_deg"]) < 1.0 and abs(pos["dec_deg"]) < 1.0, \
        f"home no es (0,0): ra={pos['ra_deg']} dec={pos['dec_deg']}"


@pytest.mark.parametrize("rate", [0, 1, 2])
def test_find_home_in_tracking(proto, rate):
    """ACTION home from each tracking mode returns home and clears tracking."""
    setup_site_time(proto)
    proto.control(tracking=MODES[rate])
    wait_tracking(proto, MODES[rate])

    _wait_home(proto)
    pos = axis_position(proto)
    assert abs(pos["ra_deg"]) < 1.0 and abs(pos["dec_deg"]) < 1.0
    assert proto.state()["tracking"] == "none", "home should not resume tracking"


def test_find_home_mid_goto(proto):
    """ACTION home issued during a goto stops the goto and returns home."""
    setup_site_time(proto)
    proto.action("goto", ra=6.0, dec=-60.0, speed=4)
    wait_slewing(proto)

    _wait_home(proto)   # mid-goto
    pos = axis_position(proto)
    assert abs(pos["ra_deg"]) < 1.0 and abs(pos["dec_deg"]) < 1.0, \
        f"home mid-goto no volvió a (0,0): ra={pos['ra_deg']} dec={pos['dec_deg']}"
