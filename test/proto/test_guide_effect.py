"""GUIDE-effect — a signed timed correction moves the axis by velocity × duration (MOUNT v4).

The mechanical displacement of a PULSE_GUIDE is asserted in degrees.  Celestial direction
(which signed velocity a north/south/east/west correction maps to), the default guide rate and
the pier-side/limit geometry moved to the gateway (D34); the firmware executes an explicit
signed velocity and reports the executed degree displacement.

MA09 CP2: ordinary sidereal tracking selects the Fine configuration (ceiling 0.26 deg/s), so the
measurable guide velocity is Fine-compatible (0.2 deg/s) with a longer duration to keep the
displacement large enough to measure precisely.
"""
import time

import pytest

from conftest import axis_position

GUIDE_VELOCITY = 0.2        # deg/s — Fine-compatible and large enough to measure
SLOW_GUIDE_VELOCITY = 0.02  # deg/s — a real (slow) guide speed that must still move


@pytest.fixture(autouse=True)
def _quiet(proto):
    yield
    proto.stop()   # a failed STOP must not be silently ignored


def _measure_pulse(proto, axis, velocity, duration_ms):
    """Issue one signed timed correction and return the executed axis degree displacement."""
    key = "ra_deg" if axis == "ra" else "dec_deg"
    proto.tracking(0.004, 0.0)
    start = axis_position(proto)[key]
    proto.pulse_guide(axis, velocity, duration_ms)
    time.sleep(duration_ms / 1000.0 + 0.5)   # let the pulse finish
    end = axis_position(proto)[key]
    proto.tracking_stop()
    return end - start


@pytest.mark.parametrize("axis,key", [("ra", "ra_deg"), ("dec", "dec_deg")])
def test_pulse_effect_magnitude(proto, axis, key):
    """A signed correction moves the axis by velocity × duration (±tolerance)."""
    delta = _measure_pulse(proto, axis, GUIDE_VELOCITY, 2000)
    expected = GUIDE_VELOCITY * 2.0
    assert abs(abs(delta) - expected) <= 0.05 + 0.004 * 2.0, \
        f"{axis} displaced {delta:.6f}°, expected ~±{expected:.6f}°"


@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_pulse_slow_velocity_moves(proto, axis):
    """A slow signed velocity still produces measurable displacement (never 'accepts but
    does not move')."""
    delta = abs(_measure_pulse(proto, axis, SLOW_GUIDE_VELOCITY, 2000))
    assert delta > 0.005, f"{axis} at {SLOW_GUIDE_VELOCITY} deg/s produced no movement"


@pytest.mark.parametrize("axis,sign", [
    ("ra", +1), ("ra", -1), ("dec", +1), ("dec", -1),
])
def test_pulse_sign_moves_signed_direction(proto, axis, sign):
    """A positive velocity increases the axis; a negative velocity decreases it."""
    delta = _measure_pulse(proto, axis, sign * GUIDE_VELOCITY, 1000)
    assert delta * sign > 0.005, \
        f"{axis} velocity {sign * GUIDE_VELOCITY:+} deg/s moved {delta:+.6f}° (wrong sign)"


def test_pulse_preserves_position_exact(proto):
    """A signed correction does not lose the executed position reference."""
    proto.tracking(0.004, 0.0)
    proto.pulse_guide("ra", GUIDE_VELOCITY, 200)
    time.sleep(0.7)
    st = proto.state()
    assert st["position_uncertain"] is False
    proto.tracking_stop()
