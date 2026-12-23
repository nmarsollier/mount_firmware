"""PCNT01 — STEP_CHECK diagnostic (MOUNT v6, additive read command id 19).

Validates the step-pulse diagnostic over CDC on a real mount.  The diagnostic is enabled per
profile (H300 only); on other profiles every case is skipped.

The independent expected frequency is derived from the known-good mechanical reference in
profiles.py (``expected_profile["fine_resolution_arcsec"]``), never from the firmware's own CAPS
report, so a firmware conversion error cannot hide in the check.  The main comparison uses the
firmware's own valid elapsed time (``elapsed_us``) so numerator and denominator refer to the same
interval — no ~1 Hz sample quantization — which makes a <1 % velocity drift detectable at any window
length.  The window is configurable via ``NRM_STEPCHECK_WINDOW_S`` (default 60 s).
"""
import os
import os
import time

import pytest

from conftest import wait_until

# Sidereal tracking rate (deg/s).  This is the exact rate the gateway (mount_panel)
# requests via TRACKING for sidereal mode — its `siderealDps` constant
# (mount_panel/internal/mount/geometry.go) — so the test reproduces real H300
# sidereal tracking at that specific STEP frequency.
TRACK_DPS = 0.004178074
WINDOW_S = float(os.environ.get("NRM_STEPCHECK_WINDOW_S", "60"))
VALID_MEASURING = 1


def _report(msg: str) -> None:
    """Write to the real stdout so the report is visible on pass and fail alike
    (pytest captures sys.stdout, which would hide print() on success)."""
    os.write(1, (msg + "\n").encode())


def _stepcheck_available(proto):
    return proto.step_check()["available"]


def _require_available(proto):
    if not _stepcheck_available(proto):
        pytest.skip("step diagnostic disabled for this profile")


def test_step_check_availability(proto, expected_profile):
    sc = proto.step_check()
    want = 1 if expected_profile.get("stepcheck_enabled") else 0
    assert sc["available"] == want, f"available={sc['available']} != expected {want}"


def test_step_check_structure(proto):
    sc = proto.step_check()
    for ax in ("ra", "dec"):
        a = sc[ax]
        assert a["valid"] in (0, 1, 2), f"{ax}.valid={a['valid']}"
        assert a["elapsed_us"] >= 0
        assert a["expected"] >= 0
        assert a["emitted_valid"] >= 0
        assert a["emitted_total"] >= 0
        if sc["available"]:
            assert a["detected_valid"] >= 0
            assert a["detected_total"] >= 0
        else:
            # No PCNT feedback: the detected counters carry the explicit −1 sentinel.
            assert a["detected_valid"] == -1, f"{ax}.detected_valid={a['detected_valid']}"
            assert a["detected_total"] == -1, f"{ax}.detected_total={a['detected_total']}"


def test_step_check_sidereal_reconciles(proto, expected_profile):
    _require_available(proto)
    # Independent expected frequency: |v|·3600 / resolution, from the known-good reference.
    expected_hz = TRACK_DPS * 3600.0 / expected_profile["fine_resolution_arcsec"]

    proto.tracking(TRACK_DPS, 0.0)
    try:
        wait_until(lambda: proto.state(), lambda st: st["state"] == "tracking", 5.0,
                   "tracking established")
        time.sleep(1.5)   # let the ~1 Hz tick open the measurement window
        start = proto.step_check()
        t0 = time.monotonic()
        time.sleep(WINDOW_S)
        end = proto.step_check()
        host_elapsed_s = time.monotonic() - t0

        s, e = start["ra"], end["ra"]
        assert e["valid"] == VALID_MEASURING, f"window not measuring at end (valid={e['valid']})"

        # Raw deltas over the same interval.
        emitted_delta = e["emitted_valid"] - s["emitted_valid"]
        detected_delta = e["detected_valid"] - s["detected_valid"]
        elapsed_us_delta = e["elapsed_us"] - s["elapsed_us"]

        # ── Quantitative report — always printed, before the assertions ──
        elapsed_fw_s = elapsed_us_delta / 1e6
        expected_pulses = expected_hz * elapsed_fw_s
        emitted_hz = emitted_delta / elapsed_fw_s if elapsed_fw_s > 0 else 0.0
        detected_hz = detected_delta / elapsed_fw_s if elapsed_fw_s > 0 else 0.0
        detected_hz_host = detected_delta / host_elapsed_s if host_elapsed_s > 0 else 0.0

        err_exp_emit = emitted_delta - expected_pulses
        err_exp_det = detected_delta - expected_pulses
        err_emit_det = detected_delta - emitted_delta
        pct_exp_emit = 100.0 * err_exp_emit / expected_pulses if expected_pulses > 0 else 0.0
        pct_exp_det = 100.0 * err_exp_det / expected_pulses if expected_pulses > 0 else 0.0
        pct_emit_det = 100.0 * err_emit_det / emitted_delta if emitted_delta > 0 else 0.0
        host_rel_err_pct = 100.0 * (detected_hz_host - expected_hz) / expected_hz

        _report(
            "\n=== STEP_CHECK quantitative report ===\n"
            f"  requested velocity     = {TRACK_DPS:.12f} deg/s\n"
            f"  expected STEP freq     = {expected_hz:.12f} Hz\n"
            f"  emitted  STEP freq     = {emitted_hz:.12f} Hz\n"
            f"  detected STEP freq     = {detected_hz:.12f} Hz\n"
            f"  detected (host clock)  = {detected_hz_host:.12f} Hz\n"
            f"  elapsed ESP32          = {elapsed_fw_s:.6f} s\n"
            f"  elapsed Host           = {host_elapsed_s:.6f} s\n"
            f"  pulses expected        = {expected_pulses:.6f}\n"
            f"  pulses emitted         = {emitted_delta}\n"
            f"  pulses detected        = {detected_delta}\n"
            f"  err expected->emitted  = {err_exp_emit:+.6f} pulses ({pct_exp_emit:+.9f} %)\n"
            f"  err expected->detected = {err_exp_det:+.6f} pulses ({pct_exp_det:+.9f} %)\n"
            f"  err emitted->detected  = {err_emit_det:+.6f} pulses ({pct_emit_det:+.9f} %)\n"
            f"  err vs host clock      = {host_rel_err_pct:+.9f} %\n"
            "==========================================="
        )

        # Continuity: the valid elapsed must cover essentially the whole host window (a guide
        # would have invalidated the window and shortened it).  Allow ~2 s for tick phase.
        assert 0 < elapsed_us_delta <= host_elapsed_s * 1e6 + 2e6, \
            f"window discontinuity: valid {elapsed_us_delta/1e6:.1f} s vs host {host_elapsed_s:.1f} s"
        assert elapsed_us_delta > (host_elapsed_s - 2.0) * 1e6, \
            f"window shorter than host interval (valid {elapsed_us_delta/1e6:.1f} s)"

        # Emission consistency: emitted == detected (no physical pulse lost/gained).
        assert emitted_delta == detected_delta, \
            f"emitted {emitted_delta} != detected {detected_delta}"

        # MAIN independent check: PCNT-detected vs mathematically-expected over the SAME
        # interval (firmware elapsed_us), so the only noise is pulse quantization (~1 pulse).
        expected_pulses = expected_hz * (elapsed_us_delta / 1e6)
        abs_err = detected_delta - expected_pulses
        rel_err = abs_err / expected_pulses
        # Justification: quantization noise ≈ 1 pulse / (WINDOW_S · rate) ≈ 0.02 % at 60 s.
        # A 0.777 % reduction deviation (300:1 vs 302.35:1) is ~40× that and must fail a 0.5 %
        # tolerance; 0.5 % is ~25× the noise floor.
        assert abs(rel_err) < 0.005, (
            f"relative error {rel_err:+.5f} exceeds 0.5 % — "
            f"detected Δ {detected_delta}, expected {expected_pulses:.1f} pulses over "
            f"{elapsed_us_delta/1e6:.2f} s")

        # SECONDARY independent check with the host monotonic clock (detects a common ESP32
        # clock error).  Its precision is bounded by the ~1 Hz tick quantization (~1 s / window),
        # so it is coarse at short windows — use a 600 s window for sub-1 % clock-error runs.
        host_measured_hz = detected_delta / host_elapsed_s
        host_rel_err = (host_measured_hz - expected_hz) / expected_hz
        assert abs(host_rel_err) < (1.0 / WINDOW_S) + 0.005, (
            f"host-clock error {host_rel_err:+.2f} % over {host_elapsed_s:.1f} s")
    finally:
        proto.tracking_stop()
        wait_until(lambda: proto.state(), lambda st: st["state"] == "ready", 5.0,
                   "tracking stop to reach READY")
