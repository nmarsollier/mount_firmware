"""CFG — Site, time and coordinates (CONFIG family)."""
import time


def test_set_site(proto):
    """Set the observing site via CONFIG and read it back."""
    proto.config_set(lat=-32.89, lon=-68.83, elevation=750)
    cfg = proto.config_get()["config"]
    assert abs(cfg["lat"] - (-32.89)) < 0.01
    assert abs(cfg["lon"] - (-68.83)) < 0.01
    assert cfg["elevation"] == 750


def test_set_utc_date(proto):
    """Set UTC via CONFIG; STATE.time_valid becomes true."""
    proto.config_set(utc="2026-09-28T02:00:00Z")
    assert proto.state()["time_valid"] is True


def test_set_utc_invalid_rejected(proto):
    """An invalid UTC string is rejected (ok=false), not applied."""
    import pytest

    from client import DeviceError

    for bad in ("2026-02-30T00:00:00Z", "not-a-date", ""):
        with pytest.raises(DeviceError):
            proto.config_set(utc=bad)


def test_config_echoes_utc(proto):
    """CONFIG's response returns the current system clock as ISO 8601 UTC."""
    from datetime import datetime, timedelta, timezone

    set_at = datetime(2026, 9, 28, 2, 0, 0, tzinfo=timezone.utc)
    proto.config_set(utc="2026-09-28T02:00:00Z")

    utc = proto.config_get()["utc"]
    got = datetime.fromisoformat(utc)  # 3.11+ parses the trailing "Z"
    assert got >= set_at
    assert got - set_at < timedelta(seconds=10)


def test_sidereal_time_coherent(proto):
    """LST is numeric in [0,24) and advances with time (24h wrap)."""
    proto.config_set(utc="2026-09-28T02:00:00Z")
    lst1 = proto.state()["lst"]
    time.sleep(1.1)
    lst2 = proto.state()["lst"]
    assert 0 <= lst1 < 24
    assert (lst2 - lst1) % 24 > 0, f"LST did not advance: {lst1} -> {lst2}"


def test_change_site_during_motion(proto):
    """An invalid site change during motion is rejected without partial effect."""
    from conftest import setup_site_time
    from client import DeviceError
    import pytest

    setup_site_time(proto)
    proto.action("goto", ra=6.0, dec=-60.0, speed=4)

    # while slewing, an invalid latitude is rejected and the site is unchanged
    with pytest.raises(DeviceError):
        proto.config_set(lat=120.0)
    cfg = proto.config_get()["config"]
    assert abs(cfg["lat"] - (-32.89)) < 0.01

    proto.action("stop")


def test_config_guide_rate_rejection_is_atomic(proto):
    """A rejected guide rate (incompatible with the active tracking resolution)
    changes neither the site, nor either guide rate, nor the config revision."""
    from conftest import setup_site_time, wait_tracking
    from client import DeviceError
    import pytest

    setup_site_time(proto)
    proto.control(tracking="sidereal")
    wait_tracking(proto, "sidereal")

    before = proto.config_get()
    rev_before = before["config_rev"]
    cfg_before = before["config"]

    # A max guide rate.  It is rejected when the tracking resolution cannot
    # carry it (high-reduction mounts); on a low-reduction mount it is accepted,
    # and this test has nothing to assert there.
    try:
        proto.config_set(lat=-23.55, guide_rate_ra=1.0, guide_rate_dec=1.0)
    except DeviceError:
        after = proto.config_get()
        assert after["config_rev"] == rev_before
        assert abs(after["config"]["lat"] - cfg_before["lat"]) < 0.01
        assert abs(after["config"]["lon"] - cfg_before["lon"]) < 0.01
        assert abs(after["config"]["guide_rate_ra"] - cfg_before["guide_rate_ra"]) < 1e-6
        assert abs(after["config"]["guide_rate_dec"] - cfg_before["guide_rate_dec"]) < 1e-6
    else:
        # Low-reduction mount: the rates fit; restore the previous values.
        proto.config_set(
            lat=cfg_before["lat"], lon=cfg_before["lon"],
            guide_rate_ra=cfg_before["guide_rate_ra"],
            guide_rate_dec=cfg_before["guide_rate_dec"])

    proto.control(tracking="none")
