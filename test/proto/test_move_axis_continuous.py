"""MoveAxis continuous — quantitative validation of the continuous-velocity executor (MOUNT v4).

Complements the functional tests in test_man.py (basic manual motion, per-axis limits,
setpoint rejection) with the *quantitative* validation of the continuous MoveAxis executor
over the CDC-ACM protocol:

  - constant speed (velocity × time proportionality);
  - frequent re-authorization (10/20 Hz) without rejection;
  - variable-speed sequences (increase, reduce, reverse);
  - axis independence;
  - maximum-speed performance (one and both axes);
  - lifecycle (STOP keeps the position exact, SLEW_TO admitted, PARK preempts).

The maximum manual velocity is the **normative MoveAxis functional ceiling** (2.0 deg/s,
``MOTORS_MOVE_AXIS_MAX_DPS``), which is distinct from the profile's mechanical continuous
ceiling (``max_continuous_dps`` = 2.5 deg/s, the D22 B+M+P bound) and the experimental MRES
dimensioning speed (3.0 deg/s).  The three are not interchangeable; a MoveAxis setpoint above
2.0 deg/s is inadmissible.  Positions are asserted in executed degrees (D32) — canonical steps
and the internal microstep resolution are no longer on the wire, so the sub-step fractional
accumulation and step-period STOP-promptness properties are covered by the host step-generator
suite instead of the protocol.

The authorization is renewable (250 ms lifetime, D24): a manual correction must be renewed
with its originating id across the observation window, and each per-axis renewal outcome is
verified (an expired authorization is a failure, never silently re-authorized).  The REF02
GPTimer executor (Q28.36 fractional evolution; a 12.5 µs hardware GPTimer tick ``GEN_TIMER_HZ``;
25 µs emission opportunities ``GEN_EMIT_US`` = ``gen_hw_tick_period()``, one emission every two
12.5 µs ticks; normal per-axis pulse budget 20 000 pulses/s ``GEN_NORMAL_PULSE_HZ``) commits at
most one emission opportunity of motion past the instant a velocity change or STOP is applied;
the dominant tolerance term is therefore the CDC round-trip latency of the cancel/STATE
exchange, plus a fixed degree quantization floor — not any double-buffered batch debt.
"""
import time

import pytest

from conftest import axis_position, home_to_origin, wait_manual_active, wait_not_moving

# ── tolerance model ─────────────────────────────────────────────────────────

# The normative MoveAxis functional ceiling (MOTORS_MOVE_AXIS_MAX_DPS).  A global constant,
# not a profile field; distinct from max_continuous_dps (2.5) and the MRES sizing speed (3.0).
_MOVE_AXIS_MAX_DPS = 2.0

_COMMIT_S = 0.02         # committed-motion window at a velocity change/STOP: one REF02
                         # emission opportunity (~50 µs) + the CDC cancel/STATE round-trip
_QUANT_DEG = 0.01        # fixed quantization floor (degrees) across every profile
_TRANSITION_S = 0.02     # velocity-change application + settle round-trip

_RA = "ra"
_DEC = "dec"


def _max_dps(caps):
    """Maximum usable manual velocity: the MoveAxis functional ceiling, never above the
    profile's mechanical continuous ceiling."""
    return min(_MOVE_AXIS_MAX_DPS, caps["max_continuous_dps"])


def _tol_deg(rate_dps):
    return abs(rate_dps) * _COMMIT_S + _QUANT_DEG


def _seq_tol_deg(seq):
    """Tolerance of a velocity sequence: transition latency plus the final commit window plus
    the quantization floor."""
    tol = _QUANT_DEG
    prev_ra = prev_dec = 0.0
    max_ra = max_dec = 0.0
    for ra, dec, _hold in seq:
        tol += (abs(ra - prev_ra) + abs(dec - prev_dec)) * _TRANSITION_S
        prev_ra, prev_dec = ra, dec
        max_ra = max(max_ra, abs(ra))
        max_dec = max(max_dec, abs(dec))
    tol += (max_ra + max_dec) * _COMMIT_S
    return tol


def _diag(caps, **extra):
    out = {
        "profile": caps.get("device_id"),
        "max_move_axis_dps": _max_dps(caps),
    }
    out.update(extra)
    return out


# ── measurement helpers ─────────────────────────────────────────────────────

def _set_axis(proto, axis, rate):
    """Drive `axis` at `rate` (deg/s); return the originating authorization id (0 when the
    rate is a cancellation)."""
    rid = proto.move_axis(axis, rate)
    return 0 if rate == 0.0 else rid


def _renew(proto, ra_auth, dec_auth):
    """Renew the active authorizations and verify each per-axis outcome (E521).

    An expired authorization surfaces as an assertion failure; it is never re-authorized to
    conceal the expiry.  The combined renewal preserves the single outstanding request
    contract (one request/response per call)."""
    res = proto.move_axis_renew(ra_auth, dec_auth)
    if ra_auth != 0:
        assert res["ra_outcome"] == 0, "RA authorization expired during the measurement"
    if dec_auth != 0:
        assert res["dec_outcome"] == 0, "DEC authorization expired during the measurement"
    return res


def _measure_axes(proto, ra_rate, dec_rate, duration_s):
    """Drive both axes at constant velocity for ``duration_s``, renewing the authorization
    across the observation window and verifying each renewal, then cancel and measure the
    per-axis degree displacement.

    Renewal begins immediately after the two MOVE_AXIS admissions (the first renewal follows the
    ``axis_position`` read), so the 250 ms authorization cannot expire before it is renewed."""
    ra_auth = _set_axis(proto, _RA, ra_rate)
    dec_auth = _set_axis(proto, _DEC, dec_rate)

    pre = axis_position(proto)

    def _moved(p):
        return ((ra_rate == 0.0 or p["ra_deg"] != pre["ra_deg"])
                and (dec_rate == 0.0 or p["dec_deg"] != pre["dec_deg"]))

    # Renew before the first poll so the authorization cannot expire before the first
    # displacement is observed (E521).
    start = None
    detect_deadline = time.monotonic() + 15.0
    while start is None and time.monotonic() < detect_deadline:
        _renew(proto, ra_auth, dec_auth)
        p = axis_position(proto)
        if _moved(p):
            start = p
        else:
            time.sleep(0.1)
    assert start is not None, "axes never emitted a first step"

    # Measure for exactly duration_s: renew every ~100 ms without ever sleeping past the
    # deadline, and capture the end position at the deadline — before cancellation — so the
    # cancellation and rest drain are not part of the measured displacement.
    t0 = time.monotonic()
    deadline = t0 + duration_s
    while True:
        _renew(proto, ra_auth, dec_auth)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(0.1, remaining))
    end = axis_position(proto)
    t1 = time.monotonic()

    # Cancel and confirm rest (the drain is not part of the measurement).
    if ra_rate != 0.0:
        proto.move_axis(_RA, 0.0)
    if dec_rate != 0.0:
        proto.move_axis(_DEC, 0.0)
    wait_not_moving(proto)

    return {
        "ra_disp_deg": end["ra_deg"] - start["ra_deg"],
        "dec_disp_deg": end["dec_deg"] - start["dec_deg"],
        "duration": t1 - t0,
    }


def _measure_axis(proto, caps, axis, rate, duration_s):
    m = _measure_axes(proto,
                      rate if axis == _RA else 0.0,
                      rate if axis == _DEC else 0.0,
                      duration_s)
    key = "ra" if axis == _RA else "dec"
    return {"disp_deg": m[f"{key}_disp_deg"], "duration": m["duration"]}


def _send_at_hz(proto, axis, rate, hz, total_s):
    """Re-authorize the same velocity at ~``hz`` for ``total_s``.  Returns (count, effective
    hz).  A re-authorization with an unchanged velocity must never be rejected."""
    interval = 1.0 / hz
    t0 = time.monotonic()
    deadline = t0 + total_s
    next_t = t0 + interval
    count = 0
    while time.monotonic() < deadline:
        _set_axis(proto, axis, rate)
        count += 1
        now = time.monotonic()
        if now < next_t:
            time.sleep(next_t - now)
        else:
            next_t = now
        next_t += interval
    return count, count / (time.monotonic() - t0)


def _run_sequence(proto, seq):
    """Drive both axes through ``seq = [(ra_dps, dec_dps, hold_s), ...]`` in one session,
    renewing (and verifying) during the initial detection and each hold.  Returns the measured
    per-axis displacement and the expected displacement integrating the velocities over the
    actual wall-clock of each interval."""
    ra_auth = _set_axis(proto, _RA, seq[0][0])
    dec_auth = _set_axis(proto, _DEC, seq[0][1])
    pre = axis_position(proto)

    def _moved(p):
        return ((seq[0][0] == 0.0 or p["ra_deg"] != pre["ra_deg"])
                and (seq[0][1] == 0.0 or p["dec_deg"] != pre["dec_deg"]))

    start = None
    detect_deadline = time.monotonic() + 15.0
    while start is None and time.monotonic() < detect_deadline:
        _renew(proto, ra_auth, dec_auth)
        p = axis_position(proto)
        if _moved(p):
            start = p
        else:
            time.sleep(0.1)
    assert start is not None, "axes never emitted a first step"

    exp_ra = exp_dec = 0.0
    cur_ra, cur_dec = seq[0][0], seq[0][1]
    t_prev = time.monotonic()
    for i, (_nra, _ndec, hold) in enumerate(seq):
        hold_deadline = t_prev + hold
        while True:
            _renew(proto, ra_auth, dec_auth)
            remaining = hold_deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(0.1, remaining))
        t_now = time.monotonic()
        exp_ra += cur_ra * (t_now - t_prev)
        exp_dec += cur_dec * (t_now - t_prev)
        if i + 1 < len(seq):
            ra_auth = _set_axis(proto, _RA, seq[i + 1][0])
            dec_auth = _set_axis(proto, _DEC, seq[i + 1][1])
        t_prev = t_now
        cur_ra = seq[i + 1][0] if i + 1 < len(seq) else 0.0
        cur_dec = seq[i + 1][1] if i + 1 < len(seq) else 0.0

    # Capture the end at the last hold's deadline (before cancellation), so the expected
    # integral and the measured displacement share the same boundary and the drain is excluded.
    end = axis_position(proto)

    proto.move_axis(_RA, 0.0)
    proto.move_axis(_DEC, 0.0)
    wait_not_moving(proto)
    return {
        "ra_disp_deg": end["ra_deg"] - start["ra_deg"],
        "dec_disp_deg": end["dec_deg"] - start["dec_deg"],
        "exp_ra_deg": exp_ra,
        "exp_dec_deg": exp_dec,
    }


# ── lifecycle: a known, safe reference before each case ─────────────────────

@pytest.fixture(autouse=True)
def _return_to_origin(proto):
    """Return to the existing origin before each test, without redefining HOME."""
    home_to_origin(proto)
    yield


# ── 3. constant speed ───────────────────────────────────────────────────────

_CONST_FRACTIONS = [0.06, 0.35, 0.85]   # low, intermediate, high (all < the 2.0 ceiling)
_CONST_DURATION = 2.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
@pytest.mark.parametrize("fraction", _CONST_FRACTIONS)
def test_constant_speed_displacement(proto, caps, axis, fraction):
    """Displacement is proportional to velocity × time, in both directions."""
    rate = fraction * _max_dps(caps)
    for sign in (+1, -1):
        v = sign * rate
        m = _measure_axis(proto, caps, axis, v, _CONST_DURATION)
        expected_deg = v * _CONST_DURATION
        tol = _tol_deg(v)
        assert abs(m["disp_deg"] - expected_deg) <= tol, (
            f"{axis} at {v} deg/s for {_CONST_DURATION}s: displaced {m['disp_deg']:.5f}° "
            f"vs expected {expected_deg:.5f}° (tol {tol:.5f}°)\n"
            f"{_diag(caps, duration=m['duration'])}")


# ── 4. frequent re-authorization ────────────────────────────────────────────

_FREQ_RATE_FRACTION = 0.30
_FREQ_TOTAL = 2.0


@pytest.mark.parametrize("hz", [10, 20])
def test_frequent_updates_equivalent(proto, caps, hz):
    """Re-authorizing the same velocity at ``hz`` is never rejected and produces the same
    displacement as a single continuous run."""
    rate = _FREQ_RATE_FRACTION * _max_dps(caps)

    single = _measure_axis(proto, caps, _RA, rate, _FREQ_TOTAL)

    _set_axis(proto, _RA, rate)
    wait_manual_active(proto, _RA)
    pre = axis_position(proto)["ra_deg"]
    detect_deadline = time.monotonic() + 15.0
    while axis_position(proto)["ra_deg"] == pre and time.monotonic() < detect_deadline:
        _set_axis(proto, _RA, rate)   # keep the authorization alive during detection
        time.sleep(0.1)
    start = axis_position(proto)["ra_deg"]
    count, eff_hz = _send_at_hz(proto, _RA, rate, hz, _FREQ_TOTAL)
    # Capture the end at the measurement deadline (before cancellation), matching the continuous
    # reference boundary so the two paths measure the same interval.
    end = axis_position(proto)["ra_deg"]
    proto.move_axis(_RA, 0.0)
    wait_not_moving(proto)
    repeated_deg = end - start

    equiv_tol = abs(rate) * 2 * _COMMIT_S + _QUANT_DEG
    assert abs(repeated_deg - single["disp_deg"]) <= equiv_tol, (
        f"re-authorization at {hz} Hz not equivalent: single {single['disp_deg']:.5f}° vs "
        f"repeated {repeated_deg:.5f}° (tol {equiv_tol:.5f}°)\n"
        f"{_diag(caps, count=count, effective_hz=eff_hz, target_hz=hz)}")


# ── 5. variable speeds ──────────────────────────────────────────────────────

_VAR_FRACTIONS = [0.60, 0.15, -0.40, 0.30]   # increase, reduce, reverse, rise
_VAR_HOLD = 1.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
def test_variable_speed_sequence(proto, caps, axis):
    """The displacement integrates the requested velocities within one session."""
    maxd = _max_dps(caps)
    seq = [(f * maxd if axis == _RA else 0.0,
            f * maxd if axis == _DEC else 0.0, _VAR_HOLD)
           for f in _VAR_FRACTIONS]
    r = _run_sequence(proto, seq)
    key = "ra" if axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = _seq_tol_deg(seq)
    assert abs(disp - expected) <= tol, (
        f"{axis}: displaced {disp:.5f}° vs integral {expected:.5f}° "
        f"(tol {tol:.5f}°) for sequence {_VAR_FRACTIONS}\n{_diag(caps)}")


def test_both_axes_atomic_updates(proto, caps):
    """Each axis integrates its own sequence when both are updated in one session."""
    maxd = _max_dps(caps)
    ra_fracs = [0.60, 0.15, -0.40, 0.30]
    dec_fracs = [-0.30, 0.50, 0.20, -0.10]
    seq = [(ra * maxd, dec * maxd, _VAR_HOLD)
           for ra, dec in zip(ra_fracs, dec_fracs)]
    r = _run_sequence(proto, seq)
    tol = _seq_tol_deg(seq)
    assert abs(r["ra_disp_deg"] - r["exp_ra_deg"]) <= tol, (
        f"RA: {r['ra_disp_deg']:.5f}° vs {r['exp_ra_deg']:.5f}° (tol {tol:.5f}°)")
    assert abs(r["dec_disp_deg"] - r["exp_dec_deg"]) <= tol, (
        f"DEC: {r['dec_disp_deg']:.5f}° vs {r['exp_dec_deg']:.5f}° (tol {tol:.5f}°) "
        f"for {ra_fracs} / {dec_fracs}")


# ── 8. axis independence ────────────────────────────────────────────────────

_IND_CONST_FRACTION = 0.35
_IND_DISTURB_FRACTIONS = [0.60, 0.15, -0.50, 0.0]   # ends at a localized zero
_IND_HOLD = 0.7


@pytest.mark.parametrize("const_axis,disturb_axis",
                         [(_DEC, _RA), (_RA, _DEC)])
def test_axis_independence(proto, caps, const_axis, disturb_axis):
    """The undisturbed axis keeps its displacement while the other changes velocity, reverses
    and zeroes (localized)."""
    maxd = _max_dps(caps)
    const_rate = _IND_CONST_FRACTION * maxd

    seq = []
    for frac in _IND_DISTURB_FRACTIONS:
        ra = const_rate if const_axis == _RA else (frac * maxd if disturb_axis == _RA else 0.0)
        dec = const_rate if const_axis == _DEC else (frac * maxd if disturb_axis == _DEC else 0.0)
        seq.append((ra, dec, _IND_HOLD))

    r = _run_sequence(proto, seq)
    key = "ra" if const_axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = _tol_deg(const_rate)
    assert abs(disp - expected) <= tol, (
        f"axis {const_axis} displaced {disp:.5f}° vs {expected:.5f}° "
        f"(tol {tol:.5f}°) while {disturb_axis} varied\n{_diag(caps)}")


# ── 9. maximum-speed performance ────────────────────────────────────────────

_MAX_DURATION = 2.0


def _assert_no_fault(proto):
    st = proto.state()
    assert st["state"] == "ready", f"unexpected state: {st['state']}"
    assert st["position_uncertain"] is False, "maximum velocity left the position uncertain"


def test_max_speed_single_axis(proto, caps):
    """One axis at the MoveAxis functional ceiling keeps proportionality and triggers no fault."""
    maxd = _max_dps(caps)
    for axis in (_RA, _DEC):
        m = _measure_axis(proto, caps, axis, maxd, _MAX_DURATION)
        expected = maxd * _MAX_DURATION
        tol = _tol_deg(maxd)
        assert abs(m["disp_deg"] - expected) <= tol, (
            f"{axis} at {maxd} deg/s: {m['disp_deg']:.4f}° vs {expected:.4f}° "
            f"(tol {tol:.4f}°)\n{_diag(caps)}")
    _assert_no_fault(proto)


def test_max_speed_both_axes(proto, caps):
    """Both axes at the MoveAxis functional ceiling simultaneously, without fault or loss."""
    maxd = _max_dps(caps)
    m = _measure_axes(proto, maxd, maxd, _MAX_DURATION)
    expected = maxd * _MAX_DURATION
    tol = _tol_deg(maxd)
    assert abs(m["ra_disp_deg"] - expected) <= tol, (
        f"RA at {maxd} deg/s: {m['ra_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")
    assert abs(m["dec_disp_deg"] - expected) <= tol, (
        f"DEC at {maxd} deg/s: {m['dec_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")


# ── 10. safety and lifecycle ────────────────────────────────────────────────

def test_stop_during_motion_keeps_position_exact(proto, caps):
    """A global STOP during MoveAxis keeps the position exact (``position_uncertain`` stays
    false)."""
    rate = 0.5 * _max_dps(caps)
    _set_axis(proto, _RA, rate)
    wait_manual_active(proto, _RA)
    pre = axis_position(proto)["ra_deg"]
    detect_deadline = time.monotonic() + 15.0
    while axis_position(proto)["ra_deg"] == pre and time.monotonic() < detect_deadline:
        _set_axis(proto, _RA, rate)
        time.sleep(0.1)
    proto.stop()
    wait_not_moving(proto)
    st = proto.state()
    assert st["state"] == "ready", f"unexpected state: {st['state']}"
    assert st["position_uncertain"] is False, \
        "a global STOP keeps the position exact"


def test_slew_to_admitted_during_move_axis(proto, caps):
    """A valid SLEW_TO during active manual movement is admitted (D28/v4): it terminates the
    manual session, invalidates its authorization, reaches the requested destination and does
    not restore previous tracking."""
    proto.slew_to(6.0, 20.0)
    wait_not_moving(proto)

    auth = _set_axis(proto, _RA, 0.5 * _max_dps(caps))
    wait_manual_active(proto, _RA)
    assert proto.state()["move_axis_ra_active"] is True, "manual session must be active"

    # The finite positioning is admitted during the manual session (no rejection, no deferral).
    proto.slew_to(6.0, 30.0)
    wait_not_moving(proto)

    st = proto.state()
    assert st["state"] == "ready", f"unexpected state: {st['state']}"
    assert st["move_axis_ra_active"] is False, "the manual session was terminated by the slew"
    assert st["tracking_maintained"] is False, "no implicit tracking restoration"

    pos = axis_position(proto)
    assert abs(pos["ra_deg"] - 6.0) < 0.1, f"RA not at destination: {pos['ra_deg']}"
    assert abs(pos["dec_deg"] - 30.0) < 0.1, f"DEC not at destination: {pos['dec_deg']}"

    # The manual authorization was invalidated by the finite positioning: a renewal with the
    # originating id is refused.
    assert proto.move_axis_renew(auth, 0)["ra_outcome"] == 13, \
        "the manual authorization was not invalidated"


def test_park_preempts_move_axis(proto, caps):
    """PARK interrupts an in-progress MoveAxis and leaves the mount parked."""
    _set_axis(proto, _RA, 0.5 * _max_dps(caps))
    wait_manual_active(proto, _RA)
    proto.park()
    wait_not_moving(proto)
    st = proto.state()
    assert st["state"] == "parked", f"unexpected state: {st['state']}"
    proto.unpark()
