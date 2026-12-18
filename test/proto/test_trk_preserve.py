"""TRK_PRESERVE — auxiliary corrections never lose the maintained tracking session.

During a maintained session, MOVE_AXIS (manual) and PULSE_GUIDE (timed) are mutually exclusive
(D22/CP2): a valid nonzero MoveAxis cancels the active timed correction on both axes while
preserving the maintained base tracking; a zero MoveAxis cancels only the selected manual
component and never cancels an active timed correction it did not replace. This supersedes the
historical E512 manual+timed coexistence.
"""
import time

import pytest

from conftest import wait_until

# Fine-compatible guide correction (deg/s): ordinary sidereal tracking selects Fine, so a timed
# correction above the Fine ceiling (fine_velocity_dps) would be rejected.
GUIDE_DPS = 0.2
# Fine-compatible manual correction (deg/s) for manual admission inside a Fine session.
MANUAL_DPS = 0.2
# Maintained sidereal base tracking velocity (deg/s), the reference a temporarily promoted session
# returns to when its last manual correction ends (MA10 restoration).
TRACK_DPS = 0.004

# Velocity tolerance (deg/s): the limited target is the deterministic saturated base+manual
# setpoint, and the executed velocity settles onto the same value (the terminal of the transition
# for rapid motion, or a direct update otherwise), both within float rounding — the same < 0.001
# bound used elsewhere in the suite.
_VEL_TOL_DPS = 1e-3
# Config-switch overhead margin (s) on top of the acceleration ramp to the composed velocity:
# the switch decelerates to rest, writes the MRES/chopper change, then re-publishes.
_TRANSITION_MARGIN_S = 2.0


@pytest.fixture(autouse=True)
def _stop(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_manual_correction_preserves_tracking(proto, axis):
    """A manual correction on either axis preserves the maintained session."""
    proto.tracking(0.004, 0.0)
    proto.move_axis(axis, MANUAL_DPS)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    proto.move_axis(axis, 0.0)
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


def test_simultaneous_manual_corrections(proto):
    """Simultaneous manual corrections on both axes preserve the session."""
    proto.tracking(0.004, 0.0)
    proto.move_axis("ra", MANUAL_DPS)
    proto.move_axis("dec", -MANUAL_DPS)
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st["move_axis_ra_active"] is True
    assert st["move_axis_dec_active"] is True
    proto.move_axis("ra", 0.0)
    proto.move_axis("dec", 0.0)
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


@pytest.mark.parametrize("axis,vel", [("ra", GUIDE_DPS), ("ra", -GUIDE_DPS),
                                      ("dec", GUIDE_DPS), ("dec", -GUIDE_DPS)])
def test_signed_timed_correction_preserves_tracking(proto, axis, vel):
    """A signed timed correction on either axis preserves the maintained session."""
    proto.tracking(0.004, 0.0)
    proto.pulse_guide(axis, vel, 200)
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True
    active = st["pulse_guide_ra_active"] if axis == "ra" else st["pulse_guide_dec_active"]
    assert active is True
    proto.tracking_stop()


def test_manual_cancellation_preserves_tracking(proto):
    """Manual cancellation (and redundant cancellation) preserves the maintained session."""
    proto.tracking(0.004, 0.0)
    proto.move_axis("ra", MANUAL_DPS)
    proto.move_axis("ra", 0.0)   # cancel; tracking remains
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st["move_axis_ra_active"] is False
    proto.move_axis("ra", 0.0)   # redundant cancellation is harmless
    assert proto.state()["tracking_maintained"] is True
    proto.tracking_stop()


@pytest.mark.parametrize("axis,key", [("ra", "pulse_guide_ra_active"),
                                      ("dec", "pulse_guide_dec_active")])
def test_pulse_guide_expiry_preserves_tracking(proto, axis, key):
    """A timed correction that runs to its natural end leaves the maintained session intact."""
    proto.tracking(0.004, 0.0)
    proto.pulse_guide(axis, GUIDE_DPS, 300)
    wait_until(lambda: proto.state(),
               lambda st: st[key] is False,
               2.0, f"{axis} timed correction to expire")
    st = proto.state()
    assert st["state"] == "tracking", "timed-correction expiry must not end the session"
    assert st["tracking_maintained"] is True
    proto.tracking_stop()


def _composed_dps(caps, base_dps, manual_dps):
    """Composed base + manual velocity (deg/s), with the manual saturated against the High
    ceiling (the interval ``-high - base .. high - base``), preserving direction (D-MA09-01)."""
    high = caps["high_velocity_dps"]
    manual = max(-high - base_dps, min(high - base_dps, manual_dps))
    return base_dps + manual


def _renew_ra(proto, auth):
    """Renew the RA manual authorization and verify it is still valid (D24: 250 ms lifetime)."""
    res = proto.move_axis_renew(auth, 0)
    assert res["ra_outcome"] == 0, "RA manual authorization expired during the observation"
    return res


def _wait_promoted(proto, caps, auth, composed):
    """Wait for the Fine→High promotion to complete and the composed velocity to be reached,
    renewing the manual authorization so it never expires mid-switch (an expiry would cancel the
    pending promotion).  Returns the final STATE."""
    accel = caps["accel_dps2"]
    deadline = time.monotonic() + (abs(composed) / accel + _TRANSITION_MARGIN_S)

    def reached(st):
        return (st["active_config"] == "high"
                and abs(st["ra_limited_dps"] - composed) <= _VEL_TOL_DPS
                and abs(st["ra_exec_dps"] - composed) <= _VEL_TOL_DPS)

    st = proto.state()
    while not reached(st) and time.monotonic() < deadline:
        _renew_ra(proto, auth)
        time.sleep(0.05)
        st = proto.state()
    assert reached(st), (
        f"promotion never reached High at the composed velocity: "
        f"active_config={st['active_config']}, limited={st['ra_limited_dps']:.6f}, "
        f"exec={st['ra_exec_dps']:.6f} (expected {composed:.6f})")
    return st


def test_manual_above_fine_ceiling_promotes_to_high(proto, caps):
    """A manual velocity above the Fine ceiling promotes the maintained session to High
    (MA10 promotion), not saturated to the Fine ceiling; the valid nonzero MoveAxis cancels the
    active timed correction.  Ending the manual restores Fine and the base tracking velocity."""
    proto.tracking(TRACK_DPS, 0.0)
    proto.pulse_guide("ra", GUIDE_DPS, 1000)
    assert proto.state()["pulse_guide_ra_active"] is True, "timed correction active first"

    manual = caps["fine_velocity_dps"] * 1.5   # above the Fine ceiling -> promote to High
    auth = proto.move_axis("ra", manual)

    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True, "maintained session preserved"
    assert st["pulse_guide_ra_active"] is False, "valid MoveAxis cancels the timed correction"
    assert st["move_axis_ra_active"] is True, "manual movement active"

    composed = _composed_dps(caps, TRACK_DPS, manual)

    # The promotion decelerates to rest, applies High, then re-publishes the composed base+manual
    # velocity.  Assert the active configuration (never an MRES change: Monturita's Fine and High
    # resolutions are equal) and that the limited/executed velocities reach the composed value.
    st = _wait_promoted(proto, caps, auth, composed)
    assert st["state"] == "tracking", "the promotion must not end the session"
    assert st["tracking_maintained"] is True, "maintained tracking survives the promotion"
    assert st["move_axis_ra_active"] is True, "manual movement still active in High"

    # Cancelling the manual restores Fine and the original base tracking velocity (no renewal is
    # needed during the cancellation).
    proto.move_axis("ra", 0.0)
    st = wait_until(
        lambda: proto.state(),
        lambda s: (s["active_config"] == "fine"
                   and abs(s["ra_limited_dps"] - TRACK_DPS) <= _VEL_TOL_DPS
                   and abs(s["ra_exec_dps"] - TRACK_DPS) <= _VEL_TOL_DPS),
        5.0, "restoration to Fine at the base tracking velocity")
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True, "maintained tracking survives the restoration"
    assert st["move_axis_ra_active"] is False, "manual component cancelled"
    proto.tracking_stop()


@pytest.mark.parametrize("manual_axis,guide_axis", [("ra", "dec"), ("dec", "ra")])
def test_nonzero_move_axis_cancels_timed_guiding(proto, manual_axis, guide_axis):
    """A valid nonzero MoveAxis cancels the active timed correction on the other axis while
    preserving the maintained base tracking (CP2/D22)."""
    guide_key = "pulse_guide_ra_active" if guide_axis == "ra" else "pulse_guide_dec_active"
    manual_key = "move_axis_ra_active" if manual_axis == "ra" else "move_axis_dec_active"
    proto.tracking(0.004, 0.0)
    proto.pulse_guide(guide_axis, GUIDE_DPS, 1000)
    assert proto.state()[guide_key] is True, "timed correction must be active first"

    proto.move_axis(manual_axis, MANUAL_DPS)   # valid nonzero MoveAxis cancels the timed correction
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True, "maintained base tracking preserved"
    assert st[guide_key] is False, "nonzero MoveAxis must cancel the active timed correction"

    # A subsequent zero MoveAxis cancels only the selected manual component; it does not restore
    # the cancelled timed correction.
    proto.move_axis(manual_axis, 0.0)
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st[manual_key] is False, "manual component cancelled"
    assert st[guide_key] is False, "the cancelled timed correction is not restored"
    proto.tracking_stop()


@pytest.mark.parametrize("axis,guide_key", [("ra", "pulse_guide_ra_active"),
                                            ("dec", "pulse_guide_dec_active")])
def test_zero_move_axis_preserves_active_guide(proto, axis, guide_key):
    """A zero MoveAxis with no active manual component does not cancel an active timed correction
    (zero MoveAxis cancels only the selected manual component)."""
    proto.tracking(0.004, 0.0)
    proto.pulse_guide(axis, GUIDE_DPS, 1000)
    assert proto.state()[guide_key] is True, "timed correction must be active first"

    proto.move_axis(axis, 0.0)   # zero MoveAxis on the guide's axis: no manual was active
    st = proto.state()
    assert st["tracking_maintained"] is True
    assert st[guide_key] is True, "zero MoveAxis must not cancel the active timed correction"
    proto.tracking_stop()
