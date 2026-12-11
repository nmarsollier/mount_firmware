"""CDC — externally observable Fine-to-Dynamic promotion (MA09 CP4).

These scenarios exercise the promotion behavior through the public MOUNT v5 operations only —
TRACKING, MOVE_AXIS, PULSE_GUIDE, MOVE_AXIS_RENEW, STOP and STATE — never an internal configuration
field.  A TRACKING rate above the Fine ceiling (0.26 deg/s) promotes the maintained session to
Dynamic; the promotion is observable through the admitted effective velocity (`ra_velocity_dps`).
An active timed correction blocks promotion (OUT_OF_RANGE, D-MA09-03), and rates above the Dynamic
ceiling (2.5 deg/s) are rejected.

Owner-executed (CDC hardware).
"""
import time

import pytest

from client import DeviceError, RESULT_OUT_OF_RANGE
from conftest import wait_until


@pytest.fixture(autouse=True)
def _stop(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def _tracking(proto, ra, dec=0.0):
    proto.tracking(ra, dec)
    assert proto.state()["state"] == "tracking"


def test_promotion_sets_dynamic_velocity(proto):
    """A TRACKING rate requiring Dynamic is admitted and reflected in the effective velocity."""
    _tracking(proto, 0.004)
    proto.tracking(0.5, 0.0)   # promotes Fine -> Dynamic
    st = proto.state()
    assert abs(st["ra_velocity_dps"] - 0.5) < 0.001, \
        f"admitted Dynamic velocity {st['ra_velocity_dps']} != 0.5"
    assert st["tracking_maintained"] is True


def test_subsequent_dynamic_update(proto):
    """After promotion, further TRACKING updates within Dynamic are admitted."""
    _tracking(proto, 0.004)
    proto.tracking(0.5, 0.0)   # promote
    proto.tracking(1.0, 0.0)   # within Dynamic, no downgrade
    st = proto.state()
    assert abs(st["ra_velocity_dps"] - 1.0) < 0.001
    assert st["tracking_maintained"] is True


def test_rate_exceeding_dynamic_rejected(proto):
    """A TRACKING rate above the Dynamic ceiling is rejected non-destructively."""
    _tracking(proto, 0.004)
    with pytest.raises(DeviceError) as exc:
        proto.tracking(3.0, 0.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE
    st = proto.state()
    assert abs(st["ra_velocity_dps"] - 0.004) < 0.0005, "previous base preserved"


def test_saturated_manual_preserved_across_promotion(proto):
    """A saturated manual component survives promotion with its exact applied magnitude."""
    _tracking(proto, 0.004)
    auth = proto.move_axis("ra", 0.3)   # saturated against the Fine ceiling (0.26 - base)
    assert auth > 0
    proto.tracking(0.5, 0.0)   # promote
    st = proto.state()
    assert st["move_axis_ra_active"] is True, "saturated manual preserved"
    # The preserved manual = Fine ceiling (0.26) - sidereal base (0.004178); the effective
    # velocity after promotion = Dynamic base 0.5 + preserved manual.
    expected_manual = 0.26 - 0.004178
    assert abs(st["ra_velocity_dps"] - (0.5 + expected_manual)) < 0.01, \
        f"effective = base 0.5 + saturated manual {expected_manual}, got {st['ra_velocity_dps']}"


def test_renewal_after_promotion(proto):
    """The preserved manual authorization is renewable after promotion."""
    _tracking(proto, 0.004)
    auth = proto.move_axis("ra", 0.2)
    proto.tracking(0.5, 0.0)   # promote
    out = proto.move_axis_renew(auth, 0)
    assert out["ra_outcome"] == 0, "renewal succeeds after promotion"


def test_expiration_after_promotion(proto):
    """The manual authorization still expires at its original deadline after promotion."""
    _tracking(proto, 0.004)
    auth = proto.move_axis("ra", 0.2)
    proto.tracking(0.5, 0.0)   # promote
    time.sleep(0.35)           # beyond the 250 ms authorization lifetime
    out = proto.move_axis_renew(auth, 0)
    assert out["ra_outcome"] == 13, "stale renewal rejected after expiration"


def test_promotion_blocked_by_ra_guide(proto):
    """An active RA timed correction blocks promotion (OUT_OF_RANGE); the effective velocity is
    base + guide (0.104 deg/s) and the guide is preserved."""
    _tracking(proto, 0.004)
    proto.pulse_guide("ra", 0.1, 1000)
    wait_until(lambda: proto.state(), lambda st: st["pulse_guide_ra_active"], 2.0,
               "RA guide active")
    # During the active guide the effective velocity is base (0.004) + guide (0.1) = 0.104.
    assert abs(proto.state()["ra_velocity_dps"] - 0.104) < 0.005, \
        f"effective velocity during guide: {proto.state()['ra_velocity_dps']}"
    with pytest.raises(DeviceError) as exc:
        proto.tracking(0.5, 0.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE
    assert proto.state()["pulse_guide_ra_active"] is True, "guide preserved"
    # After the guide expires, the effective velocity returns to the previous base.
    wait_until(lambda: proto.state(), lambda st: st["pulse_guide_ra_active"] is False, 3.0,
               "guide expiry")
    assert abs(proto.state()["ra_velocity_dps"] - 0.004) < 0.0005, "base velocity restored"


def test_promotion_blocked_by_dec_guide(proto):
    """An active DEC timed correction blocks promotion (OUT_OF_RANGE)."""
    _tracking(proto, 0.004)
    proto.pulse_guide("dec", 0.1, 1000)
    wait_until(lambda: proto.state(), lambda st: st["pulse_guide_dec_active"], 2.0,
               "DEC guide active")
    with pytest.raises(DeviceError) as exc:
        proto.tracking(0.5, 0.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE


def test_no_deferred_promotion_after_guide_expiry(proto):
    """After a blocked promotion and guide expiry, no automatic promotion occurs."""
    _tracking(proto, 0.004)
    proto.pulse_guide("ra", 0.1, 200)
    with pytest.raises(DeviceError) as exc:
        proto.tracking(0.5, 0.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE
    time.sleep(0.5)   # guide expires
    # No automatic promotion: the base is still the Fine rate.
    st = proto.state()
    assert abs(st["ra_velocity_dps"] - 0.004) < 0.0005, "no deferred promotion"


def test_promotion_after_explicit_new_request(proto):
    """After guide expiry, an explicit new TRACKING request promotes."""
    _tracking(proto, 0.004)
    proto.pulse_guide("ra", 0.1, 200)
    with pytest.raises(DeviceError):
        proto.tracking(0.5, 0.0)   # blocked
    time.sleep(0.5)
    proto.tracking(0.5, 0.0)       # explicit new request promotes
    st = proto.state()
    assert abs(st["ra_velocity_dps"] - 0.5) < 0.001


def test_stop_after_promotion(proto):
    """STOP terminates a promoted session cleanly."""
    _tracking(proto, 0.004)
    proto.tracking(0.5, 0.0)   # promote
    proto.stop()
    st = proto.state()
    assert st["state"] in ("ready", "parked")
    assert st["tracking_maintained"] is False
