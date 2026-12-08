"""LIMITS — operational limit configuration and enforcement (CONFIG_LIMITS, MOUNT v3).

Both tests modify operational limits and run only with --allow-limit-modification.
"""
import time

import pytest

from client import DeviceError, RESULT_OUT_OF_RANGE


pytestmark = pytest.mark.modify_limits


def _limits_close(a, b, tol=1e-3):
    for k in ("ra_min", "ra_max", "dec_min", "dec_max"):
        assert abs(a[k] - b[k]) < tol, f"{k} {a[k]} != {b[k]}"


def test_config_limits_applied_and_restored(proto):
    """A valid CONFIG_LIMITS change is applied atomically and restored."""
    before = proto.config_get()
    lim = before["limits"]
    new_dec_min = lim["dec_min"] + 1.0
    assert new_dec_min < lim["dec_max"], "DEC envelope too narrow to mutate"
    try:
        rev = proto.config_limits(lim["ra_min"], lim["ra_max"], new_dec_min, lim["dec_max"])
        assert rev == before["config_rev"] + 1
        assert abs(proto.config_get()["limits"]["dec_min"] - new_dec_min) < 1e-3
    finally:
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], lim["dec_max"])
    _limits_close(proto.config_get()["limits"], lim)


def test_config_limits_rejects_inverted(proto):
    """A min >= max candidate is OUT_OF_RANGE and changes nothing."""
    before = proto.config_get()
    lim = before["limits"]
    with pytest.raises(DeviceError) as exc:
        proto.config_limits(10.0, -10.0, lim["dec_min"], lim["dec_max"])
    assert exc.value.code == RESULT_OUT_OF_RANGE
    after = proto.config_get()
    assert after["config_rev"] == before["config_rev"]
    _limits_close(after["limits"], lim)


def test_dec_move_axis_stops_at_limit(proto):
    """DEC MoveAxis stops at a newly configured operational limit (E511).

    The manual correction is renewed with its original authorization id until the limit
    terminates it — authorization expiry must not substitute for limit enforcement.
    """
    cfg = proto.config_get()
    lim = cfg["limits"]
    pos = proto.state()["dec_deg"]
    new_dec_max = pos + 2.0
    assert new_dec_max < lim["dec_max"], "the test limit must genuinely narrow the envelope"
    try:
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], new_dec_max)
        dec_auth = proto.move_axis("dec", 1.0)   # drive DEC positive toward the limit
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            st = proto.state()
            if st["state"] == "ready" and st["termination_reason"] == "limit":
                break
            proto.move_axis_renew(0, dec_auth)   # renew DEC only, keep the correction alive
            time.sleep(0.1)
        st = proto.state()
        assert st["state"] == "ready"
        assert st["termination_reason"] == "limit"
        assert st["dec_deg"] <= new_dec_max + 0.1, f"DEC passed the limit: {st['dec_deg']}"
    finally:
        proto.stop()
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], lim["dec_max"])
