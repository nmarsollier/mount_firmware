#!/usr/bin/env python3
"""Smoke-test the mount serial protocol (CSV, MOUNT v3) over USB CDC-ACM.

Usage:
    pip install pyserial
    python3 smoke.py /dev/cu.usbmodemXXXX

Exercises: handshake, CAPS, STATE, CONFIG_GET, TRACKING_START/STOP, MOVE_AXIS +
MOVE_AXIS_RENEW, PULSE_GUIDE (during tracking), STOP, PARK/UNPARK and SLEW_TO.  Read-only
against the mount's limits and HOME: it never redefines HOME or changes limits.
"""

import sys
import time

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

    caps = c.caps()
    check("capabilities name", isinstance(caps["name"], str) and caps["name"])
    check("capabilities geometry", caps["geometry"] in ("german", "fork"))
    check("capabilities continuous ceiling", caps["max_continuous_dps"] > 0)

    state = c.state()
    check("state boot_id", state["boot_id"] == caps["boot_id"])
    check("state has mechanical position", isinstance(state["ra_deg"], float))
    check("state has power", "power" in state)
    check("state has at_home", isinstance(state["at_home"], bool))

    check("config_get has limits", "limits" in c.config_get())

    c.tracking_start(0.004, 0.0, 1.0)
    check("tracking active", c.state()["state"] == "tracking")
    check("tracking maintained", c.state()["tracking_maintained"] is True)
    c.pulse_guide("ra", 0.5, 200)
    time.sleep(0.3)
    c.tracking_stop()
    check("tracking stopped", c.state()["state"] == "ready")

    auth = c.move_axis("ra", 0.5)
    check("move_axis authorized", auth > 0)
    time.sleep(0.1)
    c.move_axis_renew(auth, 0)
    c.move_axis("ra", 0.0)
    c.stop()

    c.slew_to(2.0, 0.0)
    time.sleep(2.0)
    c.stop()

    c.park()
    check("parked", c.state()["state"] == "parked")
    c.unpark()
    check("unparked", c.state()["state"] != "parked")

    print("\nAll smoke checks passed.")


if __name__ == "__main__":
    main()
