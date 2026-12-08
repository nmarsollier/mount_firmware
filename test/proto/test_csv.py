"""Malformed request lines — structural rejection (CSV framing + parser, MOUNT v3).

The firmware parses each line strictly: a malformed request — wrong arity, a
non-numeric or overflowing field, an unknown command or enum value, a negative/
fractional/overflowing id, a negative guide duration — must be rejected with a
nonzero result and never execute an action.  Cases are sent as raw lines because
the typed client always builds well-formed requests; each asserts the exact
response command, request id, result code and field count.
"""

INVALID_REQUEST = 1


def _assert_response(proto, line, cmd, rid, result, arity):
    r = proto.raw_line(line)
    assert r["cmd"] == cmd, f"{line!r}: cmd {r['cmd']} != {cmd}"
    assert r["id"] == rid, f"{line!r}: id {r['id']} != {rid}"
    assert r["result"] == result, f"{line!r}: result {r['result']} != {result}"
    assert r["arity"] == arity, f"{line!r}: arity {r['arity']} != {arity}"
    return r


def test_wrong_arity_rejected(proto):
    _assert_response(proto, "1,99,0\n", 1, 99, INVALID_REQUEST, 3)  # CAPS


def test_non_numeric_field_rejected(proto):
    _assert_response(proto, "7,99,abc,0.0\n", 7, 99, INVALID_REQUEST, 3)


def test_overflow_field_rejected(proto):
    # A numeric field longer than PROTO_CSV_MAX_NUM (24 chars) is rejected as malformed before
    # the conversion runs.  A 21-digit value such as 999999999999999999999 is finite and within
    # the grammar, so it is NOT an overflow — it reaches the command's state admission (rejected
    # as INVALID_STATE because TRACKING_UPDATE requires an active session).  This case uses the
    # actual length overflow.
    _assert_response(proto, "7,99,1234567890123456789012345,0.0\n", 7, 99, INVALID_REQUEST, 3)


def test_unknown_command_rejected(proto):
    _assert_response(proto, "99,99\n", 99, 99, INVALID_REQUEST, 3)


def test_invalid_axis_rejected(proto):
    _assert_response(proto, "10,99,2,0.5\n", 10, 99, INVALID_REQUEST, 3)  # MOVE_AXIS axis 2


def test_empty_field_rejected(proto):
    _assert_response(proto, "7,,1\n", 0, 0, INVALID_REQUEST, 3)  # uncorrelated


def test_negative_id_rejected(proto):
    _assert_response(proto, "1,-1\n", 0, 0, INVALID_REQUEST, 3)


def test_fractional_id_rejected(proto):
    _assert_response(proto, "1,1.5\n", 0, 0, INVALID_REQUEST, 3)


def test_overflowing_id_rejected(proto):
    _assert_response(proto, "1,4294967296\n", 0, 0, INVALID_REQUEST, 3)


def test_negative_guide_duration_rejected(proto):
    # Regression: a negative duration must not wrap to a huge unsigned value.
    _assert_response(proto, "12,2,0,0.5,-5\n", 12, 2, INVALID_REQUEST, 3)  # PULSE_GUIDE


def test_channel_recovers_after_invalid(proto):
    for line in ("1,99,0\n", "7,99,abc,0.0\n", "99,99\n", "1,-1\n"):
        proto.raw_line(line)
    assert proto.caps()["name"]
