"""Hardware-independent unit tests for the CSV client serialization and parsing.

Uses only the standard library (unittest + mock) and a fake serial port; no
board is required.  Not collected by pytest (no ``test_`` prefix).

The handshake fixtures speak MOUNT v4 (proto 4).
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
        c = make_client(["0,1,0,4,0,nrm-ha,0.1.0,12345\n"])
        self.assertEqual(c._device_id, "nrm-ha")
        self.assertEqual(c._boot_id, 12345)

    def test_accepts_zero_boot_id(self):
        c = make_client(["0,1,0,4,0,nrm-ha,0.1.0,0\n"])
        self.assertEqual(c._boot_id, 0)

    def test_rejects_unknown_device_id(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,4,0,eaf,0.1.0,12345\n"])

    def test_rejects_wrong_arity(self):
        with self.assertRaises(client.TransportError):
            make_client(["0,1,0,4,0,nrm-ha,0.1.0\n"])

    def test_rejects_incompatible_protocol_v2(self):
        # A MOUNT v2 firmware advertises proto 2 in the normative four-field
        # incompatible response; the v4 client must reject it explicitly.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,2\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())

    def test_rejects_incompatible_protocol_v3(self):
        # A MOUNT v3 firmware advertises proto 3 in the normative four-field
        # incompatible response; the v4 client must reject it at the v3→v4 boundary.
        with self.assertRaises(client.TransportError) as ctx:
            make_client(["0,1,3,3\n"])
        self.assertIn("incompatible", str(ctx.exception).lower())


class RawLineTests(unittest.TestCase):
    def test_returns_exact_fields(self):
        c = make_client(["0,1,0,4,0,nrm-ha,0.1.0,12345\n", "1,99,1\n"])
        r = c.raw_line("1,99,0\n")
        self.assertEqual(r, {"cmd": 1, "id": 99, "result": 1, "arity": 3, "raw": "1,99,1"})

    def test_raises_on_missing_response(self):
        c = make_client(["0,1,0,4,0,nrm-ha,0.1.0,12345\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")

    def test_raises_on_malformed_response(self):
        c = make_client(["0,1,0,4,0,nrm-ha,0.1.0,12345\n", "junk\n"])
        with self.assertRaises(client.TransportError):
            c.raw_line("1,99,0\n")


if __name__ == "__main__":
    unittest.main()
