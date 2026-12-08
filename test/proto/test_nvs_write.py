"""NVS/FLASH write validation — repeated persistent writes stay safe (MOUNT v3).

The historical test wrote the persisted site during active sidereal tracking to validate that
the GPTimer ISR survives a FLASH write without losing steps.  In MOUNT v3 the persisted site
was removed (site/time moved to the gateway, D08/D34) and the only persisted configuration
write — CONFIG_LIMITS — is admitted only at REST (C.6), so no wire-reachable command issues a
FLASH write concurrent with an active step stream.  The cache-safe-ISR-during-FLASH property is
therefore a hardware/bench concern, not a wire-reachable scenario; the ``--nvs-write`` opt-in
mechanism is preserved.

This test still exercises the remaining wire-reachable contract: repeated CONFIG_LIMITS writes
(real NVS commits, each a genuine change so the write is never short-circuited) advance the
config revision atomically, restore correctly, and leave tracking able to start and advance
without error or lost reference.

Excluded from the default suite (it issues repeated FLASH writes and modifies limits); run
explicitly:

    python3 -m pytest --nvs-write --allow-limit-modification -m nvs_write
"""
import time

import pytest

from conftest import axis_position, wait_not_moving

TRACK_DPS = 0.5   # a measurable maintained-tracking base velocity (deg/s)


@pytest.mark.nvs_write
@pytest.mark.modify_limits
def test_nvs_write_and_tracking_survive(proto):
    """Repeated CONFIG_LIMITS NVS writes stay coherent and tracking works afterward."""
    before = proto.config_get()
    lim = before["limits"]

    # Bounded real writes: alternate a small dec_min change so every save persists.
    try:
        for i in range(6):
            new_dec_min = lim["dec_min"] + 0.5 * (i % 2 + 1)   # +0.5° / +1.0°, both real
            assert new_dec_min < lim["dec_max"], "DEC envelope too narrow to mutate"
            rev = proto.config_limits(lim["ra_min"], lim["ra_max"], new_dec_min, lim["dec_max"])
            assert rev == before["config_rev"] + i + 1
            assert proto.config_get()["config_rev"] == rev
    finally:
        proto.config_limits(lim["ra_min"], lim["ra_max"], lim["dec_min"], lim["dec_max"])

    assert proto.config_get()["limits"]["dec_min"] == lim["dec_min"]

    # Tracking must start and advance cleanly after the writes (no latched ERROR).
    proto.tracking_start(TRACK_DPS, 0.0, 1.0)
    start = axis_position(proto)["ra_deg"]
    t0 = time.monotonic()
    time.sleep(2.0)
    elapsed = time.monotonic() - t0
    end = axis_position(proto)["ra_deg"]
    proto.tracking_stop()
    wait_not_moving(proto)

    delta = end - start
    expected = TRACK_DPS * elapsed
    assert abs(delta - expected) <= abs(expected) * 0.10 + 0.01, \
        f"RA advanced {delta:.5f}°, expected ~{expected:.5f}° (elapsed {elapsed:.2f}s)"
    st = proto.state()
    assert st["state"] == "ready"
    assert st["position_uncertain"] is False
