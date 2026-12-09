"""Fixtures and helpers for the MOUNT v4 serial protocol suite (all mounts).

Test selection is driven by the capabilities the mount declares via CAPS:

  - ``caps``            what the firmware declares (one round-trip).
  - ``expected_profile`` the *expected* values, used ONLY by test_capabilities.py
                       and by the identity resolution below.
  - ``suite_config``    run configuration and tolerances (profile.json).

A test declares its requirements with ``@pytest.mark.requires`` (boolean
capabilities) and ``@pytest.mark.geometry`` (declared geometry); when the
connected mount does not satisfy them the test is skipped with a reason.  MOUNT v4
exposes mechanical capabilities and executed positions only (D31/D32): positions
are asserted in degrees, never canonical steps; there is no astronomical
coordinate, site/time or tracking-mode logic in this harness.
"""
import json
import os
import time

import pytest

from client import ProtoClient, detect_serial_port
from oracle import goto_time
import profiles

PROFILE_PATH = os.path.join(os.path.dirname(__file__), "profile.json")

# ── deferred astronomical CDC tests (MOUNT v4 moved astronomy to the gateway) ─
#
# MOUNT v4 removes astronomical coordinates, site/time, sidereal time, celestial guide
# directions, tracking modes and pier-side from the wire (D06/D07/D08/D34).  The CDC tests
# that asserted those v2 behaviours are preserved on disk (their historical coverage is
# mapped in docs/audit/ASTRO01_AUDIT.md) but are excluded from collection: their requirements are
# covered by the Go ASTRO01.6 geometry / tracking-rate / guide-direction tests and will be
# re-homed in ASTRO01.7.6 / ASTRO01.8 integration.  This is an explicit deferral, not a
# capability-driven skip — those tests can never run against a v3 mount.
collect_ignore = [
    "test_cfg.py",
    "test_got.py",
    "test_got_flip.py",
    "test_got_guide.py",
    "test_got_limits.py",
    "test_got_meridian.py",
    "test_got_seq.py",
    "test_got_sites.py",
    "test_got_speed.py",
    "test_got_time.py",
    "test_got_tracking.py",
    "test_mer.py",
]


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
    """The mount's declared capabilities (single CAPS round-trip)."""
    return proto.caps()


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

    Operational limits are persistent, so those tests must not run against a user's
    configured mount.  Development mounts that are prepared to have their limits changed
    opt in explicitly.  The NVS-write test issues repeated FLASH writes, so it is also
    opt-in.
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
    marker = node.get_closest_marker("requires")
    if marker:
        # MOUNT v4 CAPS carries no boolean capability flags: capability tests use
        # geometry/limits, so `requires` markers are no longer meaningful here.
        pass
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


def wait_manual_active(proto, axis, timeout=10):
    """Wait until the given axis's MoveAxis manual component is active.

    MOUNT v4 does not report the high-level state as SLEWING for a MoveAxis-initiated continuous
    session (the session is TRACKING); the per-axis manual-component flag is the authoritative
    indicator that MOVE_AXIS was admitted and the manual correction is running.  ``axis`` is
    ``"ra"`` or ``"dec"``.
    """
    key = "move_axis_ra_active" if axis == "ra" else "move_axis_dec_active"
    return wait_until(lambda: proto.state(), lambda st: st[key] is True,
                      timeout, f"move_axis_{axis}_active")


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
        f"(last state={last.get('state')!r}, ra_deg={last.get('ra_deg')!r}, "
        f"dec_deg={last.get('dec_deg')!r}, "
        f"position_uncertain={last.get('position_uncertain')!r})"
    )


# ── mechanical position helpers ───────────────────────────────────

def axis_position(proto):
    """Executed mechanical axis position in degrees (MOUNT v4 STATE)."""
    st = proto.state()
    return {"ra_deg": st["ra_deg"], "dec_deg": st["dec_deg"]}


# ── safety ─────────────────────────────────────────────────────────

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
        proto.stop()
    except Exception:
        pass


def _home_timeout(proto, st):
    """Home duration from the current axis distance and the public slew ceiling/ramp.

    SLEW_TO drives at max_slew_dps; the fine correction that lands exactly on the
    origin runs at the finest resolution and may be slower, so a fixed margin is
    added on top of the closed-form slew model.  Uses only public capabilities
    (max_slew_dps + accel/decel), not the internal step scale (E496).
    """
    try:
        caps = proto.caps()
        max_slew = caps["max_slew_dps"]
        ramp = {"accel_dps2": caps["slew"]["accel_dps2"],
                "decel_dps2": caps["slew"]["decel_dps2"]}
        duration = goto_time(abs(st["ra_deg"]), abs(st["dec_deg"]), max_slew, ramp)
    except Exception:
        return 120.0
    return max(duration + 30.0, 60.0)


def home_to_origin(proto, timeout=None):
    """Return to the existing origin and guarantee a certain, safe reference.

    Uses only ``slew_to(0, 0)`` (return to the *existing* origin) — never redefines
    HOME via SET_HOME.  Any failure to return or confirm rest stops the mount
    (best-effort) and aborts the whole suite with a non-zero exit code; no other
    movement runs.
    """
    st = _ensure_safe(proto, "before homing")
    if timeout is None:
        timeout = _home_timeout(proto, st)

    try:
        proto.slew_to(0.0, 0.0)
        wait_until(lambda: proto.state(),
                   lambda st: st["at_home"] and st["state"] == "ready",
                   timeout, "slew to reach the origin")
        wait_not_moving(proto, timeout=timeout)
    except Exception as exc:
        _safe_stop(proto)
        pytest.exit(f"home failed or did not confirm rest ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)

    st = _ensure_safe(proto, "after home")
    if not st["at_home"]:
        pytest.exit("slew did not reach the exact origin "
                    f"(ra_deg={st['ra_deg']}, dec_deg={st['dec_deg']}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    return st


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
        st = proto.state()
        if st["state"] == "parked":
            proto.unpark()   # UNPARK is admitted only from PARKED (D28/E495)
        proto.stop()
    except Exception as exc:
        pytest.exit(f"module preparation failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    home_to_origin(proto)


@pytest.fixture(autouse=True)
def _settle(proto, expected_profile, _abort_on_unsafe_state):
    """Reset to a known READY state (no motion, no manual rates) around each test.

    Depends on ``_abort_on_unsafe_state`` so the safety gate runs before this
    reset (setup) and after it (teardown), without relying on implicit order.
    The teardown sends only ``stop``: it never issues a setpoint, so an unsafe
    condition observed by the later safety gate never triggers new movement.
    """
    try:
        proto.stop()
    except Exception as exc:
        pytest.exit(f"settle setup failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)
    yield
    try:
        proto.stop()
    except Exception as exc:
        pytest.exit(f"settle teardown failed ({exc}) — aborting",
                    returncode=_ABORT_RETURNCODE)


@pytest.fixture(autouse=True)
def _abort_on_unsafe_state(proto):
    """Safety gate around every test: never move while unsafe, never continue
    after losing the reference.

    setup — refuse to run if the mount is already in ERROR or position_uncertain.
    teardown — stop only if still moving and confirm rest, then abort if ERROR or
    position_uncertain.  A failed STOP, an unconfirmed rest, or an unreadable
    STATE also aborts (never silently).
    """
    _ensure_safe(proto, "before a test")

    yield

    try:
        st = proto.state()
    except Exception as exc:
        pytest.exit(f"cannot read STATE after a test ({exc}); link down — aborting",
                    returncode=_ABORT_RETURNCODE)
    if st["state"] == "slewing":
        try:
            proto.stop()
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
