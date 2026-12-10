"""Physical-position diagnostic — short, independently runnable scenarios (MOUNT v4).

These tests **do not redefine HOME** and **do not clear ``position_uncertain``**: they use
``home_to_origin`` (SLEW_TO(0,0)) exclusively to return to the existing origin.  Each scenario
is independent so the operator can compare the physical initial/final position against external
marks (the physical comparison is the operator's, not these tests').

The assertions verify the executed degree counters: each leg reaches the expected displacement,
symmetric scenarios net to ~zero BEFORE home, and home lands the counters on the origin.  A
counter that returns to zero does NOT prove the physical axes returned.

The step-precision and microstep-resolution observations of the historical suite (canonical
step counts, the slew speed table, the active-resolution quantum) are internal to the firmware
and no longer on the wire (D31/D32); they are covered by the host harness.  The diagnostic
register is printed at the end of each test (visible with ``pytest -s``):

    python3 -m pytest -s -q "test_position_diagnostic.py::test_diag_slew_round_trip[ra]"
    python3 -m pytest -s -q test_position_diagnostic.py::test_diag_move_axis_continuous
"""
import json
import time

import pytest

from conftest import axis_position, home_to_origin, wait_not_moving, wait_until

# The MoveAxis functional ceiling (deg/s), distinct from max_continuous_dps (D31/E520).  The
# diagnostic drives at a conservative fraction of this ceiling.
_MOVE_AXIS_MAX_DPS = 2.0

_DELTA_DEG = 3.0          # short round-trip displacement (degrees)
_REPEATS = 3              # repeats of the slew round-trip scenario
_NET_ZERO_DEG_TOL = 0.05  # a symmetric round-trip must net to <= this
_HOME_DEG_TOL = 0.01      # home must land within this of the origin


def _snapshot(proto):
    st = proto.state()
    return {
        "ra_deg": st["ra_deg"],
        "dec_deg": st["dec_deg"],
        "state": st["state"],
        "hardware_fault": st["state"] == "error",
        "position_uncertain": st["position_uncertain"],
    }


def _headroom(proto, axis):
    """Available travel (degrees) in each direction from the current position, per the
    effective operational limits."""
    lim = proto.config_get()["limits"]
    pos = proto.state()
    if axis == "ra":
        pos_v, lo, hi = pos["ra_deg"], lim["ra_min"], lim["ra_max"]
    else:
        pos_v, lo, hi = pos["dec_deg"], lim["dec_min"], lim["dec_max"]
    return hi - pos_v, pos_v - lo   # (positive headroom, negative headroom)


def _round_trip_delta(proto, axis, want):
    """A positive delta for a +want/-want round-trip within the effective limits.  Skips the
    test when there is not enough travel."""
    pos_h, neg_h = _headroom(proto, axis)
    delta = min(want, pos_h - 0.5, neg_h - 0.5)
    if delta <= 0.0 or delta < 0.2:
        pytest.skip(f"no travel on {axis} for a round-trip of {want}° "
                    f"(available +{pos_h:.2f}/-{neg_h:.2f}°)")
    return delta


def _slew_axis_and_confirm(proto, axis, delta):
    """Move `axis` by `delta` degrees (single-axis absolute) and confirm the executed
    displacement reached the expected value."""
    key = "ra_deg" if axis == "ra" else "dec_deg"
    start = axis_position(proto)[key]
    pos = axis_position(proto)
    if axis == "ra":
        proto.slew_to(start + delta, pos["dec_deg"])
    else:
        proto.slew_to(pos["ra_deg"], start + delta)
    wait_not_moving(proto)
    got = axis_position(proto)[key] - start
    assert abs(got - delta) < 0.05, (
        f"move {axis} {delta}°: got {got:.5f}° expected {delta:.5f}°")
    return got


def _assert_net_zero(proto, rec):
    """The symmetric scenario must leave net-zero displacement BEFORE home."""
    st = proto.state()
    dra = st["ra_deg"] - rec["start"]["ra_deg"]
    ddec = st["dec_deg"] - rec["start"]["dec_deg"]
    assert abs(dra) <= _NET_ZERO_DEG_TOL and abs(ddec) <= _NET_ZERO_DEG_TOL, (
        f"{rec['scenario']}: non-zero net displacement BEFORE home "
        f"(Δra={dra:.5f}°, Δdec={ddec:.5f}°)\nregister={rec}")


def _assert_at_origin(proto, rec):
    """After home, the counters are at the origin and the mount is rested and safe."""
    st = proto.state()
    assert abs(st["ra_deg"]) <= _HOME_DEG_TOL and abs(st["dec_deg"]) <= _HOME_DEG_TOL, (
        f"{rec['scenario']}: HOME did not leave the origin "
        f"(ra_deg={st['ra_deg']}, dec_deg={st['dec_deg']})\nregister={rec}")
    assert st["state"] == "ready", f"{rec['scenario']}: state {st['state']}\nregister={rec}"
    assert st["position_uncertain"] is False, f"{rec['scenario']}: position_uncertain\nregister={rec}"


def _report(rec):
    """Print the diagnostic register (visible with ``pytest -s``)."""
    print(f"\n[diag] {rec['scenario']}")
    print(json.dumps(rec, indent=2))


# ── A. slew round-trip (out and back) ───────────────────────────────────────

@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_diag_slew_round_trip(proto, caps, axis):
    """A. Repeated out-and-back slews, without redefining HOME."""
    home_to_origin(proto)
    delta = _round_trip_delta(proto, axis, _DELTA_DEG)
    rec = {
        "scenario": f"slew round-trip {axis}",
        "delta_deg": delta,
        "repeats": _REPEATS,
        "start": _snapshot(proto),
        "legs": [],
    }
    for _ in range(_REPEATS):
        rec["legs"].append(_slew_axis_and_confirm(proto, axis, +delta))
        rec["legs"].append(_slew_axis_and_confirm(proto, axis, -delta))
    rec["after_scenario"] = _snapshot(proto)
    _assert_net_zero(proto, rec)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, rec)
    _report(rec)


# ── C. continuous MoveAxis ──────────────────────────────────────────────────

def _move_axis_travel(rate, duration):
    """Travel (degrees) of a MoveAxis leg, including the ~2-batch debt."""
    return abs(rate) * duration + abs(rate) * 0.2


def test_diag_move_axis_continuous(proto, caps):
    """C. Continuous MoveAxis: positive, negative, frequent re-authorization, return to the
    existing HOME.  The net is not exactly zero (double-buffer debt + time asymmetry): it is
    recorded, not assumed symmetric."""
    home_to_origin(proto)
    v = 0.3 * _MOVE_AXIS_MAX_DPS   # an arbitrary small manual rate
    dur = 1.0
    rec = {
        "scenario": "move axis continuous",
        "rate_dps": v,
        "duration_s": dur,
        "start": _snapshot(proto),
    }

    auth = proto.move_axis("ra", v)
    pre = axis_position(proto)["ra_deg"]
    wait_until(lambda: axis_position(proto)["ra_deg"], lambda d: d != pre, 15,
               "RA to start moving")
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur:
        proto.move_axis_renew(auth, 0)   # a valid re-authorization, never rejected
        time.sleep(0.05)
    proto.move_axis("ra", -v)
    auth = 0
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur:
        time.sleep(0.05)
    proto.move_axis("ra", 0.0)
    wait_not_moving(proto)

    rec["after_scenario"] = _snapshot(proto)
    rec["net_dra_deg"] = rec["after_scenario"]["ra_deg"] - rec["start"]["ra_deg"]
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, rec)
    _report(rec)


# ── E. simultaneous movement ────────────────────────────────────────────────

def test_diag_simultaneous(proto, caps):
    """E. Simultaneous MoveAxis on both axes, return and counters."""
    home_to_origin(proto)
    v = 0.4 * _MOVE_AXIS_MAX_DPS
    rec = {
        "scenario": "simultaneous RA+DEC",
        "rate_dps": v,
        "start": _snapshot(proto),
    }
    ra_auth = proto.move_axis("ra", v)
    dec_auth = proto.move_axis("dec", v)
    t0 = time.monotonic()
    while time.monotonic() - t0 < 1.0:
        proto.move_axis_renew(ra_auth, dec_auth)
        time.sleep(0.1)
    proto.move_axis("ra", 0.0)
    proto.move_axis("dec", 0.0)
    wait_not_moving(proto)
    rec["after_scenario"] = _snapshot(proto)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, rec)
    _report(rec)
