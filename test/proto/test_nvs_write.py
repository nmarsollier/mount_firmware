"""NVS/FLASH write vs tracking — physical validation for the cache-safe GPTimer ISR.

While sidereal tracking runs, the test changes the persisted site (each CONFIG
save issues nvs_commit → FLASH write) and verifies the tracking survives: the
state stays "tracking", the executed RA counter advances by the sidereal rate
and no ERROR is latched.

Excluded from the default suite (it issues repeated FLASH writes); run
explicitly:

    python3 -m pytest --nvs-write -m nvs_write
"""
import time

import pytest

from conftest import axis_position, deg_per_step, setup_site_time, wait_tracking

SIDEREAL_DPS = 0.004178074  # sidereal tracking rate (deg/s)


@pytest.mark.nvs_write
def test_tracking_survives_nvs_write(proto, caps):
    setup_site_time(proto)
    cfg = proto.config_get()["config"]
    orig_lat, orig_lon, orig_elev = cfg["lat"], cfg["lon"], cfg["elevation"]

    proto.control(tracking="sidereal")
    wait_tracking(proto, "sidereal")

    start_steps = axis_position(proto)["ra_steps"]
    t0 = time.monotonic()

    # Alternate the latitude so every save persists a real change (a no-op write
    # may be short-circuited and never touch FLASH).  Bounded: 6 writes.
    for i in range(6):
        lat = orig_lat + 0.5 * (i % 2 + 1)   # +0.5° and +1.0°, both real changes
        proto.config_set(lat=lat, lon=orig_lon, elevation=orig_elev)
        time.sleep(0.5)

        st = proto.state()
        assert st["state"] == "tracking", \
            f"tracking lost during config save (state={st['state']})"
        assert st["tracking"] == "sidereal"

    end_steps = axis_position(proto)["ra_steps"]
    elapsed = time.monotonic() - t0

    # Expected RA displacement from the sidereal rate and the canonical
    # resolution.  Tolerance covers ±1 step of counter quantization plus ~0.25 s
    # of tracking-rate jitter (tracking start/stop transition and time.monotonic
    # precision).
    expected = SIDEREAL_DPS * elapsed / deg_per_step(caps)
    delta = end_steps - start_steps
    tol = 1.0 + SIDEREAL_DPS * 0.25 / deg_per_step(caps)
    assert abs(delta - expected) <= tol, \
        f"RA moved {delta} steps, expected ~{expected:.2f} (elapsed {elapsed:.2f}s)"

    # No ERROR was latched.
    assert proto.state()["state"] == "tracking"

    # Restore the original site and stop tracking.
    proto.config_set(lat=orig_lat, lon=orig_lon, elevation=orig_elev)
    proto.control(tracking="none")
