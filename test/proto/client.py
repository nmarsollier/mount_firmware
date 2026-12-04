"""Serial protocol client (CSV, PROTO01).

Three kinds of failure are separated:
  - TransportError: could not talk to the device (serial/timeout).
  - DeviceError: the device answered with a nonzero result code.
  - AssertionError: the case assertion failed.

Messages are single LF-terminated CSV lines; the client performs the mandatory
handshake on connect and translates the numeric wire enumerations back to the
readable names the tests assert on (the wire contract itself is covered by the
host protocol unit tests).  ``axes`` and ``tracking_modes`` are fixed for a
two-axis equatorial mount and are provided as constants (removed from the wire).
"""
from decimal import Decimal

import serial
import serial.tools.list_ports


class TransportError(RuntimeError):
    pass


class DeviceError(RuntimeError):
    def __init__(self, message, raw="", code=None):
        super().__init__(f"proto rejected: {message}")
        self.message = message
        self.raw = raw
        self.code = code


# USB identity of the mount's CDC-ACM device (ESP32-S3 native USB, shared by all
# profiles — see sdkconfig.defaults).
NRM_VID = 0x303A
NRM_PID = 0x4001

# Wire protocol version.
PROTO_VERSION = 2

# Maximum numeric field length (§10.2), shared with the C parser.
PROTO_CSV_MAX_NUM = 24

# Recognized mount device ids (the three firmware profiles).
KNOWN_DEVICE_IDS = {"nrm-ha", "bft", "monturita"}

# Command ids (§5).
CMD_HANDSHAKE = 0
CMD_CAPABILITIES = 1
CMD_STATE = 2
CMD_CONFIG_GET = 3
CMD_CONFIG_SITE = 4
CMD_CONFIG_GUIDE = 5
CMD_CONFIG_UTC = 6
CMD_TRACKING = 7
CMD_MOVE_AXIS = 8
CMD_MOVE_AXIS_BOTH = 9
CMD_STOP = 10
CMD_GOTO = 11
CMD_GUIDE = 12
CMD_HOME = 13
CMD_PARK = 14
CMD_UNPARK = 15
CMD_SYNC = 16
CMD_RESET = 17
CMD_MOVE = 18
CMD_LIMITS = 19
CMD_QUERY_SIDE = 20

# Result-code names (§8), used for readable DeviceError messages.
RESULT_NAMES = {
    0: "ok", 1: "invalid_request", 2: "handshake_required", 3: "incompatible_protocol",
    10: "time_not_synced", 11: "target_unreachable", 12: "meridian_flip_unsupported",
    13: "error_state", 14: "not_ready", 15: "guide_rate_zero", 16: "duration_out_of_range",
    17: "degrees_zero", 18: "out_of_range", 19: "parked", 20: "busy",
    21: "invalid_axis", 22: "sync_unsupported", 23: "guide_rate_too_high",
}

# Named result-code constants (mirror RESULT_NAMES) so a test asserts the stable
# numeric code rather than a human-readable message.
RESULT_BUSY = 20

# Wire enum → readable name (and the reverse for request fields).
STATE_NAMES = {0: "ready", 1: "slewing", 2: "tracking", 3: "parked", 4: "error"}
TRACKING_NAMES = {0: "none", 1: "sidereal", 2: "lunar", 3: "solar"}
TRACKING_CODES = {v: k for k, v in TRACKING_NAMES.items()}
GEOMETRY_NAMES = {0: "german", 1: "fork"}
PIER_NAMES = {0: "east", 1: "west", 2: "unknown"}

AXIS_CODES = {"ra": 0, "dec": 1}
DIRECTION_CODES = {"north": 0, "south": 1, "east": 2, "west": 3}
SIDE_CODES = {"auto": 0, "east": 1, "west": 2}
SCOPE_CODES = {"all": 0, "manual": 1}
LIMIT_PARAM_CODES = {"set_home": 0, "set_ra_left": 1, "set_ra_right": 2,
                     "set_dec_left": 3, "set_dec_right": 4, "clear_limits": 5}

# Success-field count per command (the response is cmd,id,result + this many).
RESPONSE_FIELDS = {
    CMD_HANDSHAKE: 5, CMD_CAPABILITIES: 27, CMD_STATE: 27,
    CMD_CONFIG_GET: 7, CMD_CONFIG_SITE: 1, CMD_CONFIG_GUIDE: 1, CMD_CONFIG_UTC: 1,
    CMD_TRACKING: 0, CMD_MOVE_AXIS: 0, CMD_MOVE_AXIS_BOTH: 0,
    CMD_STOP: 0, CMD_GOTO: 0, CMD_GUIDE: 0, CMD_HOME: 0, CMD_PARK: 0,
    CMD_UNPARK: 0, CMD_SYNC: 0, CMD_RESET: 0, CMD_MOVE: 0, CMD_LIMITS: 0,
    CMD_QUERY_SIDE: 1,
}

# Fixed identity constants (a two-axis equatorial mount; removed from the wire).
AXES = ["ra", "dec"]
TRACKING_MODES = ["none", "sidereal", "lunar", "solar"]


def detect_serial_port():
    """Return the mount's CDC-ACM port, or None when it is not found."""
    ports = list(serial.tools.list_ports.comports())
    for p in ports:
        if getattr(p, "vid", None) == NRM_VID and getattr(p, "pid", None) == NRM_PID:
            return p.device
    for p in ports:
        dev = p.device or ""
        if "usbmodem" in dev or "ttyACM" in dev:
            return p.device
    return None


def detect_flash_port():
    """Return the port used for flashing, or None (the UART0 CH343 bridge)."""
    ports = list(serial.tools.list_ports.comports())
    for p in ports:
        if getattr(p, "vid", None) == 0x1A86:
            return p.device
    for p in ports:
        dev = p.device or ""
        if getattr(p, "vid", None) == 0x303A and "usbserial" in dev:
            return dev
    for p in ports:
        dev = p.device or ""
        if "usbserial" in dev or "ttyUSB" in dev:
            return dev
    return None


class ProtoClient:
    """Client of the mount CSV protocol over the CDC-ACM serial port."""

    def __init__(self, port, timeout=2.0, baudrate=115200):
        self.port = port
        try:
            self.ser = serial.Serial(port, timeout=timeout)
        except Exception as e:
            raise TransportError(f"open {port}: {type(e).__name__}: {e}")
        self._id = 0
        self._boot_id = 0
        self._device_type = ""
        self._device_id = ""
        self._firmware_version = ""
        self._proto = PROTO_VERSION
        self._handshake()

    # ── framing ──────────────────────────────────────────────────
    def _send_line(self, line):
        self.ser.write((line + "\n").encode("utf-8"))
        self.ser.flush()

    def _read_line(self):
        line = self.ser.readline()
        if not line.endswith(b"\n"):
            raise TransportError("no response (serial timeout)")
        return line.decode("utf-8").rstrip("\r\n")

    def _next_id(self):
        self._id += 1
        return self._id

    @staticmethod
    def _fmt(v):
        if isinstance(v, bool):
            return "1" if v else "0"
        if isinstance(v, int):
            s = str(v)
        elif isinstance(v, float):
            s = repr(v)  # shortest round-trip
            if "e" in s or "E" in s:
                # Expand exponent notation losslessly (the wire forbids exponents).
                s = format(Decimal(s), "f")
        else:
            s = str(v)
        if len(s) > PROTO_CSV_MAX_NUM:
            raise ValueError(f"numeric field exceeds {PROTO_CSV_MAX_NUM} bytes: {s!r}")
        return s

    def _request(self, cmd, *fields):
        rid = self._next_id()
        parts = [str(cmd), str(rid)] + [self._fmt(f) for f in fields]
        self._send_line(",".join(parts))
        resp = self._read_line()
        r = resp.split(",")
        if len(r) < 3:
            raise TransportError(f"malformed response: {resp!r}")
        try:
            rcmd = int(r[0])
            rid_echo = int(r[1])
            result = int(r[2])
        except ValueError:
            raise TransportError(f"malformed response: {resp!r}")
        if rcmd != cmd or rid_echo != rid:
            raise TransportError(f"correlation mismatch: sent {cmd},{rid}, got {r[0]},{r[1]}")
        if result != 0:
            # An error response carries no success fields, except the handshake's
            # incompatible case which still reports the firmware protocol.
            expected_len = 4 if (cmd == CMD_HANDSHAKE and result == 3) else 3
            if len(r) != expected_len:
                raise TransportError(f"error response arity {len(r)} != {expected_len}: {resp!r}")
            raise DeviceError(RESULT_NAMES.get(result, str(result)), resp, result)
        expected = RESPONSE_FIELDS.get(cmd)
        if expected is None:
            raise TransportError(f"no arity registered for command {cmd}")
        if len(r) != 3 + expected:
            raise TransportError(f"response arity {len(r)} != {3 + expected}: {resp!r}")
        return r[3:]

    def _handshake(self):
        rid = self._next_id()
        self._send_line(f"{CMD_HANDSHAKE},{rid},{PROTO_VERSION}")
        resp = self._read_line()
        r = resp.split(",")
        if len(r) != 8:
            raise TransportError(f"handshake arity {len(r)} != 8: {resp!r}")
        if int(r[0]) != CMD_HANDSHAKE or int(r[1]) != rid or int(r[2]) != 0:
            raise TransportError(f"handshake rejected: {resp!r}")
        if int(r[3]) != PROTO_VERSION:
            raise TransportError(f"incompatible protocol {r[3]!r}: {resp!r}")
        if int(r[4]) != 0:
            raise TransportError(f"unexpected device_type {r[4]!r}: {resp!r}")
        device_id = r[5]
        if device_id not in KNOWN_DEVICE_IDS:
            raise TransportError(f"unrecognized device_id {device_id!r}: {resp!r}")
        boot_id = int(r[7])
        if boot_id < 0 or boot_id > 0xFFFFFFFF:
            raise TransportError(f"boot_id out of range {r[7]!r}: {resp!r}")
        self._proto = int(r[3])
        self._device_type = "mount"
        self._device_id = device_id
        self._firmware_version = r[6]
        self._boot_id = boot_id

    # ── message families ─────────────────────────────────────────
    def capabilities(self):
        f = self._request(CMD_CAPABILITIES)
        flags = int(f[26])
        return {
            "proto": self._proto,
            "device_type": self._device_type,
            "device_id": self._device_id,
            "name": f[0],
            "firmware_version": self._firmware_version,
            "boot_id": self._boot_id,
            "axes": AXES,
            "geometry": GEOMETRY_NAMES[int(f[1])],
            "gear_ratio": float(f[2]),
            "full_step_deg": float(f[3]),
            "canonical_microsteps": int(f[4]),
            "slew_speeds_dps": [float(x) for x in f[5:9]],
            "move_axis_speeds_dps": [float(x) for x in f[9:14]],
            "move_axis_max_dps": float(f[14]),
            "slew": {
                "accel_dps2": float(f[15]),
                "decel_dps2": float(f[16]),
                "gentle_distance_deg": float(f[17]),
            },
            "mechanical_limits_deg": {
                "ra_min": float(f[18]), "ra_max": float(f[19]),
                "dec_min": float(f[20]), "dec_max": float(f[21]),
            },
            "default_limits_deg": {
                "ra_min": float(f[22]), "ra_max": float(f[23]),
                "dec_min": float(f[24]), "dec_max": float(f[25]),
            },
            "tracking_modes": TRACKING_MODES,
            "caps": {
                "guide": bool(flags & (1 << 0)),
                "home": bool(flags & (1 << 1)),
                "park": bool(flags & (1 << 2)),
                "unpark": bool(flags & (1 << 3)),
                "move_axis": bool(flags & (1 << 4)),
                "slew": bool(flags & (1 << 5)),
                "tracking": bool(flags & (1 << 6)),
                "sync": bool(flags & (1 << 7)),
                "meridian_flip": bool(flags & (1 << 8)),
            },
        }

    def state(self):
        f = self._request(CMD_STATE)
        return {
            "state": STATE_NAMES[int(f[0])],
            "tracking": TRACKING_NAMES[int(f[1])],
            "boot_id": int(f[2]),
            "ra_steps": int(f[3]),
            "dec_steps": int(f[4]),
            "ra_axis_deg": float(f[5]),
            "dec_axis_deg": float(f[6]),
            "ra": float(f[7]),
            "dec": float(f[8]),
            "lst": float(f[9]),
            "pier_side": PIER_NAMES[int(f[10])],
            "ra_speed_dps": float(f[11]),
            "dec_speed_dps": float(f[12]),
            "microsteps": int(f[13]),
            "guiding": bool(int(f[14])),
            "guide_truncated": bool(int(f[15])),
            "at_home": bool(int(f[16])),
            "at_park": bool(int(f[17])),
            "position_uncertain": bool(int(f[18])),
            "power": bool(int(f[19])),
            "time_valid": bool(int(f[20])),
            "limits": {
                "ra_min": float(f[21]), "ra_max": float(f[22]),
                "dec_min": float(f[23]), "dec_max": float(f[24]),
            },
            "config_rev": int(f[25]),
            "uptime_ms": int(f[26]),
        }

    def config_get(self):
        f = self._request(CMD_CONFIG_GET)
        return {
            "config_rev": int(f[0]),
            "utc": f[6],
            "config": {
                "lat": float(f[1]),
                "lon": float(f[2]),
                "elevation": int(f[3]),
                "guide_rate_ra": float(f[4]),
                "guide_rate_dec": float(f[5]),
            },
        }

    def config_set(self, **fields):
        """Write site / guide rates / UTC (each group is one atomic command)."""
        site = {k: fields[k] for k in ("lat", "lon", "elevation") if k in fields}
        guide = {k: fields[k] for k in ("guide_rate_ra", "guide_rate_dec") if k in fields}

        if site:
            cur = self.config_get()["config"]
            self._request(CMD_CONFIG_SITE,
                          site.get("lat", cur["lat"]),
                          site.get("lon", cur["lon"]),
                          site.get("elevation", cur["elevation"]))
        if guide:
            cur = self.config_get()["config"]
            self._request(CMD_CONFIG_GUIDE,
                          guide.get("guide_rate_ra", cur["guide_rate_ra"]),
                          guide.get("guide_rate_dec", cur["guide_rate_dec"]))
        if "utc" in fields:
            self._request(CMD_CONFIG_UTC, fields["utc"])

        return self.config_get()

    def control(self, **fields):
        """Continuous-motion setters: tracking and/or manual axis rates."""
        if "tracking" in fields:
            self._request(CMD_TRACKING,
                          TRACKING_CODES.get(fields["tracking"], 99))
        has_ra = "manual_ra_dps" in fields
        has_dec = "manual_dec_dps" in fields
        if has_ra and has_dec:
            self._request(CMD_MOVE_AXIS_BOTH, fields["manual_ra_dps"], fields["manual_dec_dps"])
        elif has_ra:
            self._request(CMD_MOVE_AXIS, 0, fields["manual_ra_dps"])
        elif has_dec:
            self._request(CMD_MOVE_AXIS, 1, fields["manual_dec_dps"])

    def action(self, name, **params):
        """Issue an action command (stop/goto/guide/home/park/unpark/sync/reset/move/limits)."""
        if name == "stop":
            self._request(CMD_STOP, SCOPE_CODES.get(params.get("scope", "all"), 0))
        elif name == "goto":
            self._request(CMD_GOTO, params["ra"], params["dec"],
                          params.get("speed", 4),
                          SIDE_CODES.get(params.get("side", "auto"), 3))
        elif name == "guide":
            self._request(CMD_GUIDE,
                          DIRECTION_CODES.get(params.get("direction"), 99),
                          params["duration_ms"])
        elif name == "home":
            self._request(CMD_HOME)
        elif name == "park":
            self._request(CMD_PARK)
        elif name == "unpark":
            self._request(CMD_UNPARK)
        elif name == "sync":
            self._request(CMD_SYNC, params["ra"], params["dec"])
        elif name == "reset":
            self._request(CMD_RESET)
        elif name == "move":
            self._request(CMD_MOVE, AXIS_CODES.get(params["axis"], 2),
                          params["degrees"], params.get("speed", 4))
        elif name == "limits":
            self._request(CMD_LIMITS, LIMIT_PARAM_CODES[params["param"]])
        else:
            raise DeviceError(f"unknown action {name}")

    def query_side(self, ra, dec):
        """Predict the destination pier side (QUERY_SIDE), read-only."""
        f = self._request(CMD_QUERY_SIDE, ra, dec)
        return PIER_NAMES[int(f[0])]

    def raw_line(self, line):
        """Send a raw CSV line and return {"cmd","id","result","arity"} from a
        valid response.  Raises TransportError on a missing or malformed
        response — never fabricates a rejection.  The caller asserts the exact
        command, id, result code and field count."""
        self._send_line(line.rstrip("\n"))
        resp = self._read_line()
        r = resp.split(",")
        if len(r) < 3:
            raise TransportError(f"malformed response: {resp!r}")
        try:
            cmd = int(r[0])
            rid = int(r[1])
            result = int(r[2])
        except ValueError:
            raise TransportError(f"malformed response: {resp!r}")
        return {"cmd": cmd, "id": rid, "result": result, "arity": len(r), "raw": resp}
