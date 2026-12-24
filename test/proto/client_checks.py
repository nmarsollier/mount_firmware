"""Hardware-independent unit tests for the CSV client serialization and parsing.

Uses only the standard library (unittest + mock) and a fake serial port; no
board is required.  Not collected by pytest (no ``test_`` prefix).

The handshake fixtures speak MOUNT v6 (proto 6).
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
        c = make_client(["0,1,0,6,0,H300,0.1.0,12345\n"])
        self.assertEqual(c._device_id, "H300")
        self.assertEqual(c._boot_id, 12345)

    def test_accepts_zero_boot_id(self):
        c = make_client(["0,1,0,6,0,H300,0.1.0,0\n"])
        self.assertEqual(c._boot_id, 0)

    def test_rejects_unknown_device_id(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,6,0,eaf,0.1.0,12345\n"])

    def test_rejects_wrong_arity(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,6,0,H300,0.1.0\n"])

    def test_rejects_incompatible_protocol_v2(self):
        # A MOUNT v2 firmware advertises proto 2 in the normative four-field
        # incompatible response; the v6 client must reject it explicitly.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,2\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())

    def test_rejects_incompatible_protocol_v5(self):
        # A MOUNT v5 firmware advertises proto 5; the v6 client must reject it at the
        # v5→v6 boundary.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,5\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())


class RawLineTests(unittest.TestCase):
    def test_returns_exact_fields(self):
        c = make_client(["0,1,0,6,0,H300,0.1.0,12345\n", "1,99,1\n"])
        r = c.raw_line("1,99,0\n")
        self.assertEqual(r, {"cmd": 1, "id": 99, "result": 1, "arity": 3, "raw": "1,99,1"})

    def test_raises_on_missing_response(self):
        c = make_client(["0,1,0,6,0,H300,0.1.0,12345\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")

    def test_raises_on_malformed_response(self):
        c = make_client(["0,1,0,6,0,H300,0.1.0,12345\n", "junk\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")


class CapsTests(unittest.TestCase):
    def test_parses_fine_high_capabilities(self):
        c = make_client([
            "0,1,0,6,0,H300,0.1.0,12345\n",
            "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
            "-100.000000,100.000000,-150.000000,150.000000,0.928217822,6.930693069,"
            "0.167079,2.673267,3.465347\n",
        ])
        caps = c.caps()
        self.assertEqual(caps["fine_velocity_dps"], 0.928217822)
        self.assertEqual(caps["high_velocity_dps"], 6.930693069)
        self.assertEqual(caps["fine_resolution_arcsec"], 0.167079)
        self.assertEqual(caps["high_resolution_arcsec"], 2.673267)
        self.assertEqual(caps["accel_dps2"], 3.465347)
        self.assertEqual(caps["geometry"], "german")
        self.assertEqual(caps["ra_reference_offset_deg"], 90.0)
        # The mechanical and default limit field positions are preserved.
        self.assertEqual(caps["mechanical_limits_deg"]["ra_min"], -180.0)
        self.assertEqual(caps["default_limits_deg"]["dec_max"], 150.0)

    def test_parses_bft_scale(self):
        c = make_client([
            "0,1,0,6,0,bft,0.1.0,12345\n",
            "1,2,0,BFT,1,0.000000,-100.000000,100.000000,-135.000000,50.000000,"
            "-100.000000,100.000000,-135.000000,50.000000,0.960000000,4.200000000,"
            "0.202500,1.620000,2.100000\n",
        ])
        caps = c.caps()
        self.assertEqual(caps["fine_velocity_dps"], 0.96)
        self.assertEqual(caps["high_velocity_dps"], 4.2)
        self.assertEqual(caps["geometry"], "fork")

    def test_rejects_wrong_caps_arity(self):
        # A 15-field (MOUNT v5) CAPS response is rejected by the v6 client (strict arity).
        c = make_client([
            "0,1,0,6,0,H300,0.1.0,12345\n",
            "1,2,0,H300,0,90.000000,-180.000000,180.000000,-180.000000,180.000000,"
            "-100.000000,100.000000,-150.000000,150.000000,1.600000000\n",
        ])
        with self.assertRaises(client.TransportError):
            c.caps()


class StateTests(unittest.TestCase):
    def test_parses_fine_high_state(self):
        c = make_client([
            "0,1,0,6,0,H300,0.1.0,12345\n",
            "2,2,0,2,1.000000,2.000000,1,0,0,0,0,1,0,1,42,1,1,7,12345,"
            "0.937500000,0.000000000,0,0,0.937500000,0.000000000,0.937500000,0.000000000\n",
        ])
        st = c.state()
        self.assertEqual(st["state"], "tracking")
        self.assertEqual(st["selected_policy"], "fine")
        self.assertEqual(st["active_config"], "fine")
        self.assertEqual(st["ra_limited_dps"], 0.9375)
        self.assertEqual(st["ra_exec_dps"], 0.9375)
        self.assertEqual(st["termination_reason"], "completed")

    def test_parses_active_config_none(self):
        c = make_client([
            "0,1,0,6,0,H300,0.1.0,12345\n",
            "2,2,0,0,0.000000,0.000000,0,0,0,0,0,0,0,1,0,0,0,7,12345,"
            "0.000000000,0.000000000,0,2,0.000000000,0.000000000,0.000000000,0.000000000\n",
        ])
        st = c.state()
        self.assertEqual(st["state"], "ready")
        self.assertEqual(st["active_config"], "none")

    def test_rejects_wrong_state_arity(self):
        # An 18-field (MOUNT v5) STATE response is rejected by the v6 client (strict arity).
        c = make_client([
            "0,1,0,6,0,H300,0.1.0,12345\n",
            "2,2,0,0,0.000000,0.000000,0,0,0,0,0,1,0,0,0,0,7,12345,"
            "0.000000000,0.000000000\n",
        ])
        with self.assertRaises(client.TransportError):
            c.state()


if __name__ == "__main__":
    unittest.main()
