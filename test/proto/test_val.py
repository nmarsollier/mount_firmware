"""VAL — Public contract, invalid inputs and observable errors (MOUNT v3).

Each negative test establishes the applicable precondition and asserts the exact
approved result code, never just "any rejection" (E497/E498).  Result codes:
1 invalid_request, 4 internal, 10 out_of_range, 11 invalid_state, 12 position_uncertain,
13 invalid_authorization.
"""
import pytest

from client import (DeviceError, RESULT_INVALID_REQUEST, RESULT_INVALID_STATE,
                    RESULT_OUT_OF_RANGE)


def test_reject_out_of_range_slew_to(proto):
    """A destination outside the operational limits is OUT_OF_RANGE."""
    with pytest.raises(DeviceError) as exc:
        proto.slew_to(200.0, 0.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE


def test_reject_negative_tracking_dimensioning(proto):
    """A syntactically valid negative dimensioning input is OUT_OF_RANGE."""
    with pytest.raises(DeviceError) as exc:
        proto.tracking_start(0.5, 0.0, -1.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE


def test_reject_nonfinite_tracking_dimensioning(proto):
    """A NaN dimensioning field is INVALID_REQUEST (strict decimal grammar, E497)."""
    with pytest.raises(DeviceError) as exc:
        proto.tracking_start(0.5, 0.0, float("nan"))
    assert exc.value.code == RESULT_INVALID_REQUEST


def test_reject_invalid_pulse_guide_duration(proto):
    """A guide duration outside 1..30000 is OUT_OF_RANGE (not the REST admission).

    An admissible tracking session is established first so the rejection is the
    duration, never the execution state (E498).
    """
    proto.tracking_start(0.004, 0.0, 1.0)
    try:
        with pytest.raises(DeviceError) as exc:
            proto.pulse_guide("ra", 0.5, 0)
        assert exc.value.code == RESULT_OUT_OF_RANGE
        with pytest.raises(DeviceError) as exc:
            proto.pulse_guide("ra", 0.5, 30001)
        assert exc.value.code == RESULT_OUT_OF_RANGE
    finally:
        proto.tracking_stop()


def test_reject_invalid_config_limits(proto):
    """A non-ordered limit candidate is OUT_OF_RANGE (rejected atomically)."""
    with pytest.raises(DeviceError) as exc:
        proto.config_limits(10.0, -10.0, -150.0, 150.0)
    assert exc.value.code == RESULT_OUT_OF_RANGE


def test_reject_tracking_update_without_session(proto):
    """TRACKING_UPDATE without an active session is INVALID_STATE."""
    with pytest.raises(DeviceError) as exc:
        proto.tracking_update(0.5, 0.0)
    assert exc.value.code == RESULT_INVALID_STATE


def test_reject_tracking_stop_without_session(proto):
    """TRACKING_STOP without an active session is INVALID_STATE."""
    with pytest.raises(DeviceError) as exc:
        proto.tracking_stop()
    assert exc.value.code == RESULT_INVALID_STATE


def test_error_then_recover(proto):
    """A rejected request does not leave the channel unusable."""
    with pytest.raises(DeviceError):
        proto.slew_to(200.0, 0.0)
    assert proto.caps()["name"]
