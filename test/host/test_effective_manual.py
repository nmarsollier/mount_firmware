"""Host tests — firmware-owned static effective manual (MoveAxis) capability (MOUNT v5).

The firmware derives the effective manual-only capability as
min(max_manual_dps, max_continuous_dps, pulse-budget ceiling at the continuous MRES),
so the gateway consumes a static capability instead of mirroring a mechanical rule.
These tests verify the production computation against independent expected values and
exercise synthetic scenarios (nominal/continuous/pulse-dominated, infeasible, invalid,
non-finite, boundary and wire round-trip) through the parameterized core, without
mutating the real profile.
"""
import math
import struct
import unittest

from harness import Harness, PROFILE


def _next_float32(v):
    """The next representable float32 strictly greater than v (not a float64 nextafter)."""
    bits = struct.unpack('>I', struct.pack('>f', v))[0]
    return struct.unpack('>f', struct.pack('>I', bits + 1))[0]

# Independent per-profile expected effective manual capability (deg/s).  Every current
# profile resolves to 2.0 — the nominal manual ceiling is the binding constraint.
EXPECTED_MANUAL = {
    "H300": 2.0,
    "bft": 2.0,
    "monturita": 2.0,
}

# Generator pulse budget (Hz), independent of the firmware constant.
PULSE_BUDGET_HZ = 20000.0


class EffectiveManualTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    @staticmethod
    def _wire_round9(v):
        """The value a client observes after the 9-decimal CAPS serialization."""
        return float(f"{v:.9f}")

    def _admissible(self, v, max_manual, max_continuous, steps_per_dps, mres):
        return (v <= max_manual and v <= max_continuous
                and v * steps_per_dps * mres <= PULSE_BUDGET_HZ)

    def test_compiled_profile_capability(self):
        self.assertAlmostEqual(self.h.effective_manual_dps(),
                               EXPECTED_MANUAL[PROFILE], places=6)

    def test_nominal_manual_ceiling_dominates(self):
        # max_manual (2.0) below max_continuous (5.0) and the pulse ceiling.
        got = self.h.effective_manual_dps_for(2.0, 5.0, 3.0, 300.0, 0.9)
        self.assertAlmostEqual(got, 2.0, places=6)

    def test_continuous_ceiling_dominates(self):
        # max_continuous (2.0) below max_manual (5.0).
        got = self.h.effective_manual_dps_for(5.0, 2.0, 3.0, 300.0, 0.9)
        self.assertAlmostEqual(got, 2.0, places=6)

    def test_pulse_budget_dominates(self):
        # High reduction and a low dimensioning speed select the finest continuous MRES
        # (128), so the pulse-budget ceiling (20000 / (gear/full_step * 128)) binds.
        gear, full_step = 1000.0, 0.9
        expected = PULSE_BUDGET_HZ / ((gear / full_step) * 128.0)
        got = self.h.effective_manual_dps_for(5.0, 5.0, 0.01, gear, full_step)
        self.assertAlmostEqual(got, expected, places=6)
        # The advertised capability must never exceed the admissible pulse ceiling.
        self.assertLessEqual(got, expected + 1e-9)

    def test_round_trip_wire_representation_admissible(self):
        # A non-exact pulse ceiling (gear=299 → steps_per_dps = 332.222…) exercises
        # adverse 9-decimal serialization rounding: the wire form must stay admissible.
        gear, full_step = 299.0, 0.9
        steps_per_dps = gear / full_step
        mres = 128  # continuous_mres_dps = 0.01 selects the finest resolution
        ceiling = PULSE_BUDGET_HZ / (steps_per_dps * mres)
        got = self.h.effective_manual_dps_for(5.0, 5.0, 0.01, gear, full_step)
        self.assertGreater(got, 0.0)
        wire = self._wire_round9(got)
        self.assertGreater(wire, 0.0)
        self.assertTrue(self._admissible(got, 5.0, 5.0, steps_per_dps, mres),
                        f"advertised {got} is not admissible")
        self.assertTrue(self._admissible(wire, 5.0, 5.0, steps_per_dps, mres),
                        f"wire form {wire} of {got} is not admissible")
        self.assertLessEqual(wire, ceiling + 1e-9)

    def test_boundary_is_conservative(self):
        # For a range of synthetic scales, the returned value (and its 9-decimal wire
        # form) must stay within the static envelope when max_manual/max_continuous are
        # set high, so the pulse budget is the binding constraint.
        for gear, full_step in ((300.0, 0.9), (500.0, 0.9), (4.0, 1.8)):
            steps_per_dps = gear / full_step
            # Independently select the continuous MRES at continuous_mres_dps=3.0.
            mres = 128
            while mres > 2 and 3.0 * steps_per_dps * mres > PULSE_BUDGET_HZ:
                mres //= 2
            got = self.h.effective_manual_dps_for(99.0, 99.0, 3.0, gear, full_step)
            self.assertGreater(got, 0.0, f"a positive capability is expected for gear={gear}")
            self.assertTrue(self._admissible(got, 99.0, 99.0, steps_per_dps, mres),
                            f"got {got} not admissible for gear={gear}")
            wire = self._wire_round9(got)
            self.assertTrue(self._admissible(wire, 99.0, 99.0, steps_per_dps, mres),
                            f"wire {wire} not admissible for gear={gear}")

    def test_infeasible_continuous_resolution(self):
        # A dimensioning speed so high that even the minimum resolution exceeds the
        # pulse budget: no continuous session is possible, so the capability is zero.
        got = self.h.effective_manual_dps_for(5.0, 5.0, 100.0, 1000.0, 0.9)
        self.assertEqual(got, 0.0)

    def test_invalid_inputs_yield_zero(self):
        self.assertEqual(self.h.effective_manual_dps_for(-1.0, 2.5, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(0.0, 2.5, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 0.0, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 0.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, 0.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, 300.0, 0.0), 0.0)

    def test_non_finite_inputs_yield_zero(self):
        nan, inf = float("nan"), float("inf")
        self.assertEqual(self.h.effective_manual_dps_for(nan, 2.5, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(inf, 2.5, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(-inf, 2.5, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, nan, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, inf, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, -inf, 3.0, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, nan, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, inf, 300.0, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, -inf, 300.0, 0.9), 0.0)

    def test_invalid_conversion_params_yield_zero(self):
        nan, inf = float("nan"), float("inf")
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, nan, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, inf, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, -inf, 0.9), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, 300.0, nan), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, 300.0, inf), 0.0)
        self.assertEqual(self.h.effective_manual_dps_for(2.0, 2.5, 3.0, 300.0, -inf), 0.0)

    def test_boundary_equality(self):
        # A manual ceiling exactly at the continuous ceiling is admissible at that value.
        got = self.h.effective_manual_dps_for(2.0, 2.0, 3.0, 300.0, 0.9)
        self.assertAlmostEqual(got, 2.0, places=6)

    def test_boundary_maximality(self):
        # For a pulse-budget-bound case the returned value is the largest float32 that
        # still satisfies the binding constraint: the next float32 fails it.
        gear, full_step = 299.0, 0.9
        steps_per_dps = gear / full_step
        mres = 128  # continuous_mres_dps=0.01 selects the finest resolution
        got = self.h.effective_manual_dps_for(5.0, 5.0, 0.01, gear, full_step)
        self.assertGreater(got, 0.0)
        self.assertTrue(self._admissible(got, 5.0, 5.0, steps_per_dps, mres),
                        f"got {got} not admissible")
        nxt = _next_float32(got)
        self.assertGreater(nxt * steps_per_dps * mres, PULSE_BUDGET_HZ,
                           f"next float32 {nxt} still fits the pulse budget")


if __name__ == "__main__":
    unittest.main()
