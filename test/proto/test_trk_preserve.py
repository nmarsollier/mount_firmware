"""TRK_PRESERVE — auxiliary corrections never lose the maintained tracking session.

During a maintained session, MOVE_AXIS (manual) and PULSE_GUIDE (timed) are mutually exclusive
(D22/CP2): a valid nonzero MoveAxis cancels the active timed correction on both axes while
preserving the maintained base tracking; a zero MoveAxis cancels only the selected manual
component and never cancels an active timed correction it did not replace. This supersedes the
historical E512 manual+timed coexistence.
"""
import pytest

from client import DeviceError, RESULT_OUT_OF_RANGE
from conftest import wait_until

# Fine-compatible guide correction (deg/s): ordinary sidereal tracking selects Fine (ceiling
# 0.26), so a timed correction above the Fine ceiling would be rejected.
GUIDE_DPS = 0.2
# Fine-compatible manual correction (deg/s) for manual admission inside a Fine session.  CP2 does
# not saturate: a manual velocity above the Fine ceiling is rejected (migrated to saturation in CP3).
MANUAL_DPS = 0.2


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


def test_manual_above_fine_ceiling_saturated(proto):
    """A manual velocity above the Fine ceiling is saturated to the available capacity
    (D-MA09-01), not rejected; the valid nonzero MoveAxis cancels the active timed correction.

    CP3 saturation semantics.
    """
    proto.tracking(0.004, 0.0)
    proto.pulse_guide("ra", GUIDE_DPS, 1000)
    assert proto.state()["pulse_guide_ra_active"] is True, "timed correction active first"
    proto.move_axis("ra", 0.3)   # 0.004 + 0.3 > 0.26 -> saturated, admitted
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True, "maintained session preserved"
    assert st["pulse_guide_ra_active"] is False, "valid MoveAxis cancels the timed correction"
    assert st["move_axis_ra_active"] is True, "saturated manual applied"
    proto.tracking_stop()


def test_manual_above_independent_ceiling_rejected_preserves_guide(proto):
    """A manual velocity above the independent manual ceiling (2.0) is rejected (OUT_OF_RANGE),
    preserving the maintained session and the active timed correction."""
    proto.tracking(0.004, 0.0)
    proto.pulse_guide("ra", GUIDE_DPS, 1000)
    assert proto.state()["pulse_guide_ra_active"] is True, "timed correction active first"
    with pytest.raises(DeviceError) as exc:
        proto.move_axis("ra", 3.0)   # above the independent manual ceiling 2.0
    assert exc.value.code == RESULT_OUT_OF_RANGE
    st = proto.state()
    assert st["state"] == "tracking"
    assert st["tracking_maintained"] is True, "maintained session preserved"
    assert st["pulse_guide_ra_active"] is True, "timed correction preserved by rejected manual"
    assert st["move_axis_ra_active"] is False, "no manual component applied"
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
