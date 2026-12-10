"""MAN — Manual movement with renewable authorization (MOVE_AXIS + MOVE_AXIS_RENEW).

MOVE_AXIS returns the originating authorization id; the original id is renewed with one
combined MOVE_AXIS_RENEW request (never by re-issuing MOVE_AXIS).  The 250 ms lifetime is
experimental; without renewal the manual correction expires.
"""
import time

import pytest

from client import DeviceError, RESULT_INVALID_AUTHORIZATION
from conftest import wait_manual_active, wait_not_moving


@pytest.fixture(autouse=True)
def _stop(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def test_move_axis_constant_speed(proto):
    """MOVE_AXIS moves RA at constant speed under renewable authorization."""
    auth = proto.move_axis("ra", 1.0)
    assert auth > 0, "MOVE_AXIS must return the originating authorization id"
    wait_manual_active(proto, "ra")
    proto.move_axis("ra", 0.0)   # cancel this axis
    wait_not_moving(proto)
    assert proto.state()["move_axis_ra_active"] is False, "the manual component must be cleared"


def test_move_axis_combined_renewal(proto):
    """The original authorization id is renewed with one combined request (no re-issue)."""
    ra_auth = proto.move_axis("ra", 1.0)
    wait_manual_active(proto, "ra")
    for _ in range(5):
        time.sleep(0.1)
        res = proto.move_axis_renew(ra_auth, 0)
        assert res["ra_outcome"] == 0
        assert res["dec_outcome"] == 0
    proto.move_axis("ra", 0.0)
    wait_not_moving(proto)


def test_move_axis_expiry_without_renewal(proto):
    """Without renewal the manual correction expires and cannot be renewed afterward."""
    ra_auth = proto.move_axis("ra", 1.0)
    wait_manual_active(proto, "ra")
    time.sleep(0.5)   # > 250 ms lifetime, no renewal
    st = proto.state()
    assert st["move_axis_ra_active"] is False, "manual correction must expire"
    res = proto.move_axis_renew(ra_auth, 0)
    assert res["ra_outcome"] == 13   # expired authorization is not renewable


def test_move_axis_independent_axes(proto):
    """Per-axis authorizations are independent (cancelling RA preserves DEC)."""
    ra_auth = proto.move_axis("ra", 0.5)
    dec_auth = proto.move_axis("dec", 0.5)
    wait_manual_active(proto, "ra")
    wait_manual_active(proto, "dec")
    proto.move_axis("ra", 0.0)   # cancel RA only
    st = proto.state()
    assert st["move_axis_ra_active"] is False
    assert st["move_axis_dec_active"] is True, "DEC must keep moving"
    proto.move_axis("dec", 0.0)
    wait_not_moving(proto)
