"""MA10 centralized capability calculation tests.

Covers the pure capability derivation (motors_capability_compute) and the Fine/High
parameter validation (motors_validate_fine_high_params) against the three experimental
profiles plus synthetic scenarios: RPM-limited, STEP-frequency-limited, independent
mechanical restriction, coincident limits, invalid physical parameters, unsupported
resolutions, conservative rounding and pulse-budget compliance.  Acceleration is derived
centrally from the effective maximum MoveAxis velocity and the transition time, and is
verified by DerivedAccelerationTests.
"""
import unittest

from harness import Harness, PROFILE

# motors_limit_factor_t values (kept in sync with motors_internal.h).
LIMIT_RPM = 1
LIMIT_STEP = 2
LIMIT_MECH = 3

# Reference physical scale for synthetic scenarios (BFT-like: 0.9 deg full step,
# 500:1 reduction), so STEP-budget boundaries use a realistic pulse rate.  The
# 20 000 Hz budget is the firmware GEN_NORMAL_PULSE_HZ.
SYN_FULL_STEP = 0.9
SYN_GEAR = 500.0
SYN_BUDGET = 20000.0
# External pulses per motor rev at MRES 32 on a 0.9 deg motor: (360/0.9) * 32.
SYN_PPR_32 = 12800.0

# Experimental profile targets and their derived capabilities (the design-spec §6.1
# table, minus the acceleration, which is now derived centrally from the effective maximum
# MoveAxis velocity and max_transition_time_s).  Independent literals, never derived from the
# firmware.
EXPECTED = {
    "H300": {"full_step_deg": 0.9, "gear_ratio": 303.0,
             "max_transition_time_s": 2.0, "accel": 3.4653465,
             "fine": {"mres": 64, "max_rpm": 80.0,
                      "velocity": 0.9282178, "step_hz": 20000.0, "res": 0.1670792,
                      "budget": 1.0, "limiting_factor": LIMIT_STEP},
             "high": {"mres": 4, "max_rpm": 350.0,
                      "velocity": 6.9306931, "step_hz": 9333.333, "res": 2.6732673,
                      "budget": 0.4666667, "limiting_factor": LIMIT_RPM}},
    "bft": {"full_step_deg": 0.9, "gear_ratio": 505.0,
            "max_transition_time_s": 2.0, "accel": 2.0792079,
            "fine": {"mres": 32, "max_rpm": 80.0,
                     "velocity": 0.9504950, "step_hz": 17066.67, "res": 0.2004950,
                     "budget": 0.8533, "limiting_factor": LIMIT_RPM},
            "high": {"mres": 4, "max_rpm": 350.0,
                     "velocity": 4.1584158, "step_hz": 9333.33, "res": 1.6039604,
                     "budget": 0.4667, "limiting_factor": LIMIT_RPM}},
    "monturita": {"full_step_deg": 0.9, "gear_ratio": 4.0,
                  "max_transition_time_s": 2.0, "accel": 10.0,
                  "fine": {"mres": 128, "max_rpm": 2.0 / 3.0,
                           "velocity": 1.0, "step_hz": 568.89, "res": 6.328125,
                           "budget": 0.0284, "limiting_factor": LIMIT_RPM},
                  "high": {"mres": 128, "max_rpm": 40.0 / 3.0,
                           "velocity": 20.0, "step_hz": 11377.78, "res": 6.328125,
                           "budget": 0.5689, "limiting_factor": LIMIT_RPM}},
}


def _assert_capability(testcase, cap, exp):
    testcase.assertAlmostEqual(cap.velocity_dps, exp["velocity"], delta=1e-3)
    testcase.assertAlmostEqual(cap.step_hz, exp["step_hz"], delta=0.5)
    testcase.assertAlmostEqual(cap.resolution_arcsec, exp["res"], delta=1e-3)
    testcase.assertAlmostEqual(cap.budget_used, exp["budget"], delta=1e-3)


class CapabilityComputeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_rpm_limited_configuration(self):
        # max_rpm below the STEP budget: the configured RPM binds.
        ok, cap = self.h.capability_compute(SYN_FULL_STEP, SYN_GEAR, 32, 80.0)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_RPM)
        self.assertAlmostEqual(cap.rpm_eff, 80.0, delta=1e-9)
        self.assertAlmostEqual(cap.velocity_dps, 0.96, delta=1e-3)

    def test_step_limited_configuration(self):
        # max_rpm above the STEP budget: the STEP budget binds.
        ok, cap = self.h.capability_compute(SYN_FULL_STEP, SYN_GEAR, 32, 200.0)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_STEP)
        raw_rpm_step = 60.0 * SYN_BUDGET / SYN_PPR_32  # 93.75
        self.assertLessEqual(cap.rpm_eff, raw_rpm_step)  # at/below the STEP ceiling
        self.assertLessEqual(cap.step_hz, SYN_BUDGET)
        self.assertLessEqual(cap.budget_used, 1.0)

    def test_independent_mechanical_restriction(self):
        # A mechanical ceiling below both RPM and STEP limits binds.
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 80.0, v_mech_dps=0.5)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_MECH)
        self.assertLessEqual(cap.velocity_dps, 0.5)
        self.assertAlmostEqual(cap.velocity_dps, 0.5, delta=1e-3)

    def test_mechanical_restriction_precedes_step(self):
        # MECH is more restrictive than STEP: both below max_rpm, MECH wins.
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 200.0, v_mech_dps=0.5)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_MECH)

    def test_boundary_equal_step_budget_reports_step(self):
        # max_rpm exactly at the nominal STEP budget reports STEP (deterministic tie-break).
        raw_rpm_step = 60.0 * SYN_BUDGET / SYN_PPR_32
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, raw_rpm_step)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_STEP)
        self.assertLessEqual(cap.rpm_eff, raw_rpm_step)
        self.assertLessEqual(cap.step_hz, SYN_BUDGET)

    def test_zero_mechanical_means_no_restriction(self):
        # v_mech == 0 means "no independent restriction".
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 80.0, v_mech_dps=0.0)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_RPM)

    def test_mechanical_ceiling_not_exceeded_by_float_rounding(self):
        # 0.6 is not exactly representable; the reported float velocity must not
        # round upward past the mechanical ceiling.
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 200.0, v_mech_dps=0.6)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_MECH)
        self.assertLessEqual(cap.velocity_dps, 0.6)

    def test_mechanical_ceiling_0_3_not_exceeded_by_float_rounding(self):
        ok, cap = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 200.0, v_mech_dps=0.3)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_MECH)
        self.assertLessEqual(cap.velocity_dps, 0.3)

    def test_step_frequency_ceiling_not_exceeded_by_float_rounding(self):
        # A STEP-limited configuration whose ceiling velocity is not exactly
        # representable must still report step_hz <= the budget.
        ok, cap = self.h.capability_compute(1.0, 3.0, 32, 1000.0)
        self.assertTrue(ok)
        self.assertEqual(cap.limiting_factor, LIMIT_STEP)
        self.assertLessEqual(cap.step_hz, SYN_BUDGET)
        self.assertLessEqual(cap.budget_used, 1.0)

    def test_negative_mechanical_restriction_rejected(self):
        ok, _ = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 80.0, v_mech_dps=-0.5)
        self.assertFalse(ok)

    def test_nan_mechanical_restriction_rejected(self):
        ok, _ = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 80.0, v_mech_dps=float("nan"))
        self.assertFalse(ok)

    def test_inf_mechanical_restriction_rejected(self):
        ok, _ = self.h.capability_compute(
            SYN_FULL_STEP, SYN_GEAR, 32, 80.0, v_mech_dps=float("inf"))
        self.assertFalse(ok)

    def test_invalid_physical_parameters(self):
        cases = ({"full_step_deg": 0.0}, {"full_step_deg": -0.9},
                 {"full_step_deg": float("inf")},
                 {"gear_ratio": 0.0}, {"gear_ratio": -500.0},
                 {"max_rpm": 0.0}, {"max_rpm": -80.0},
                 {"step_budget_hz": 0.0}, {"step_budget_hz": -20000.0})
        for patch in cases:
            args = dict(full_step_deg=SYN_FULL_STEP, gear_ratio=SYN_GEAR, mres=32,
                        max_rpm=80.0, v_mech_dps=0.0, step_budget_hz=SYN_BUDGET)
            args.update(patch)
            ok, _ = self.h.capability_compute(**args)
            self.assertFalse(ok, f"expected invalid for {patch}")

    def test_unsupported_microstep_resolutions(self):
        for mres in (0, 1, 3, 6, 127, 256):
            ok, _ = self.h.capability_compute(SYN_FULL_STEP, SYN_GEAR, mres, 80.0)
            self.assertFalse(ok, f"expected unsupported MRES {mres}")


class FineHighValidationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_valid_tuple_accepted(self):
        self.assertTrue(self.h.validate_fine_high_params(
            32, 4, 80.0, 500.0, 100.0, SYN_GEAR, SYN_FULL_STEP))

    def test_equal_mres_accepted(self):
        # Monturita-like: Fine and High at the same resolution are valid.
        self.assertTrue(self.h.validate_fine_high_params(
            128, 128, 2.0 / 3.0, 40.0 / 3.0, 100.0, 4.0, 1.8))

    def test_high_finer_than_fine_rejected(self):
        self.assertFalse(self.h.validate_fine_high_params(
            4, 32, 80.0, 500.0, 100.0, SYN_GEAR, SYN_FULL_STEP))

    def test_nonpositive_ceiling_rejected(self):
        self.assertFalse(self.h.validate_fine_high_params(
            32, 4, 0.0, 500.0, 100.0, SYN_GEAR, SYN_FULL_STEP))
        self.assertFalse(self.h.validate_fine_high_params(
            32, 4, 80.0, 0.0, 100.0, SYN_GEAR, SYN_FULL_STEP))

    def test_nonpositive_threshold_rejected(self):
        self.assertFalse(self.h.validate_fine_high_params(
            32, 4, 80.0, 500.0, 0.0, SYN_GEAR, SYN_FULL_STEP))

    def test_high_capacity_below_fine_rejected(self):
        # Fine (80 RPM) exceeds High (50 RPM) in effective capacity.
        self.assertFalse(self.h.validate_fine_high_params(
            32, 4, 80.0, 50.0, 100.0, SYN_GEAR, SYN_FULL_STEP))


class ProfileFineHighTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exp = EXPECTED[PROFILE]
        cls.h = Harness()

    def _compute(self, which):
        # Compute the effective capability from the COMPILED profile's physical
        # parameters (read through the harness), not from EXPECTED, so the assertions
        # verify the real compiled profile against the independent expected literals
        # rather than re-deriving EXPECTED from itself.
        if which == "fine":
            mres = self.h.fine_mres()
            max_rpm = self.h.fine_max_rpm()
        else:
            mres = self.h.high_mres()
            max_rpm = self.h.high_max_rpm()
        ok, cap = self.h.capability_compute(
            self.h.lib.host_full_step_deg(), self.h.lib.host_gear_ratio(),
            mres, max_rpm)
        self.assertTrue(ok, f"{PROFILE} {which} capability computation failed")
        return cap

    def test_fine_capability_matches_declared(self):
        cap = self._compute("fine")
        self.assertEqual(cap.limiting_factor, self.exp["fine"]["limiting_factor"],
                         f"{PROFILE} fine limiting factor mismatch")
        _assert_capability(self, cap, self.exp["fine"])

    def test_high_capability_matches_declared(self):
        cap = self._compute("high")
        self.assertEqual(cap.limiting_factor, self.exp["high"]["limiting_factor"],
                         f"{PROFILE} high limiting factor mismatch")
        _assert_capability(self, cap, self.exp["high"])

    def test_compiled_profile_fine_high_valid(self):
        self.assertTrue(self.h.validate_motion_profile(),
                        f"profile={PROFILE} Fine/High parameters are infeasible")


class DerivedAccelerationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exp = EXPECTED[PROFILE]
        cls.h = Harness()

    def test_acceleration_matches_high_velocity_over_transition_time(self):
        # acceleration = effective maximum MoveAxis velocity / transition time, where the
        # effective maximum is the High configuration's effective velocity.
        ok, high = self.h.capability_compute(
            self.exp["full_step_deg"], self.exp["gear_ratio"],
            self.exp["high"]["mres"], self.exp["high"]["max_rpm"])
        self.assertTrue(ok)
        expected = high.velocity_dps / self.exp["max_transition_time_s"]
        self.assertAlmostEqual(self.h.accel_dps2(), expected, delta=1e-3)
        self.assertAlmostEqual(self.h.accel_dps2(), self.exp["accel"], delta=1e-3)

    def test_acceleration_positive_finite(self):
        accel = self.h.accel_dps2()
        self.assertGreater(accel, 0.0)
        self.assertFalse(accel != accel)  # finite


if __name__ == "__main__":
    unittest.main()
