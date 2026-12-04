"""Fixtures and helpers for the unified serial protocol suite (all mounts).

Test selection is driven by the capabilities the mount declares via CAPABILITIES:

  - ``caps``            what the firmware declares (one round-trip).
  - ``expected_profile`` the *expected* values, used ONLY by test_capabilities.py
                       and by the identity resolution below.
  - ``suite_config``    run configuration and tolerances (profile.json).

A test declares its requirements with ``@pytest.mark.requires`` (boolean
capabilities) and ``@pytest.mark.geometry`` (declared geometry); when the
connected mount does not satisfy them the test is skipped with a reason.  Every
value a non-CAPABILITIES test computes comes from ``caps`` (which now publishes
the geometry, mechanical scale, slew ramp and limits) or the effective mount
state — never from hardcoded per-mount values.
"""
import json
import os
import time

import pytest

from client import ProtoClient, detect_serial_port
from oracle import angular_separation_deg, goto_time
import profiles

PROFILE_PATH = os.path.join(os.path.dirname(__file__), "profile.json")


# ── suite config (profile.json: serial port, tolerances) ───────────

class SuiteConfig(dict):
    @classmethod
    def load(cls, path=PROFILE_PATH):
        with open(path) as f:
            return cls(json.load(f))


@pytest.fixture(scope="session")
def suite_config():
    cfg = SuiteConfig.load()
    port = os.environ.get("NRM_SERIAL") or detect_serial_port() or cfg.get("serial_port")
    if port:
        cfg["serial_port"] = port
    else:
        pytest.fail(
            "No CDC serial port found. Connect the board, flash the firmware "
            "(make flash), then re-run."
        )
    return cfg


@pytest.fixture(scope="session")
def proto(suite_config):
    return ProtoClient(suite_config["serial_port"])


@pytest.fixture(scope="session")
def caps(proto):
    """The mount's declared capabilities (single CAPABILITIES round-trip)."""
    return proto.capabilities()


@pytest.fixture(scope="session")
def expected_profile(caps):
    """Resolve and validate the connected mount's identity (profiles.py).

    Identity is validated at session setup, before any fixture may home, change
    configuration or start a move.  The build/CLI profile name (``nrm_ha``) is
    mapped to the protocol ``device_id`` (``nrm-ha``) in this single place.
    """
    device_id = caps["device_id"]
    requested = os.environ.get("NRM_TEST_PROFILE")
    if requested:
        by_build = {p["build_profile"]: p for p in profiles.PROFILES.values()}
        if requested not in by_build:
            valid = ", ".join(sorted(by_build))
            pytest.exit(f"NRM_TEST_PROFILE must be one of {valid} (got {requested!r})")
        if by_build[requested]["device_id"] != device_id:
            pytest.exit(f"requested profile {requested!r} but connected device is {device_id!r}")
    if device_id not in profiles.PROFILES:
        valid = ", ".join(sorted(profiles.PROFILES))
        pytest.exit(f"unknown device_id {device_id!r} (expected one of {valid})")
    return profiles.PROFILES[device_id]


# ── capability-driven selection ─────────────────────────────────────

def pytest_addoption(parser):
    parser.addoption(
        "--allow-limit-modification", action="store_true", default=False,
        help="run tests that modify operational limits (development mounts only)")
    parser.addoption(
        "--nvs-write", action="store_true", default=False,
        help="run the NVS/FLASH-write validation test (cache-safe GPTimer ISR)")


def pytest_configure(config):
    config.addinivalue_line(
        "markers", "requires(*caps): run only if the mount declares every listed capability")
    config.addinivalue_line(
        "markers", "geometry(*geoms): run only on the listed declared geometry")
    config.addinivalue_line(
        "markers", "modify_limits: modifies operational limits (excluded by default)")
    config.addinivalue_line(
        "markers", "nvs_write: issues repeated NVS/FLASH writes (cache-safe ISR validation)")


def pytest_collection_modifyitems(config, items):
    """Skip limit-modifying and NVS-write tests unless their opt-in flag is given.

    The protocol cannot restore arbitrary operational limits (only ``set_*`` at
    the current position or ``clear_limits`` to factory defaults), so those tests
    must not run against a user's configured mount.  Development mounts that are
    prepared to have their limits changed opt in explicitly.  The NVS-write test
    issues repeated FLASH writes, so it is also opt-in.
    """
    skip_limits = not config.getoption("--allow-limit-modification")
    skip_nvs = not config.getoption("--nvs-write")
    for item in items:
        if skip_limits and item.get_closest_marker("modify_limits"):
            item.add_marker(pytest.mark.skip(
                reason="modifies operational limits; run with "
                       "--allow-limit-modification on a dev mount"))
        if skip_nvs and item.get_closest_marker("nvs_write"):
            item.add_marker(pytest.mark.skip(
                reason="issues repeated NVS/FLASH writes; run with --nvs-write"))


def _incompatible_reason(node, caps):
    """Return a skip reason when the node's markers are incompatible with caps."""
    declared = caps.get("caps", {})
    marker = node.get_closest_marker("requires")
    if marker:
        missing = [c for c in marker.args if not declared.get(c)]
        if missing:
            return f"mount does not declare required capability: {missing}"
    marker = node.get_closest_marker("geometry")
    if marker:
        geometry = caps.get("geometry")
        if geometry not in marker.args:
            return f"geometry is {geometry!r}, this test requires {marker.args}"
    return None


@pytest.fixture(autouse=True)
def _enforce_capabilities(request, caps):
    reason = _incompatible_reason(request.node, caps)
    if reason:
        pytest.skip(reason)


# ── bounded polling ───────────────────────────────────────────────

def wait_until(getter, pred, timeout, desc, poll=0.25):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = getter()
        if pred(last):
            return last
        time.sleep(poll)
    raise AssertionError(f"timeout waiting for {desc} (last={last!r})")


def wait_state(proto, pred, timeout, desc):
    return wait_until(lambda: proto.state()["state"], pred, timeout, desc)


def wait_slewing(proto, timeout=10):
    """Wait until the mount reports SLEWING (a command was picked up)."""
    return wait_state(proto, lambda s: s == "slewing", timeout, "state=slewing")


def wait_not_moving(proto, timeout=90):
    """Wait until the mount is idle and stays idle across one poll.

    This only confirms rest (STATE ready/tracking/parked across two reads); it does
    NOT prove that a just-issued command actually ran.  Every STATE read goes
    through ``_ensure_safe``, so a hardware fault, a lost reference
    (position_uncertain) or a communication failure aborts the whole suite with a
    non-zero exit — never just the current test.  A plain timeout (the mount never
    stops) still raises AssertionError for this test only.
    """
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = _ensure_safe(proto, "while waiting to stop")
        if last["state"] in ("ready", "tracking", "parked"):
            time.sleep(0.25)
            last = _ensure_safe(proto, "while confirming rest")
            if last["state"] in ("ready", "tracking", "parked"):
                return
        else:
            time.sleep(0.25)
    raise AssertionError(
        "timeout waiting for mount to stop moving "
        f"(last state={last.get('state')!r}, tracking={last.get('tracking')!r}, "
        f"guiding={last.get('guiding')!r}, "
        f"ra_axis={last.get('ra_axis_deg')!r}, dec_axis={last.get('dec_axis_deg')!r}, "
        f"position_uncertain={last.get('position_uncertain')!r}, "
        f"pier_side={last.get('pier_side')!r})"
    )


# ── site/time setup (GOTO requirement) ────────────────────────────

def setup_site_time(proto):
    """Set a valid site and UTC via the protocol to enable GOTO."""
    proto.config_set(lat=-32.89, lon=-68.83, elevation=750,
                     utc="2026-09-28T02:00:00Z")


# ── celestial / axis helpers ──────────────────────────────────────

def assert_angular_close(ra1, dec1, ra2, dec2, tol_deg, ctx=""):
    """Spherical angular distance between two equatorial positions."""
    sep = angular_separation_deg(ra1, dec1, ra2, dec2)
    assert sep <= tol_deg, f"{ctx} separation {sep:.4f}° > tolerance {tol_deg}°"


def axis_position(proto):
    """Physical axis position from the protocol STATE snapshot."""
    st = proto.state()
    return {
        "ra_deg": st["ra_axis_deg"],
        "dec_deg": st["dec_axis_deg"],
        "ra_steps": st["ra_steps"],
        "dec_steps": st["dec_steps"],
    }


def deg_per_step(caps):
    """Angular step scale from the mechanical parameters declared in CAPABILITIES."""
    return caps["full_step_deg"] / (caps["canonical_microsteps"] * caps["gear_ratio"])


def steps_per_deg(caps):
    """Angular resolution of the mount, in steps per degree."""
    return 1.0 / deg_per_step(caps)


# Below this resolution a guide pulse or a short tracking window emits too few
# steps to be measured reliably.  NRM-HA (~10 700 steps/deg) and BFT
# (~17 800) are well above it; Monturita (~286) is below.
FINE_RESOLUTION_STEPS_PER_DEG = 5000


def require_fine_resolution(caps):
    """Skip the test when the mount's resolution is too coarse to measure the
    step counts it relies on (per-pulse guide, short tracking windows)."""
    spd = steps_per_deg(caps)
    if spd < FINE_RESOLUTION_STEPS_PER_DEG:
        pytest.skip(f"mount resolution too coarse for this test ({spd:.0f} steps/deg)")


def require_coarse_resolution(caps):
    """Skip the test when the mount's resolution is fine (the fine-resolution
    test already covers this scenario)."""
    if steps_per_deg(caps) >= FINE_RESOLUTION_STEPS_PER_DEG:
        pytest.skip("mount resolution is fine; covered by the fine-resolution test")


def celestial_dec_at_dec_axis(dec_axis_deg):
    """Celestial DEC whose positive-D axis position is ``dec_axis_deg``.

    Both geometries place dec_axis = celestial DEC + 90 on the positive-D side
    (German pierEast: dec_axis = DEC + 90; fork south: D = 90 − p·dec = 90 + dec).
    """
    return dec_axis_deg - 90.0


def move_dec_off_pole(proto, degrees=30.0):
    """Home, then move DEC away from the reference/pole position."""
    home_to_origin(proto)
    proto.action("move", axis="dec", degrees=degrees, speed=4)
    wait_not_moving(proto)


def goto_and_arrive(proto, ra, dec, speed=4):
    """Issue a goto and wait until the mount is idle again."""
    proto.action("goto", ra=ra, dec=dec, speed=speed)
    wait_not_moving(proto)


# Canonical steps within which `home` must land the counters at the origin.  The
# home slew targets exactly (0,0) and its residual correction is exact, so 1 step
# is a defensive margin, not a real tolerance.
_HOME_STEP_TOL = 1

# Exit code for a safety abort: non-zero so a scripted run detects the failure
# (pytest.exit defaults to 0 = success).
_ABORT_RETURNCODE = 3


def _ensure_safe(proto, when):
    """Abort the suite (non-zero exit) if the mount is in ERROR or position_uncertain.

    Reads STATE with direct field access — a missing field is an error, never
    silently treated as a safe/zero value.
    """
    try:
        st = proto.state()
        state = st["state"]
        uncertain = st["position_uncertain"]
    except Exception as exc:
        pytest.exit(f"cannot read STATE {when} ({exc}); link down or missing fields — aborting",
                    returncode=_ABORT_RETURNCODE)
    if state == "error":
        pytest.exit(f"mount in ERROR {when} — aborting the suite",
                    returncode=_ABORT_RETURNCODE)
    if uncertain:
        pytest.exit(f"position_uncertain {when} — aborting the suite "
                    "(never re-reference HOME automatically)",
                    returncode=_ABORT_RETURNCODE)
    return st


def _safe_stop(proto):
    """Best-effort safe stop — the abort below is the real failure signal."""
    try:
        proto.action("stop")
    except Exception:
        pass


# Firmware-wide constants the HOME timeout mirrors (motors.h and
# motors_step_generator_hw.h): the normal pulse budget and the finest physical
# microstep resolution, plus the ~10 % headroom margin applied by the HOME
# planner when it refines MRES to land exactly on the origin.
_HOME_PULSE_BUDGET_HZ = 20000
_HOME_MAX_MICROSTEPS = 128
_HOME_SPEED_HEADROOM = 0.9


def _home_timeout(proto, st):
    """Home duration from the current axis distances, at the slowest home speed.

    HOME requests the slew ceiling, but when an axis distance is not divisible by
    the coarse step grid it refines MRES up to the finest resolution (128) to land
    exactly on the origin, and that finer resolution caps the speed to
    ``headroom × pulse_budget × full_step / (gear × mres)`` (the 0.9 headroom is
    the same margin the HOME planner applies).  The worst-case speed is the
    minimum of that capped speed and the slew ceiling — which only matters for
    the low-reduction profile, where the budget allows more than max_slew_dps.
    """
    try:
        caps = proto.capabilities()
        ramp = {"accel_dps2": caps["slew"]["accel_dps2"],
                "decel_dps2": caps["slew"]["decel_dps2"]}
        max_slew = caps["slew_speeds_dps"][-1]
        budget_speed = (_HOME_SPEED_HEADROOM * _HOME_PULSE_BUDGET_HZ
                        * caps["full_step_deg"]
                        / (caps["gear_ratio"] * _HOME_MAX_MICROSTEPS))
        speed = min(max_slew, budget_speed)
    except Exception:
        return 120.0   # conservative fallback
    ra_dist = abs(st.get("ra_axis_deg", 0.0))
    dec_dist = abs(st.get("dec_axis_deg", 0.0))
    try:
        duration = goto_time(ra_dist, dec_dist, speed, ramp)
    except Exception:
        return 120.0
    return max(duration + 30.0, 60.0)


def home_to_origin(proto, timeout=None):
    """Return to the existing origin and guarantee a certain, safe reference.

    Uses only ``action home`` (return to the *existing* origin) — never redefines
    HOME.  Any failure to return or confirm rest stops the mount (best-effort) and
    aborts the whole suite with a non-zero exit code; no other movement runs.
    """
    st = _ensure_safe(proto, "before homing")
    if timeout is None:
        timeout = _home_timeout(proto, st)

    try:
        proto.action("home")
        wait_until(lambda: axis_position(proto),
                   lambda p: abs(p["ra_steps"]) <= _HOME_STEP_TOL
                             and abs(p["dec_steps"]) <= _HOME_STEP_TOL,
                   timeout, "home to reach the origin")
        wait_not_moving(proto, timeout=timeout)
    except Exception as exc:
        _safe_stop(proto)
        pytest.exit(f"home failed or did not confirm rest ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)

    try:
        st = proto.state()
    except Exception as exc:
        _safe_stop(proto)
        pytest.exit(f"cannot read STATE after home ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)

    if st["state"] == "error":
        pytest.exit("mount entered ERROR during home — aborting the suite",
                    returncode=_ABORT_RETURNCODE)
    if st["position_uncertain"]:
        pytest.exit("position_uncertain after home — aborting the suite",
                    returncode=_ABORT_RETURNCODE)
    if abs(st["ra_steps"]) > _HOME_STEP_TOL or abs(st["dec_steps"]) > _HOME_STEP_TOL:
        pytest.exit("home did not reach the origin "
                    f"(ra_steps={st['ra_steps']}, dec_steps={st['dec_steps']}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    return st


def wait_tracking(proto, mode, timeout=10):
    """Wait until the protocol reports the given tracking mode."""
    return wait_until(lambda: proto.state()["tracking"],
                      lambda t: t == mode, timeout, f"tracking={mode}")


def assert_goto_duration(proto, caps, ra, dec, speed_dps=None, speed_rate=4,
                         slack_s=3.0, factor=1.35):
    """Issue a goto and assert the wall-clock duration matches the slew model.

    ``speed_dps`` defaults to the declared speed for ``speed_rate``; the ramp
    window comes from the ``slew`` object CAPABILITIES must declare.
    """
    if speed_dps is None:
        speed_dps = caps["slew_speeds_dps"][speed_rate - 1]
    ramp = caps["slew"]

    start = axis_position(proto)
    t0 = time.monotonic()
    proto.action("goto", ra=ra, dec=dec, speed=speed_rate)
    wait_not_moving(proto)
    elapsed = time.monotonic() - t0
    end = axis_position(proto)

    ra_dist = abs(end["ra_deg"] - start["ra_deg"])
    dec_dist = abs(end["dec_deg"] - start["dec_deg"])
    expected = goto_time(ra_dist, dec_dist, speed_dps, ramp)

    st = proto.state()
    assert_angular_close(st["ra"], st["dec"], ra, dec, 0.1, "goto arrival")

    lower = expected * 0.5
    upper = expected * factor + slack_s
    assert elapsed >= lower, \
        f"goto finished in {elapsed:.2f}s, suspiciously < {lower:.2f}s"
    assert elapsed <= upper, \
        f"goto took {elapsed:.2f}s, more than expected {upper:.2f}s"
    return {"elapsed": elapsed, "expected": expected,
            "ra_dist": ra_dist, "dec_dist": dec_dist,
            "final_ra": st["ra"], "final_dec": st["dec"],
            "start_axis": start, "end_axis": end}


# ── connection / module fixtures ──────────────────────────────────

@pytest.fixture(scope="module", autouse=True)
def _home_each_module(request, proto, caps, expected_profile):
    """Home once per test module so motion tests start from a known position.

    The module's markers are evaluated first, and so are the individual tests'
    markers when every test in the module is incompatible — so no HOME or limit
    change runs for a module that will be entirely skipped.
    """
    module = request.node
    reason = _incompatible_reason(module, caps)
    if reason is None:
        items = [i for i in request.session.items
                 if i.nodeid.startswith(module.nodeid + "::")]
        if items and all(_incompatible_reason(i, caps) for i in items):
            reason = "all tests in this module are incompatible with the connected mount"
    if reason:
        pytest.skip(reason)
    _ensure_safe(proto, "before module home")
    try:
        proto.action("unpark")
        proto.action("stop")
    except Exception as exc:
        pytest.exit(f"module preparation failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    home_to_origin(proto)


@pytest.fixture(autouse=True)
def _settle(proto, expected_profile, _abort_on_unsafe_state):
    """Reset to a known READY state (no motion, no manual rates) around each test.

    Depends on ``_abort_on_unsafe_state`` so the safety gate runs before this
    reset (setup) and after it (teardown), without relying on implicit order.
    Any STOP/preparation/communication failure aborts the suite (non-zero exit).

    The teardown sends only ``stop`` (clears tracking/motion): it never sends a
    ``control`` setpoint, so an unsafe condition observed by the later safety gate
    never triggers new movement consignas.
    """
    try:
        proto.action("stop")
        proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
    except Exception as exc:
        pytest.exit(f"settle setup failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    yield
    try:
        proto.action("stop")
    except Exception as exc:
        pytest.exit(f"settle teardown failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)


@pytest.fixture(autouse=True)
def _abort_on_unsafe_state(proto):
    """Safety gate around every test: never move while unsafe, never continue
    after losing the reference.

    setup — refuse to run if the mount is already in ERROR or position_uncertain
    (a prior test lost the reference; do not move, do not re-home).
    teardown — stop only if still moving and confirm rest, then abort if ERROR or
    position_uncertain.  A failed STOP, an unconfirmed rest, or an unreadable
    STATE also aborts (never silently).
    """
    _ensure_safe(proto, "before a test")

    yield

    # Teardown: bring the mount to a confirmed rest before the safety check.
    try:
        st = proto.state()
    except Exception as exc:
        pytest.exit(f"cannot read STATE after a test ({exc}); link down — aborting",
                    returncode=_ABORT_RETURNCODE)
    if st["state"] == "slewing":
        try:
            proto.action("stop")
            wait_not_moving(proto, timeout=10)
        except Exception as exc:
            pytest.exit(f"STOP after test failed or did not confirm rest ({exc}) — aborting",
                        returncode=_ABORT_RETURNCODE)
        try:
            st = proto.state()
        except Exception as exc:
            pytest.exit(f"cannot read STATE after STOP ({exc}); link down — aborting",
                        returncode=_ABORT_RETURNCODE)
    if st["state"] == "error":
        pytest.exit("mount entered ERROR (hardware fault) during a test — aborting the suite",
                    returncode=_ABORT_RETURNCODE)
    if st["position_uncertain"]:
        pytest.exit("position_uncertain after a test — aborting the suite "
                    "(never re-reference HOME automatically)",
                    returncode=_ABORT_RETURNCODE)
