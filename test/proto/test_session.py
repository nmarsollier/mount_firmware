"""SESSION — a long mixed mechanical session stays coherent (MOUNT v4).

The session exercises the mechanical operations available over the wire — a maintained
tracking session, a signed timed correction, finite positioning, park/unpark and a return to
the existing origin — without astronomical site/time, celestial guide directions or tracking
modes (those live in the gateway, D06/D08/D34).  Tracking toward a narrowed operational limit
is covered by test_trk.py (E508) and test_limits.py (E511), so it is not repeated here.
"""
import pytest

from conftest import home_to_origin, wait_not_moving

# Representative mechanical velocities (deg/s).  The exact sidereal/guide rate is chosen by
# the gateway; the firmware executes whatever signed base/correction velocity is admitted.
# The guide velocity must stay within the Fine ceiling (0.26 deg/s) so the correction composes
# with ordinary sidereal tracking without being rejected.
TRACK_DPS = 0.004
GUIDE_DPS = 0.2


@pytest.fixture(autouse=True)
def _unpark(proto):
    yield
    st = proto.state()
    if st["state"] == "parked":
        proto.unpark()   # UNPARK is admitted only from PARKED (D28)


def test_prolonged_mixed_session(proto):
    """Tracking + signed correction + finite positioning + park + return to origin."""
    proto.tracking(TRACK_DPS, 0.0)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True

    # A signed timed correction composes with the base without ending the session (E512).
    proto.pulse_guide("dec", GUIDE_DPS, 300)
    st = proto.state()
    assert st["state"] == "tracking", "tracking lost during a timed correction"
    assert st["tracking_maintained"] is True

    # End tracking, then finite positioning to a signed destination.
    proto.tracking_stop()
    proto.slew_to(6.0, -30.0)
    wait_not_moving(proto)
    st = proto.state()
    assert abs(st["ra_deg"] - 6.0) < 0.05, f"RA {st['ra_deg']} != 6.0"
    assert abs(st["dec_deg"] - (-30.0)) < 0.05, f"DEC {st['dec_deg']} != -30.0"

    proto.stop()
    proto.park()
    assert proto.state()["state"] == "parked"
    proto.unpark()
    assert proto.state()["state"] != "parked"

    # Return to the existing origin (never redefines HOME).
    home_to_origin(proto)
    assert proto.state()["at_home"] is True
