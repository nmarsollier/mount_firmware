"""Hardware-independent unit tests for the CSV client serialization and parsing.

Uses only the standard library (unittest + mock) and a fake serial port; no
board is required.  Not collected by pytest (no ``test_`` prefix).

The handshake fixtures speak MOUNT v5 (proto 5).
"""

import unittest
from unittest import mock

import client


class FakePort:
    def __init__(self, responses):
        self._responses = list(responses)

    def write(self, data):
        pass

    def flush(self):
        pass

    def readline(self):
        if not self._responses:
            return b""
        return self._responses.pop(0).encode()


def make_client(responses):
    with mock.patch("serial.Serial", return_value=FakePort(responses)):
        return client.ProtoClient("/dev/fake")


class FmtTests(unittest.TestCase):
    def test_preserves_float_precision(self):
        self.assertEqual(client.ProtoClient._fmt(0.0020890365), "0.0020890365")
        self.assertEqual(client.ProtoClient._fmt(1.5), "1.5")
        self.assertEqual(client.ProtoClient._fmt(-32.89), "-32.89")

    def test_expands_exponent_losslessly(self):
        self.assertEqual(client.ProtoClient._fmt(1e-7), "0.0000001")
        self.assertEqual(client.ProtoClient._fmt(1e-10), "0.0000000001")

    def test_enforces_numeric_length_limit(self):
        with self.assertRaises(ValueError):
            client.ProtoClient._fmt(1e30)  # 31 digits > 24

    def test_int_within_limit(self):
        self.assertEqual(client.ProtoClient._fmt(2 ** 63 - 1), "9223372036854775807")


class HandshakeTests(unittest.TestCase):
    def test_accepts_valid_identity(self):
        c = make_client(["0,1,0,5,0,H300,0.1.0,12345\n"])
        self.assertEqual(c._device_id, "H300")
        self.assertEqual(c._boot_id, 12345)

    def test_accepts_zero_boot_id(self):
        c = make_client(["0,1,0,5,0,H300,0.1.0,0\n"])
        self.assertEqual(c._boot_id, 0)

    def test_rejects_unknown_device_id(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,5,0,eaf,0.1.0,12345\n"])

    def test_rejects_wrong_arity(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,5,0,H300,0.1.0\n"])

    def test_rejects_incompatible_protocol_v2(self):
        # A MOUNT v2 firmware advertises proto 2 in the normative four-field
        # incompatible response; the v5 client must reject it explicitly.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,2\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())

    def test_rejects_incompatible_protocol_v3(self):
        # A MOUNT v3 firmware advertises proto 3 in the normative four-field
        # incompatible response; the v5 client must reject it.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,3\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())

    def test_rejects_incompatible_protocol_v4(self):
        # A MOUNT v4 firmware advertises proto 4; the v5 client must reject it at the
        # v4→v5 boundary.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,4\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())


class RawLineTests(unittest.TestCase):
    def test_returns_exact_fields(self):
        c = make_client(["0,1,0,5,0,H300,0.1.0,12345\n", "1,99,1\n"])
        r = c.raw_line("1,99,0\n")
        self.assertEqual(r, {"cmd": 1, "id": 99, "result": 1, "arity": 3, "raw": "1,99,1"})

    def test_raises_on_missing_response(self):
        c = make_client(["0,1,0,5,0,H300,0.1.0,12345\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")

    def test_raises_on_malformed_response(self):
        c = make_client(["0,1,0,5,0,H300,0.1.0,12345\n", "junk\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")


class CapsTests(unittest.TestCase):
    def test_parses_manual_capability(self):
        c = make_client([
            "0,1,0,5,0,H300,0.1.0,12345\n",
            "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
            "-100.000000,100.000000,-150.000000,150.000000,6.000000000,2.500000000,"
            "2.000000,2.000000,2.000000000\n",
        ])
        caps = c.caps()
        self.assertEqual(caps["max_manual_dps"], 2.0)
        self.assertEqual(caps["max_slew_dps"], 6.0)
        self.assertEqual(caps["max_continuous_dps"], 2.5)
        self.assertEqual(caps["geometry"], "german")
        self.assertEqual(caps["ra_reference_offset_deg"], 90.0)
        # Preceding fifteen field positions are preserved.
        self.assertEqual(caps["mechanical_limits_deg"]["ra_min"], -180.0)
        self.assertEqual(caps["default_limits_deg"]["dec_max"], 150.0)
        self.assertEqual(caps["slew"]["accel_dps2"], 2.0)

    def test_parses_zero_manual_capability(self):
        c = make_client([
            "0,1,0,5,0,H300,0.1.0,12345\n",
            "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
            "-100.000000,100.000000,-150.000000,150.000000,6.000000000,2.500000000,"
            "2.000000,2.000000,0.000000000\n",
        ])
        self.assertEqual(c.caps()["max_manual_dps"], 0.0)

    def test_rejects_wrong_caps_arity(self):
        # A 15-field (MOUNT v4) CAPS response is rejected by the v5 client (strict arity).
        c = make_client([
            "0,1,0,5,0,H300,0.1.0,12345\n",
            "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
            "-100.000000,100.000000,-150.000000,150.000000,6.000000000,2.500000000,"
            "2.000000,2.000000\n",
        ])
        with self.assertRaises(client.TransportError):
            c.caps()


if __name__ == "__main__":
    unittest.main()
