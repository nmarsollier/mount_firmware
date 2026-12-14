"""MoveAxis continuous — quantitative validation of the continuous-velocity executor (MOUNT v6).

Complements the functional tests in test_man.py (basic manual motion, per-axis limits,
setpoint rejection) with the *quantitative* validation of the continuous MoveAxis executor
over the CDC-ACM protocol:

  - constant speed (steady-state velocity × time proportionality);
  - frequent re-authorization (10/20 Hz) without rejection;
  - variable-speed sequences (increase, reduce, reverse) with acceleration-limited transitions;
  - axis independence;
  - maximum-speed performance (one and both axes);
  - lifecycle (STOP keeps the position exact, SLEW_TO admitted, PARK preempts).

The maximum manual velocity is the **effective maximum MoveAxis velocity** (the High
configuration's effective ceiling, ``high_velocity_dps``, MA10): MoveAxis auto-selects High for
fast motion, so ``high_velocity_dps`` is the effective MoveAxis ceiling.  A MoveAxis setpoint
above it is saturated to the ceiling (never rejected, MA10 saturation).

Velocity changes are not instantaneous: MA10 rapid motion applies acceleration-limited
velocity-transition curves (and reversals pass through zero), while fine (StealthChop-regime)
motion applies direct updates.  The displacement tests therefore wait for the executed velocity
to reach the admitted target before measuring steady-state displacement, and the variable-speed
tests integrate an independent transition model over the actual wall-clock of each interval.

The authorization is renewable (250 ms lifetime, D24): a manual correction must be renewed with
its originating id across the observation window, and each per-axis renewal outcome is verified.
"""
import time

import pytest

from conftest import axis_position, home_to_origin, wait_manual_active, wait_not_moving

# ── tolerance model ─────────────────────────────────────────────────────────

_COMMIT_S = 0.02         # committed-motion window at a velocity change/STOP: the CDC
                         # cancel/STATE round-trip plus one emission opportunity
_QUANT_DEG = 0.01        # fixed quantization floor (degrees) across every profile
_VEL_TOL_FRAC = 0.02     # steady-state stabilization tolerance (fraction of the target)
_REST_VEL_TOL = 0.01     # executed velocity below which an axis is considered at rest (deg/s)
_STAB_MARGIN_S = 1.0     # stabilization timeout margin beyond the transition time

_RA = "ra"
_DEC = "dec"


def _max_dps(caps):
    """Maximum usable manual velocity: the effective MoveAxis ceiling (High configuration)."""
    return caps["high_velocity_dps"]


def _tol_deg(rate_dps):
    return abs(rate_dps) * _COMMIT_S + _QUANT_DEG


def _diag(caps, **extra):
    out = {
        "profile": caps.get("device_id"),
        "max_move_axis_dps": _max_dps(caps),
        "accel_dps2": caps.get("accel_dps2"),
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
    conceal the expiry."""
    res = proto.move_axis_renew(ra_auth, dec_auth)
    if ra_auth != 0:
        assert res["ra_outcome"] == 0, "RA authorization expired during the measurement"
    if dec_auth != 0:
        assert res["dec_outcome"] == 0, "DEC authorization expired during the measurement"
    return res


def _stabilize(proto, caps, ra_auth, dec_auth, ra_rate, dec_rate):
    """Wait until the executed velocity reaches the admitted target (steady-state) on every moving
    axis, renewing the authorization.  The transition deadline is derived from the actual initial
    executed velocity and the target (``abs(target - initial_exec) / accel``) so a hot velocity
    replacement with a nonzero initial velocity is bounded correctly.  Returns the stabilized
    STATE."""
    accel = caps["accel_dps2"]
    st0 = proto.state()

    def _transit_s(rate, exec0):
        if rate == 0.0:
            return 0.0
        return abs(rate - exec0) / accel

    tmax = max(_transit_s(ra_rate, st0["ra_exec_dps"]),
               _transit_s(dec_rate, st0["dec_exec_dps"]))
    deadline = time.monotonic() + (tmax + _STAB_MARGIN_S)

    def _stable(st):
        ra_ok = ra_rate == 0.0 or abs(st["ra_exec_dps"] - ra_rate) <= _VEL_TOL_FRAC * abs(ra_rate)
        dec_ok = dec_rate == 0.0 or abs(st["dec_exec_dps"] - dec_rate) <= _VEL_TOL_FRAC * abs(dec_rate)
        return ra_ok and dec_ok

    st = st0
    while not _stable(st) and time.monotonic() < deadline:
        _renew(proto, ra_auth, dec_auth)
        time.sleep(0.05)
        st = proto.state()
    assert _stable(st), (
        f"executed velocity never stabilized: ra_exec={st['ra_exec_dps']:.4f} (target {ra_rate}), "
        f"dec_exec={st['dec_exec_dps']:.4f} (target {dec_rate})")
    return st


def _wait_rest(proto, timeout_s=30.0):
    """Wait for actual rest: the lifecycle state is ready and both executed velocities are zero.
    A MoveAxis cancellation or STOP acknowledgment does not imply actual rest."""
    deadline = time.monotonic() + timeout_s
    last = proto.state()
    while time.monotonic() < deadline:
        last = proto.state()
        if last["state"] == "ready" \
           and abs(last["ra_exec_dps"]) <= _REST_VEL_TOL \
           and abs(last["dec_exec_dps"]) <= _REST_VEL_TOL:
            return last
        time.sleep(0.05)
    raise AssertionError(
        f"never reached rest: state={last['state']} ra_exec={last['ra_exec_dps']:.4f} "
        f"dec_exec={last['dec_exec_dps']:.4f}")


def _measure_axes(proto, caps, ra_rate, dec_rate, duration_s):
    """Admit constant velocities, wait for the executed velocity to reach steady-state, then measure
    the displacement over ``duration_s`` (excluding the initial acceleration).  Returns the measured
    displacement and the stabilization telemetry for diagnostics."""
    ra_auth = _set_axis(proto, _RA, ra_rate)
    dec_auth = _set_axis(proto, _DEC, dec_rate)

    st = _stabilize(proto, caps, ra_auth, dec_auth, ra_rate, dec_rate)

    start = axis_position(proto)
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

    if ra_rate != 0.0:
        proto.move_axis(_RA, 0.0)
    if dec_rate != 0.0:
        proto.move_axis(_DEC, 0.0)
    _wait_rest(proto)

    return {
        "ra_disp_deg": end["ra_deg"] - start["ra_deg"],
        "dec_disp_deg": end["dec_deg"] - start["dec_deg"],
        "duration": t1 - t0,
        "ra_limited_dps": st["ra_limited_dps"],
        "dec_limited_dps": st["dec_limited_dps"],
        "ra_exec_dps": st["ra_exec_dps"],
        "dec_exec_dps": st["dec_exec_dps"],
        "active_config": st["active_config"],
    }


def _measure_axis(proto, caps, axis, rate, duration_s):
    m = _measure_axes(proto, caps,
                      rate if axis == _RA else 0.0,
                      rate if axis == _DEC else 0.0,
                      duration_s)
    key = "ra" if axis == _RA else "dec"
    return {"disp_deg": m[f"{key}_disp_deg"],
            "duration": m["duration"],
            "limited_dps": m[f"{key}_limited_dps"],
            "exec_dps": m[f"{key}_exec_dps"],
            "active_config": m["active_config"]}


def _transition_rapid(v0, v1, threshold):
    """Whether a velocity transition is acceleration-limited (rapid) or direct (fine), matching the
    firmware's per-axis, per-transition decision: rapid when either the instantaneous velocity or
    the target exceeds the hybrid threshold (the braking-limited target reduces to the target here,
    since the tests stay well inside the operational limits)."""
    return abs(v0) > threshold or abs(v1) > threshold


def _axis_transition(v0, v1, dur, accel, threshold, dt=0.001):
    """Displacement of one axis over ``dur`` seconds while transitioning from ``v0`` toward ``v1``,
    plus the hold at ``v1``.  A direct (fine) transition is instantaneous; a rapid transition ramps
    at ``accel`` (reversals pass through zero, and an incomplete transition is carried forward).
    Returns (displacement, terminal velocity)."""
    if v0 == v1:
        return v1 * dur, v1
    if not _transition_rapid(v0, v1, threshold):
        return v1 * dur, v1
    disp = 0.0
    v = v0
    t = 0.0
    while t < dur:
        step = min(dt, dur - t)
        if v < v1:
            v = min(v1, v + accel * step)
        elif v > v1:
            v = max(v1, v - accel * step)
        disp += v * step
        t += step
    return disp, v


def _run_sequence(proto, caps, threshold, seq):
    """Drive both axes through ``seq = [(ra_dps, dec_dps, hold_s), ...]`` in one session, renewing
    the authorization, and return the measured displacement plus an independent expected
    displacement that integrates per-axis acceleration-limited (or direct) transitions over the
    actual wall-clock of each interval."""
    accel = caps["accel_dps2"]
    ra_auth = _set_axis(proto, _RA, seq[0][0])
    dec_auth = _set_axis(proto, _DEC, seq[0][1])

    # Stabilize the first velocity so the initial ramp is excluded from the measurement.
    _stabilize(proto, caps, ra_auth, dec_auth, seq[0][0], seq[0][1])
    start = axis_position(proto)

    exp_ra = exp_dec = 0.0
    v_ra, v_dec = seq[0][0], seq[0][1]
    transitions = []   # per-segment diagnostics
    t_prev = time.monotonic()
    for i, (ra_t, dec_t, hold) in enumerate(seq):
        hold_deadline = t_prev + hold
        while True:
            _renew(proto, ra_auth, dec_auth)
            remaining = hold_deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(0.1, remaining))
        t_now = time.monotonic()
        dur = t_now - t_prev
        st = proto.state()
        if i == 0:
            # The first velocity is already stabilized: constant over this interval.
            d_ra = v_ra * dur
            d_dec = v_dec * dur
        else:
            d_ra, v_ra = _axis_transition(v_ra, ra_t, dur, accel, threshold)
            d_dec, v_dec = _axis_transition(v_dec, dec_t, dur, accel, threshold)
        exp_ra += d_ra
        exp_dec += d_dec
        transitions.append({
            "i": i, "dur_s": dur,
            "ra_requested": ra_t, "dec_requested": dec_t,
            "ra_limited": st["ra_limited_dps"], "dec_limited": st["dec_limited_dps"],
            "ra_exec": st["ra_exec_dps"], "dec_exec": st["dec_exec_dps"],
            "ra_exp_deg": d_ra, "dec_exp_deg": d_dec,
        })
        if i + 1 < len(seq):
            ra_auth = _set_axis(proto, _RA, seq[i + 1][0])
            dec_auth = _set_axis(proto, _DEC, seq[i + 1][1])
        t_prev = t_now

    end = axis_position(proto)
    proto.move_axis(_RA, 0.0)
    proto.move_axis(_DEC, 0.0)
    _wait_rest(proto)
    return {
        "ra_disp_deg": end["ra_deg"] - start["ra_deg"],
        "dec_disp_deg": end["dec_deg"] - start["dec_deg"],
        "exp_ra_deg": exp_ra,
        "exp_dec_deg": exp_dec,
        "transitions": transitions,
    }


def _send_at_hz(proto, axis, rate, hz, total_s):
    """Re-authorize the same velocity at ~``hz`` for ``total_s``.  Returns (count, effective hz).
    A re-authorization with an unchanged velocity must never be rejected."""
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


# ── lifecycle: a known, safe reference before each case ─────────────────────

@pytest.fixture(autouse=True)
def _return_to_origin(proto):
    """Return to the existing origin before each test, without redefining HOME."""
    home_to_origin(proto)
    yield


# ── 3. constant speed ───────────────────────────────────────────────────────

_CONST_FRACTIONS = [0.06, 0.35, 0.85]   # low, intermediate, high (all < the effective ceiling)
_CONST_DURATION = 2.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
@pytest.mark.parametrize("fraction", _CONST_FRACTIONS)
def test_constant_speed_displacement(proto, caps, axis, fraction):
    """Steady-state displacement is proportional to velocity × time, in both directions."""
    rate = fraction * _max_dps(caps)
    for sign in (+1, -1):
        v = sign * rate
        m = _measure_axis(proto, caps, axis, v, _CONST_DURATION)
        expected_deg = v * m["duration"]
        tol = _tol_deg(v)
        assert abs(m["disp_deg"] - expected_deg) <= tol, (
            f"{axis} at {v} deg/s: displaced {m['disp_deg']:.5f}° vs expected {expected_deg:.5f}° "
            f"(tol {tol:.5f}°)\n{_diag(caps, requested=v, duration=m['duration'],
                                       limited=m['limited_dps'], exec=m['exec_dps'],
                                       active_config=m['active_config'])}")


# ── 4. frequent re-authorization ────────────────────────────────────────────

_FREQ_RATE_FRACTION = 0.30
_FREQ_TOTAL = 2.0


@pytest.mark.parametrize("hz", [10, 20])
def test_frequent_updates_equivalent(proto, caps, hz):
    """Re-authorizing the same velocity at ``hz`` is never rejected and produces the same
    steady-state displacement as a single continuous run (identical measurement boundaries)."""
    rate = _FREQ_RATE_FRACTION * _max_dps(caps)

    single = _measure_axis(proto, caps, _RA, rate, _FREQ_TOTAL)

    # Repeated path: admit, stabilize to steady-state, then re-authorize at ``hz`` over the same
    # measurement window — the same stabilization and measurement boundaries as the single path.
    auth = _set_axis(proto, _RA, rate)
    _stabilize(proto, caps, auth, 0, rate, 0.0)
    start = axis_position(proto)["ra_deg"]
    count, eff_hz = _send_at_hz(proto, _RA, rate, hz, _FREQ_TOTAL)
    end = axis_position(proto)["ra_deg"]
    proto.move_axis(_RA, 0.0)
    wait_not_moving(proto)
    repeated_deg = end - start

    equiv_tol = abs(rate) * 2 * _COMMIT_S + _QUANT_DEG
    assert abs(repeated_deg - single["disp_deg"]) <= equiv_tol, (
        f"re-authorization at {hz} Hz not equivalent: single {single['disp_deg']:.5f}° vs "
        f"repeated {repeated_deg:.5f}° (tol {equiv_tol:.5f}°)\n"
        f"{_diag(caps, count=count, effective_hz=eff_hz, target_hz=hz, rate=rate)}")


# ── 5. variable speeds ──────────────────────────────────────────────────────

_VAR_FRACTIONS = [0.60, 0.15, -0.40, 0.30]   # increase, reduce, reverse, rise
_VAR_HOLD = 1.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
def test_variable_speed_sequence(proto, caps, expected_profile, axis):
    """The displacement integrates the velocity sequence with per-transition acceleration-limited
    (or direct) transitions."""
    maxd = _max_dps(caps)
    seq = [(f * maxd if axis == _RA else 0.0,
            f * maxd if axis == _DEC else 0.0, _VAR_HOLD)
           for f in _VAR_FRACTIONS]
    r = _run_sequence(proto, caps, expected_profile["rapid_threshold_dps"], seq)
    key = "ra" if axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = abs(maxd) * 2 * _COMMIT_S + _QUANT_DEG
    assert abs(disp - expected) <= tol, (
        f"{axis}: displaced {disp:.5f}° vs model {expected:.5f}° "
        f"(tol {tol:.5f}°) for sequence {_VAR_FRACTIONS}\n"
        f"transitions={r['transitions']}\n{_diag(caps)}")


def test_both_axes_atomic_updates(proto, caps, expected_profile):
    """Each axis integrates its own sequence when both are updated in one session."""
    maxd = _max_dps(caps)
    ra_fracs = [0.60, 0.15, -0.40, 0.30]
    dec_fracs = [-0.30, 0.50, 0.20, -0.10]
    seq = [(ra * maxd, dec * maxd, _VAR_HOLD)
           for ra, dec in zip(ra_fracs, dec_fracs)]
    r = _run_sequence(proto, caps, expected_profile["rapid_threshold_dps"], seq)
    tol = abs(maxd) * 2 * _COMMIT_S + _QUANT_DEG
    assert abs(r["ra_disp_deg"] - r["exp_ra_deg"]) <= tol, (
        f"RA: {r['ra_disp_deg']:.5f}° vs {r['exp_ra_deg']:.5f}° (tol {tol:.5f}°)\n"
        f"transitions={r['transitions']}")
    assert abs(r["dec_disp_deg"] - r["exp_dec_deg"]) <= tol, (
        f"DEC: {r['dec_disp_deg']:.5f}° vs {r['exp_dec_deg']:.5f}° (tol {tol:.5f}°) "
        f"for {ra_fracs} / {dec_fracs}\ntransitions={r['transitions']}")


# ── 8. axis independence ────────────────────────────────────────────────────

_IND_CONST_FRACTION = 0.35
_IND_DISTURB_FRACTIONS = [0.60, 0.15, -0.50, 0.0]   # ends at a localized zero
_IND_HOLD = 0.7


@pytest.mark.parametrize("const_axis,disturb_axis",
                         [(_DEC, _RA), (_RA, _DEC)])
def test_axis_independence(proto, caps, expected_profile, const_axis, disturb_axis):
    """The undisturbed axis keeps its displacement while the other changes velocity, reverses
    and zeroes (localized)."""
    maxd = _max_dps(caps)
    const_rate = _IND_CONST_FRACTION * maxd

    seq = []
    for frac in _IND_DISTURB_FRACTIONS:
        ra = const_rate if const_axis == _RA else (frac * maxd if disturb_axis == _RA else 0.0)
        dec = const_rate if const_axis == _DEC else (frac * maxd if disturb_axis == _DEC else 0.0)
        seq.append((ra, dec, _IND_HOLD))

    r = _run_sequence(proto, caps, expected_profile["rapid_threshold_dps"], seq)
    key = "ra" if const_axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = _tol_deg(const_rate)
    assert abs(disp - expected) <= tol, (
        f"axis {const_axis} displaced {disp:.5f}° vs {expected:.5f}° "
        f"(tol {tol:.5f}°) while {disturb_axis} varied\n"
        f"transitions={r['transitions']}\n{_diag(caps)}")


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
        expected = maxd * m["duration"]
        tol = _tol_deg(maxd)
        assert abs(m["disp_deg"] - expected) <= tol, (
            f"{axis} at {maxd} deg/s: {m['disp_deg']:.4f}° vs {expected:.4f}° "
            f"(tol {tol:.4f}°)\n{_diag(caps, requested=maxd, duration=m['duration'],
                                       limited=m['limited_dps'], exec=m['exec_dps'])}")
    _assert_no_fault(proto)


def test_max_speed_both_axes(proto, caps):
    """Both axes at the MoveAxis functional ceiling simultaneously, without fault or loss."""
    maxd = _max_dps(caps)
    m = _measure_axes(proto, caps, maxd, maxd, _MAX_DURATION)
    expected = maxd * m["duration"]
    tol = _tol_deg(maxd)
    assert abs(m["ra_disp_deg"] - expected) <= tol, (
        f"RA at {maxd} deg/s: {m['ra_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")
    assert abs(m["dec_disp_deg"] - expected) <= tol, (
        f"DEC at {maxd} deg/s: {m['dec_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")
    _assert_no_fault(proto)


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
