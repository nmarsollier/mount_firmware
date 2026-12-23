"""Serial protocol client (CSV, MOUNT v6 — ASTRO01_AUDIT.md I.2–I.7).

Three kinds of failure are separated:
  - TransportError: could not talk to the device (serial/timeout/malformed).
  - DeviceError: the device answered with a nonzero result code.
  - AssertionError: the case assertion failed.

Messages are single LF-terminated CSV lines; the client performs the mandatory
handshake on connect and translates the numeric wire enumerations back to the
readable names the tests assert on.  MOUNT v6 exposes mechanical capabilities and
executed positions only (D31/D32), plus the MA10 Fine/High effective capabilities
(velocity, resolution, derived acceleration) and per-state Fine/High reporting:
no gear reduction, full-step angle, canonical steps, MRES or astronomical
coordinates on the wire.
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

# Wire protocol version (MOUNT v6, MA10 CP4).
PROTO_VERSION = 6

# Maximum numeric field length, shared with the C parser.
PROTO_CSV_MAX_NUM = 24

# Recognized mount device ids (the three firmware profiles, plus the test profile).
KNOWN_DEVICE_IDS = {"H300", "bft", "monturita", "test"}

# Command ids (MOUNT v6, ASTRO01_AUDIT.md I.2).  id 6 is the unified TRACKING; id 7 is retired.
CMD_HANDSHAKE = 0
CMD_CAPS = 1
CMD_STATE = 2
CMD_CONFIG_GET = 3
CMD_CONFIG_LIMITS = 4
CMD_SLEW_TO = 5
CMD_TRACKING = 6
CMD_TRACKING_STOP = 8
CMD_SLEW_AND_TRACK = 9
CMD_MOVE_AXIS = 10
CMD_MOVE_AXIS_RENEW = 11
CMD_PULSE_GUIDE = 12
CMD_STOP = 13
CMD_SET_HOME = 14
CMD_PARK = 15
CMD_UNPARK = 16
CMD_RESET = 17
CMD_SELECT_CONFIG = 18
CMD_STEP_CHECK = 19

# Result-code names (MOUNT v6, ASTRO01_AUDIT.md I.5), used for readable DeviceError messages.
RESULT_NAMES = {
    0: "ok", 1: "invalid_request", 2: "handshake_required", 3: "incompatible_protocol",
    4: "internal",
    10: "out_of_range", 11: "invalid_state", 12: "position_uncertain",
    13: "invalid_authorization",
}

# Named result-code constants so a test asserts the stable numeric code.
RESULT_INVALID_REQUEST = 1
RESULT_HANDSHAKE_REQUIRED = 2
RESULT_INCOMPATIBLE_PROTOCOL = 3
RESULT_INTERNAL = 4
RESULT_OUT_OF_RANGE = 10
RESULT_INVALID_STATE = 11
RESULT_POSITION_UNCERTAIN = 12
RESULT_INVALID_AUTHORIZATION = 13

# Wire enum → readable name (and the reverse for request fields).
STATE_NAMES = {0: "ready", 1: "slewing", 2: "tracking", 3: "parked", 4: "error"}
GEOMETRY_NAMES = {0: "german", 1: "fork"}
TERM_NAMES = {0: "none", 1: "completed", 2: "stopped", 3: "limit", 4: "fault"}
CONFIG_NAMES = {0: "fine", 1: "high", 2: "none"}   # selected_policy (0/1) and active_config (0/1/2)

AXIS_CODES = {"ra": 0, "dec": 1}

# Success-field count per command (the response is cmd,id,result + this many).
RESPONSE_FIELDS = {
    CMD_HANDSHAKE: 5, CMD_CAPS: 16, CMD_STATE: 24,
    CMD_CONFIG_GET: 5, CMD_CONFIG_LIMITS: 1,
    CMD_SLEW_TO: 0, CMD_TRACKING: 0,
    CMD_TRACKING_STOP: 0, CMD_SLEW_AND_TRACK: 0,
    CMD_MOVE_AXIS: 0, CMD_MOVE_AXIS_RENEW: 2, CMD_PULSE_GUIDE: 0,
    CMD_STOP: 0, CMD_SET_HOME: 0, CMD_PARK: 0, CMD_UNPARK: 0, CMD_RESET: 0,
    CMD_SELECT_CONFIG: 0,
    CMD_STEP_CHECK: 15,
}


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
    """Client of the MOUNT v6 CSV protocol over the CDC-ACM serial port."""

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

    @property
    def boot_id(self):
        """Boot identity from HANDSHAKE (STATE and HANDSHAKE carry it; CAPS does not)."""
        return self._boot_id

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
                s = format(Decimal(s), "f")
        else:
            s = str(v)
        if len(s) > PROTO_CSV_MAX_NUM:
            raise ValueError(f"numeric field exceeds {PROTO_CSV_MAX_NUM} bytes: {s!r}")
        return s

    def _request(self, cmd, *fields):
        _, f = self._request_id(cmd, *fields)
        return f

    def _request_id(self, cmd, *fields):
        """Issue a request and return (transaction_id, success_fields)."""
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
        return rid, r[3:]

    def _handshake(self):
        rid = self._next_id()
        self._send_line(f"{CMD_HANDSHAKE},{rid},{PROTO_VERSION}")
        resp = self._read_line()
        r = resp.split(",")
        # Incompatible protocol: 0,<id>,3,<proto> (4 fields).
        if len(r) == 4 and int(r[0]) == CMD_HANDSHAKE and int(r[2]) == 3:
            raise TransportError(
                f"incompatible protocol: firmware supports proto {r[3]!r}, "
                f"this client speaks proto {PROTO_VERSION}")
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

    # ── reads ─────────────────────────────────────────────────────
    def caps(self):
        f = self._request(CMD_CAPS)
        return {
            "proto": self._proto,
            "device_type": self._device_type,
            "device_id": self._device_id,
            "firmware_version": self._firmware_version,
            "boot_id": self._boot_id,
            "name": f[0],
            "geometry": GEOMETRY_NAMES[int(f[1])],
            "ra_reference_offset_deg": float(f[2]),
            "mechanical_limits_deg": {
                "ra_min": float(f[3]), "ra_max": float(f[4]),
                "dec_min": float(f[5]), "dec_max": float(f[6]),
            },
            "default_limits_deg": {
                "ra_min": float(f[7]), "ra_max": float(f[8]),
                "dec_min": float(f[9]), "dec_max": float(f[10]),
            },
            "fine_velocity_dps": float(f[11]),
            "high_velocity_dps": float(f[12]),
            "fine_resolution_arcsec": float(f[13]),
            "high_resolution_arcsec": float(f[14]),
            "accel_dps2": float(f[15]),
        }

    def state(self):
        f = self._request(CMD_STATE)
        return {
            "state": STATE_NAMES[int(f[0])],
            "ra_deg": float(f[1]),
            "dec_deg": float(f[2]),
            "tracking_maintained": bool(int(f[3])),
            "move_axis_ra_active": bool(int(f[4])),
            "move_axis_dec_active": bool(int(f[5])),
            "pulse_guide_ra_active": bool(int(f[6])),
            "pulse_guide_dec_active": bool(int(f[7])),
            "at_home": bool(int(f[8])),
            "position_uncertain": bool(int(f[9])),
            "power": bool(int(f[10])),
            "operation_id": int(f[11]),
            "positioning_completed": bool(int(f[12])),
            "termination_reason": TERM_NAMES[int(f[13])],
            "config_rev": int(f[14]),
            "boot_id": int(f[15]),
            "ra_velocity_dps": float(f[16]),
            "dec_velocity_dps": float(f[17]),
            "selected_policy": CONFIG_NAMES[int(f[18])],
            "active_config": CONFIG_NAMES[int(f[19])],
            "ra_limited_dps": float(f[20]),
            "dec_limited_dps": float(f[21]),
            "ra_exec_dps": float(f[22]),
            "dec_exec_dps": float(f[23]),
        }

    def step_check(self):
        f = self._request(CMD_STEP_CHECK)
        # available, then per axis: valid, elapsed_us, expected, emitted_valid,
        # detected_valid, emitted_total, detected_total.
        def axis(i):
            return {
                "valid": int(f[1 + i * 7]),
                "elapsed_us": int(f[2 + i * 7]),
                "expected": Decimal(f[3 + i * 7]),
                "emitted_valid": int(f[4 + i * 7]),
                "detected_valid": int(f[5 + i * 7]),
                "emitted_total": int(f[6 + i * 7]),
                "detected_total": int(f[7 + i * 7]),
            }
        return {
            "available": bool(int(f[0])),
            "ra": axis(0),
            "dec": axis(1),
        }

    def config_get(self):
        f = self._request(CMD_CONFIG_GET)
        return {
            "config_rev": int(f[0]),
            "limits": {                "ra_min": float(f[1]), "ra_max": float(f[2]),
                "dec_min": float(f[3]), "dec_max": float(f[4]),
            },
        }

    # ── config ────────────────────────────────────────────────────
    def config_limits(self, ra_min, ra_max, dec_min, dec_max):
        f = self._request(CMD_CONFIG_LIMITS, ra_min, ra_max, dec_min, dec_max)
        return int(f[0])   # config_rev

    # ── finite positioning ────────────────────────────────────────
    def slew_to(self, ra_deg, dec_deg):
        self._request(CMD_SLEW_TO, ra_deg, dec_deg)

    def slew_and_track(self, ra_deg, dec_deg, tra_dps, tdec_dps):
        self._request(CMD_SLEW_AND_TRACK, ra_deg, dec_deg, tra_dps, tdec_dps)

    # ── tracking ─────────────────────────────────────────────────
    def tracking(self, ra_dps, dec_dps):
        self._request(CMD_TRACKING, ra_dps, dec_dps)

    def tracking_stop(self):
        self._request(CMD_TRACKING_STOP)

    def select_config(self, policy):
        """Set the continuous-motion startup policy (``"fine"`` / ``"high"``, MA10 §5.14)."""
        self._request(CMD_SELECT_CONFIG, 0 if policy == "fine" else 1)

    # ── manual (renewable) motion ─────────────────────────────────
    def move_axis(self, axis, velocity_dps):
        """Issue MOVE_AXIS and return the admitted authorization transaction id (D30)."""
        rid, _ = self._request_id(CMD_MOVE_AXIS, AXIS_CODES[axis], velocity_dps)
        return rid

    def move_axis_renew(self, ra_auth_id, dec_auth_id):
        f = self._request(CMD_MOVE_AXIS_RENEW, ra_auth_id, dec_auth_id)
        return {"ra_outcome": int(f[0]), "dec_outcome": int(f[1])}

    # ── timed correction ──────────────────────────────────────────
    def pulse_guide(self, axis, velocity_dps, duration_ms):
        self._request(CMD_PULSE_GUIDE, AXIS_CODES[axis], velocity_dps, duration_ms)

    # ── control / interlock ───────────────────────────────────────
    def stop(self):
        self._request(CMD_STOP)

    def set_home(self):
        self._request(CMD_SET_HOME)

    def park(self):
        self._request(CMD_PARK)

    def unpark(self):
        self._request(CMD_UNPARK)

    def reset(self):
        self._request(CMD_RESET)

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
