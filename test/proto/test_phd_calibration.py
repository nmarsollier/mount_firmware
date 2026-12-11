"""PHD2-style signed-correction sequence, mechanical form (MOUNT v4).

A calibration-like sequence of signed timed corrections (West/East on RA, North/South on DEC)
is run over one maintained tracking session and asserted in degrees.  What is preserved from
the historical test is the *mechanical* requirement: a signed PULSE_GUIDE displaces its axis by
velocity × duration, the tracking base advances independently, and a symmetric signed sequence
nets to ~zero.  What moved off the wire:

  - the precise canonical-step and quantum counts (internal resolution, D31/D32) are covered by
    the host step-generator suite (test_step_generator.py: pulse guide, quantization, limit);
  - the celestial direction selection, backlash-clear ordering and the exact sidereal baseline
    are the gateway's concern (ASTRO01.6 geometry, ASTRO01.7.6 activation, D34).
"""
import time

import pytest

from conftest import axis_position, wait_not_moving

TRACK_DPS = 0.004        # a maintained-tracking base velocity small vs the guide (deg/s)
GUIDE_VELOCITY = 0.2     # signed correction velocity (deg/s), Fine-compatible (ceiling 0.26)
PULSE_MS = 1000          # a duration large enough to measure the Fine-compatible correction


def _pulse(proto, axis, velocity, duration_ms):
    """Issue one signed timed correction; return the axis degree displacement over the pulse."""
    key = "ra_deg" if axis == "ra" else "dec_deg"
    start = axis_position(proto)[key]
    proto.pulse_guide(axis, velocity, duration_ms)
    time.sleep(duration_ms / 1000.0 + 0.4)
    end = axis_position(proto)[key]
    return end - start


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def test_phd_calibration_sequence_mechanical(proto):
    """West→East→DEC North→South signed corrections, with a tracking baseline and net-zero
    return, all in degrees.

    The sequence stays in ONE test so no fixture interleaves a STOP / home between the nominal
    phases and destroys the state under test (the historical invariant).
    """
    proto.slew_to(5.0, 20.0)   # a clear bench away from limits
    wait_not_moving(proto)

    proto.tracking(TRACK_DPS, 0.0)
    assert proto.state()["state"] == "tracking"

    # Baseline: RA advances with the base, DEC is still.
    b0 = axis_position(proto)
    time.sleep(2.0)
    b1 = axis_position(proto)
    ra_drift = b1["ra_deg"] - b0["ra_deg"]
    assert ra_drift > 0.003, f"RA did not advance at the base velocity (drift {ra_drift:.5f}°)"
    assert abs(b1["dec_deg"] - b0["dec_deg"]) < 0.01, "DEC moved during pure tracking"

    # West (RA negative) then East (RA positive): each pulse displaces by v × t above base.
    expected = GUIDE_VELOCITY * (PULSE_MS / 1000.0)
    for _ in range(3):
        d = _pulse(proto, "ra", -GUIDE_VELOCITY, PULSE_MS)
        assert abs(d - (-expected)) < 0.05, f"West pulse displaced RA {d:+.5f}°"
        time.sleep(0.5)
    for _ in range(3):
        d = _pulse(proto, "ra", +GUIDE_VELOCITY, PULSE_MS)
        assert abs(d - (+expected)) < 0.05, f"East pulse displaced RA {d:+.5f}°"
        time.sleep(0.5)

    # DEC North (+), then South (−): a symmetric sequence nets to ~zero.
    dec_origin = axis_position(proto)["dec_deg"]
    for _ in range(3):
        d = _pulse(proto, "dec", +GUIDE_VELOCITY, PULSE_MS)
        assert d > 0.005, "North correction did not move DEC positive"
        time.sleep(0.5)
    dec_north = axis_position(proto)["dec_deg"] - dec_origin
    assert abs(dec_north - 3 * expected) < 0.1, f"DEC north total {dec_north:.5f}°"
    for _ in range(3):
        d = _pulse(proto, "dec", -GUIDE_VELOCITY, PULSE_MS)
        assert d < -0.005, "South correction did not move DEC negative"
        time.sleep(0.5)
    dec_final = axis_position(proto)["dec_deg"] - dec_origin
    assert abs(dec_final) < 0.05, f"symmetric DEC sequence did not net to zero ({dec_final:.5f}°)"

    # Explicit STOP ends everything cleanly.
    proto.stop()
    st = proto.state()
    assert st["state"] in ("ready", "parked")
    assert st["pulse_guide_ra_active"] is False and st["pulse_guide_dec_active"] is False
