#!/usr/bin/env python3
"""Read-only diagnostic for the NRM-HA geometric failures (E113).

Strictly read-only: it only issues CAPABILITIES, STATE and CONFIG requests. It
does NOT set site/time and does NOT issue any motion. It computes the German
pier-side candidates for the four failing cases using a locally computed LST
(from the fixed test instants), and checks each candidate against the EFFECTIVE
operational limits reported by STATE — independently of the firmware solver.

The decisive output is the LIMITS section: a mismatch between the effective
limits (STATE) and the profile defaults (CAPABILITIES) is the hypothesis to
confirm.

Usage:
    python3 diagnose_geom.py
"""
import datetime
import json
import math
import os
import sys

from client import ProtoClient, detect_serial_port
from oracle import wrap_ha

NRM_RA_REFERENCE_OFFSET_DEG = 90.0   # NRM-HA / Monturita (German)

# Failing cases (site, target) exactly as the tests issue them.
CASES = [
    ("goto_across_sites[-32.89--68.83]", -32.89, -68.83, 6.0, -30.0),
    ("goto_across_sites[-23.55--46.63]", -23.55, -46.63, 6.0, -30.0),
    ("goto_across_sites[40.71--74.01]", 40.71, -74.01, 6.0, -30.0),
    ("flip west  (lst-1h)", -32.89, -68.83, None, -60.0),
    ("flip east  (lst+1h)", -32.89, -68.83, None, -60.0),
]
UTC = "2026-09-28T02:00:00Z"


def normalize_deg(d):
    d = d % 360.0
    if d >= 180.0:
        d -= 360.0
    if d < -180.0:
        d += 360.0
    return d


def gmst_hours(unix_seconds):
    jd = unix_seconds / 86400.0 + 2440587.5
    t = (jd - 2451545.0) / 36525.0
    g = 280.46061837 + 360.98564736629 * (jd - 2451545.0) \
        + 0.000387933 * t * t - (t * t * t) / 38710000.0
    g = g % 360.0
    if g < 0.0:
        g += 360.0
    return g / 15.0


def lst_hours(lon_deg, unix_seconds):
    h = gmst_hours(unix_seconds) + lon_deg / 15.0
    h = h % 24.0
    if h < 0.0:
        h += 24.0
    return h


def unix_for_utc(iso):
    dt = datetime.datetime.strptime(iso, "%Y-%m-%dT%H:%M:%SZ")
    return dt.replace(tzinfo=datetime.timezone.utc).timestamp()


def german_candidates(ra_hours, dec_deg, lst_h, offset_deg):
    """Two German pier-side candidates (mirror of geometry_german.c)."""
    dec_base = dec_deg + 90.0
    ha_deg = wrap_ha(lst_h - ra_hours) * 15.0
    return (
        (normalize_deg(ha_deg - offset_deg), dec_base, "east"),
        (normalize_deg(ha_deg + offset_deg), -dec_base, "west"),
    )


def reject_reason(ra, dec, lim):
    parts = []
    if ra < lim["ra_min"]:
        parts.append(f"ra {ra:+.2f} < ra_min {lim['ra_min']}")
    elif ra > lim["ra_max"]:
        parts.append(f"ra {ra:+.2f} > ra_max {lim['ra_max']}")
    if dec < lim["dec_min"]:
        parts.append(f"dec {dec:+.2f} < dec_min {lim['dec_min']}")
    elif dec > lim["dec_max"]:
        parts.append(f"dec {dec:+.2f} > dec_max {lim['dec_max']}")
    return "; ".join(parts) if parts else "within limits"


def within(ra, dec, lim):
    return (lim["ra_min"] <= ra <= lim["ra_max"]
            and lim["dec_min"] <= dec <= lim["dec_max"])


def main():
    port = os.environ.get("NRM_SERIAL") or detect_serial_port()
    if not port:
        sys.exit("no CDC-ACM port found — connect the board")
    proto = ProtoClient(port)

    caps = proto.capabilities()
    st = proto.state()
    cfg = proto.config_get()

    print("== CAPABILITIES (raw) ==")
    print(json.dumps(caps, indent=2, sort_keys=True))
    print("\n== STATE (raw) ==")
    print(json.dumps(st, indent=2, sort_keys=True))
    print("\n== CONFIG (raw) ==")
    print(json.dumps(cfg, indent=2, sort_keys=True))

    eff = st["limits"]
    dflt = caps["default_limits_deg"]
    print("\n== LIMITS: effective (STATE) vs default (CAPABILITIES) ==")
    mismatch = False
    for k in ("ra_min", "ra_max", "dec_min", "dec_max"):
        e, d = eff[k], dflt[k]
        ok = abs(e - d) < 1e-3
        mismatch = mismatch or not ok
        print(f"  {k:8}: effective={e:+.4f}  default={d:+.4f}  {'OK' if ok else '*** MISMATCH ***'}")

    print(f"\n  => limits {'MATCH defaults' if not mismatch else 'DIFFER from defaults (stale/persisted?)'}")

    geometry = caps.get("geometry")
    print(f"\n== HYPOTHETICAL CANDIDATES (geometry={geometry}, offset={NRM_RA_REFERENCE_OFFSET_DEG}°) ==")
    if geometry != "german":
        print("  WARNING: connected geometry is not German; German candidates below are for reference only.")

    unix = unix_for_utc(UTC)
    for label, lat, lon, ra, dec in CASES:
        lst = lst_hours(lon, unix)
        ra_h = ra if ra is not None else ((lst - 1.0) % 24.0 if "west" in label
                                          else (lst + 1.0) % 24.0)
        east, west = german_candidates(ra_h, dec, lst, NRM_RA_REFERENCE_OFFSET_DEG)
        print(f"\n  [{label}]  lst={lst:.4f}h  ra={ra_h:.4f}h  dec={dec}°")
        for cra, cdec, side in (east, west):
            ok = within(cra, cdec, eff)
            print(f"    {side:<5} ra={cra:+9.2f} dec={cdec:+9.2f} -> "
                  f"{'REACHABLE' if ok else 'REJECTED: ' + reject_reason(cra, cdec, eff)}")

    print("\nDone (read-only; no site/time changed, no motion issued).")


if __name__ == "__main__":
    main()
