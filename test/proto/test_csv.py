"""Malformed request lines — structural rejection (CSV framing + parser).

The firmware parses each line strictly: a malformed request — wrong arity, a
non-numeric or overflowing field, an unknown command or enum value, a negative/
fractional/overflowing id, a negative guide duration — must be rejected with a
nonzero result and never execute an action.  Cases are sent as raw lines because
the typed client always builds well-formed requests; each asserts the exact
response command, request id, result code and field count, so a wrong
correlation or an extra response field fails the test.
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
    _assert_response(proto, "1,99,0\n", 1, 99, INVALID_REQUEST, 3)  # CAPABILITIES


def test_non_numeric_field_rejected(proto):
    _assert_response(proto, "7,99,abc\n", 7, 99, INVALID_REQUEST, 3)


def test_overflow_field_rejected(proto):
    _assert_response(proto, "7,99,999999999999999999999\n", 7, 99, INVALID_REQUEST, 3)


def test_unknown_command_rejected(proto):
    _assert_response(proto, "99,99\n", 99, 99, INVALID_REQUEST, 3)


def test_unknown_enum_rejected(proto):
    _assert_response(proto, "7,99,5\n", 7, 99, INVALID_REQUEST, 3)  # TRACKING mode 5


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
    _assert_response(proto, "12,2,0,-5\n", 12, 2, INVALID_REQUEST, 3)


def test_channel_recovers_after_invalid(proto):
    for line in ("1,99,0\n", "7,99,abc\n", "99,99\n", "1,-1\n"):
        proto.raw_line(line)
    assert proto.capabilities()["name"]
