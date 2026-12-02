"""Host tests — signed circular delta of the TMC2209 electrical counter (MSCNT).

motors_mscnt_signed_delta() measures the shortest signed path on a 10-bit
(0..1023) counter, in [-512, 512], with the ambiguous half-turn (512) mapping to
+512.  These tests cover transitions, zero crossings, both signs and the
half-turn ambiguity; the sign of MSCNT relative to the canonical direction of
each axis is a separate physical-validation item (see docs/ref02_mscnt_validation.md).
"""
import unittest

from harness import Harness


class MscntDeltaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def delta(self, before, after):
        return self.h.mscnt_signed_delta(before, after)

    def test_zero_delta(self):
        for v in (0, 1, 512, 1023):
            self.assertEqual(self.delta(v, v), 0)

    def test_small_positive(self):
        self.assertEqual(self.delta(0, 1), 1)
        self.assertEqual(self.delta(10, 20), 10)

    def test_small_negative(self):
        self.assertEqual(self.delta(1, 0), -1)
        self.assertEqual(self.delta(20, 10), -10)

    def test_wrap_forward_across_zero(self):
        self.assertEqual(self.delta(1023, 0), 1)
        self.assertEqual(self.delta(1022, 1), 3)

    def test_wrap_backward_across_zero(self):
        self.assertEqual(self.delta(0, 1023), -1)
        self.assertEqual(self.delta(1, 1022), -3)

    def test_half_turn_maps_to_positive(self):
        self.assertEqual(self.delta(0, 512), 512)
        self.assertEqual(self.delta(512, 0), 512)

    def test_shortest_path_across_half_turn(self):
        # 513 ahead is shortest as -511 behind.
        self.assertEqual(self.delta(0, 513), -511)
        self.assertEqual(self.delta(513, 0), 511)

    def test_offset_independent(self):
        for offset in (0, 100, 500, 900):
            self.assertEqual(self.delta(offset, offset + 5), 5)
            self.assertEqual(self.delta(offset + 5, offset), -5)

    def test_range_bounded(self):
        for b in range(0, 1024, 37):
            for a in range(0, 1024, 41):
                self.assertGreaterEqual(self.delta(b, a), -512)
                self.assertLessEqual(self.delta(b, a), 512)


if __name__ == "__main__":
    unittest.main()
