#!/usr/bin/env python3
"""Smoke-test the mount serial protocol (CSV) over USB CDC-ACM.

Usage:
    pip install pyserial
    python3 smoke.py /dev/cu.usbmodemXXXX

Exercises: handshake, CAPABILITIES, STATE, CONFIG (read + write), CONTROL,
ACTION (stop/guide/sync).
"""

import sys

from client import ProtoClient, detect_serial_port, DeviceError


def check(label, cond):
    print(("PASS" if cond else "FAIL"), "-", label)
    if not cond:
        raise SystemExit(1)


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else detect_serial_port()
    if not port:
        print("No mount serial port found. Connect and flash, or pass the port.")
        sys.exit(1)
    c = ProtoClient(port)

    caps = c.capabilities()
    check("capabilities axes", caps["axes"] == ["ra", "dec"])
    check("capabilities sync unsupported", caps["caps"]["sync"] is False)
    boot_id = caps["boot_id"]

    state = c.state()
    check("state boot_id", state["boot_id"] == boot_id)
    check("state has steps", isinstance(state["ra_steps"], int))
    check("state has power", "power" in state)

    check("config has site", "lat" in c.config_get()["config"])

    c.config_set(lat=-32.89, lon=-68.83, elevation=750, utc="2026-10-08T12:00:00Z")
    cfg = c.config_get()
    check("config persisted", abs(cfg["config"]["lat"] + 32.89) < 0.01)
    check("time valid after utc", c.state()["time_valid"] is True)

    c.control(tracking="sidereal")
    check("tracking active", c.state()["tracking"] == "sidereal")

    c.control(manual_ra_dps=0.5)
    c.action("stop")
    c.action("guide", direction="east", duration_ms=200)

    try:
        c.action("sync", ra=1.0, dec=-33.0)
        check("sync rejected", False)
    except DeviceError:
        check("sync rejected", True)

    print("\nAll smoke checks passed.")


if __name__ == "__main__":
    main()
