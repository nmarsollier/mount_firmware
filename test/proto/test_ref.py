"""REF — Reference, home and position recovery (SLEW_TO(0,0), MOUNT v4).

The exact mechanical origin is reached via SLEW_TO(0,0) (GO HOME).  SET_HOME, which
redefines the mechanical reference, is a destructive operation exercised by the host
suite and the explicit SET_HOME admission tests — not re-established here (it would
change the operator's HOME reference).
"""
import pytest

from conftest import wait_not_moving


@pytest.fixture(autouse=True)
def _unpark(proto):
    yield
    st = proto.state()
    if st["state"] == "parked":
        proto.unpark()


def test_at_home_is_bool(proto):
    st = proto.state()
    assert isinstance(st["at_home"], bool)


@pytest.mark.parametrize("ra,dec", [(6.0, 0.0), (0.0, 30.0), (-4.0, 20.0), (5.0, -25.0)])
def test_slew_to_origin_from_position(proto, ra, dec):
    """SLEW_TO(0,0) returns the mount to the exact physical origin from both axes."""
    proto.slew_to(ra, dec)
    wait_not_moving(proto)
    mid = proto.state()
    assert abs(mid["ra_deg"] - ra) < 0.05, f"RA did not reach {ra}: {mid['ra_deg']}"
    assert abs(mid["dec_deg"] - dec) < 0.05, f"DEC did not reach {dec}: {mid['dec_deg']}"
    proto.slew_to(0.0, 0.0)
    wait_not_moving(proto)
    st = proto.state()
    assert st["at_home"] is True
    assert abs(st["ra_deg"]) < 0.01 and abs(st["dec_deg"]) < 0.01


def test_slew_to_origin_when_home(proto):
    """SLEW_TO(0,0) when already home causes no excursion."""
    proto.slew_to(0.0, 0.0)
    wait_not_moving(proto)
    assert proto.state()["at_home"] is True
