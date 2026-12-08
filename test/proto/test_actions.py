"""ACT — Absolute finite positioning and the SlewAndTrack composite (MOUNT v3).

Relative movement was removed (D14): the gateway computes absolute destinations, so these
tests exercise SLEW_TO signed absolute positioning on both axes and the SLEW_AND_TRACK
composite (positioning followed by maintained tracking).
"""
import pytest

from conftest import wait_not_moving


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


@pytest.mark.parametrize("ra,dec", [(5.0, 0.0), (0.0, 5.0), (-5.0, -3.0)])
def test_slew_to_signed_absolute(proto, ra, dec):
    """SLEW_TO reaches a signed absolute destination on both axes."""
    proto.slew_to(ra, dec)
    wait_not_moving(proto)
    st = proto.state()
    assert abs(st["ra_deg"] - ra) < 0.05, f"RA {st['ra_deg']} != {ra}"
    assert abs(st["dec_deg"] - dec) < 0.05, f"DEC {st['dec_deg']} != {dec}"


def test_slew_and_track_composite(proto):
    """SLEW_AND_TRACK positions then establishes maintained tracking."""
    proto.slew_and_track(5.0, 3.0, 0.004, 0.0, 1.0)
    wait_not_moving(proto)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    assert st["positioning_completed"] is True
    assert abs(st["ra_deg"] - 5.0) < 0.05
    assert abs(st["dec_deg"] - 3.0) < 0.05
    proto.tracking_stop()
