"""Profile contract tests — run for every profile.

Verifies, against INDEPENDENT expected values, that the compiled profile has the
declared mechanical scale and DIR polarity.
"""
import ctypes as C
import unittest

from harness import Harness, PROFILE

# Independent expectations per profile — NOT read from the firmware, so a wrong
# reduction, polarity, speed, limit or fixed-configuration result cannot silently
# shift the assertions.
EXPECTED = {
    "H300": {"gear": 302.35, "full_step_deg": 0.9,
               "dir_positive": (1, 0),
               "fine_mres": 64, "high_mres": 4,
               "fine_max_rpm": 80.0, "high_max_rpm": 350.0,
               "hybrid_threshold_rpm": 100.0, "max_transition_time_s": 2.0,
               "ra_hard": (-180.0, 180.0), "dec_hard": (-180.0, 180.0)},
    "bft": {"gear": 500, "full_step_deg": 0.9,
            "dir_positive": (0, 1),
            "fine_mres": 32, "high_mres": 4,
            "fine_max_rpm": 80.0, "high_max_rpm": 350.0,
            "hybrid_threshold_rpm": 100.0, "max_transition_time_s": 2.0,
            "ra_hard": (-100.0, 100.0), "dec_hard": (-135.0, 50.0)},
    "monturita": {"gear": 4.0, "full_step_deg": 0.9,
                  "dir_positive": (0, 1),
                  "fine_mres": 128, "high_mres": 128,
                  "fine_max_rpm": 2.0 / 3.0, "high_max_rpm": 40.0 / 3.0,
                  "hybrid_threshold_rpm": 100.0, "max_transition_time_s": 2.0,
                  "ra_hard": (-180.0, 180.0), "dec_hard": (-180.0, 180.0)},
}


class ProfileContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exp = EXPECTED[PROFILE]
        cls.h = Harness()
        cls.h.lib.host_deg_per_step.restype = C.c_float
        cls.h.lib.host_dir_positive_level.argtypes = [C.c_int]
        cls.h.lib.host_dir_positive_level.restype = C.c_int
        for name in ("host_hard_min_deg", "host_hard_max_deg"):
            fn = getattr(cls.h.lib, name)
            fn.argtypes = [C.c_int]
            fn.restype = C.c_float

    def test_compiled_scale_matches_declared_reduction(self):
        # The canonical resolution is a firmware-wide constant, not per profile.
        expected = self.exp["full_step_deg"] / (self.h.canonical_microsteps() * self.exp["gear"])
        self.assertAlmostEqual(self.h.lib.host_deg_per_step(), expected, places=6)

    def test_dir_polarity_matches_declared(self):
        for axis in (0, 1):
            actual = self.h.lib.host_dir_positive_level(axis)
            expected = self.exp["dir_positive"][axis]
            self.assertEqual(actual, expected,
                             f"profile={PROFILE} axis={axis} DIR polarity mismatch: "
                             f"expected {expected}, actual {actual}")

    def test_fine_high_parameters_match_declared(self):
        # The MA10 Fine/High physical parameters are profile-owned literals.
        self.assertEqual(self.h.fine_mres(), self.exp["fine_mres"],
                         f"profile={PROFILE} fine_mres mismatch")
        self.assertEqual(self.h.high_mres(), self.exp["high_mres"],
                         f"profile={PROFILE} high_mres mismatch")
        self.assertAlmostEqual(self.h.fine_max_rpm(), self.exp["fine_max_rpm"], delta=1e-4)
        self.assertAlmostEqual(self.h.high_max_rpm(), self.exp["high_max_rpm"], delta=1e-4)
        self.assertAlmostEqual(self.h.hybrid_threshold_rpm(),
                               self.exp["hybrid_threshold_rpm"], delta=1e-4)
        self.assertAlmostEqual(self.h.max_transition_time_s(),
                               self.exp["max_transition_time_s"], delta=1e-4)

    def test_hard_limits_match_declared(self):
        for axis, (lo, hi) in enumerate((self.exp["ra_hard"], self.exp["dec_hard"])):
            self.assertAlmostEqual(self.h.lib.host_hard_min_deg(axis), lo, places=6)
            self.assertAlmostEqual(self.h.lib.host_hard_max_deg(axis), hi, places=6)
