"""Host tests — MA10 Fine/High profile validation and the initialization-failure lifecycle.

The MA10 validator (motors_fine_high_validate) checks the physical profile inputs (Fine/High MRES,
motor RPM ceilings, hybrid threshold, transition time), the derived capabilities (effective
velocities, angular resolutions, derived acceleration) and the hybrid TPWMTHRS representability.
These tests verify the compiled profile is feasible and that the parameterized core rejects invalid
tuples.  The initialization-fault lifecycle (the non-recoverable motors_init guard) is exercised
through the production fault-latch entry points.
"""
import unittest

from harness import Harness, PROFILE, STATUS_ERROR


class FineHighValidationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_compiled_profile_fine_high_valid(self):
        self.assertTrue(self.h.fine_high_validate(),
                        f"profile={PROFILE} Fine/High configuration is infeasible")

    def test_derived_capabilities_valid(self):
        # The derived effective velocities, resolutions and acceleration are positive and finite.
        for v in (self.h.lib.host_fine_velocity_dps(), self.h.lib.host_high_velocity_dps()):
            self.assertGreater(v, 0.0)
        for r in (self.h.lib.host_fine_resolution_arcsec(), self.h.lib.host_high_resolution_arcsec()):
            self.assertGreater(r, 0.0)
        accel = self.h.continuous_accel_dps2()
        self.assertGreater(accel, 0.0)
        self.assertFalse(accel != accel)  # finite

    def test_hybrid_threshold_representable(self):
        self.assertGreater(self.h.lib.host_hybrid_tpwmthrs(), 0,
                           "the hybrid threshold must yield a representable TPWMTHRS")

    def test_unsupported_mres_rejected(self):
        for bad in (0, 1, 3, 6, 256):
            self.assertFalse(self.h.fine_high_validate_for(
                bad, 4, 80.0, 500.0, 100.0, 500.0, 0.9),
                f"fine_mres={bad} must be rejected")
            self.assertFalse(self.h.fine_high_validate_for(
                32, bad, 80.0, 500.0, 100.0, 500.0, 0.9),
                f"high_mres={bad} must be rejected")

    def test_high_finer_than_fine_rejected(self):
        self.assertFalse(self.h.fine_high_validate_for(
            4, 32, 80.0, 500.0, 100.0, 500.0, 0.9))

    def test_non_positive_or_non_finite_inputs_rejected(self):
        for bad in (0.0, -1.0, float("nan"), float("inf")):
            self.assertFalse(self.h.fine_high_validate_for(
                32, 4, bad, 500.0, 100.0, 500.0, 0.9), f"fine_max_rpm={bad}")
            self.assertFalse(self.h.fine_high_validate_for(
                32, 4, 80.0, bad, 100.0, 500.0, 0.9), f"high_max_rpm={bad}")
            self.assertFalse(self.h.fine_high_validate_for(
                32, 4, 80.0, 500.0, bad, 500.0, 0.9), f"threshold={bad}")

    def test_high_capacity_below_fine_rejected(self):
        self.assertFalse(self.h.fine_high_validate_for(
            32, 4, 80.0, 50.0, 100.0, 500.0, 0.9))


class FixedConfigInitGuardTests(unittest.TestCase):
    """The non-recoverable initialization-failure lifecycle (CP1-R R02).

    The `motors_init()` guard (which latches a hardware fault when the compiled profile is
    infeasible) is not itself exercised by the host harness — `motors_init.c` is excluded from the
    host build because it defines `motors_state`/`motors_state_lock`, which the harness redefines.
    These tests exercise the mechanism the guard relies on, through the production
    `motors_enter_hardware_fault` / `motors_update_power` entry points: the fault latch is permanent
    and is not cleared by the power-restoration path.
    """

    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def test_hardware_fault_latches_permanently(self):
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 0)
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 1,
                         "hardware fault must latch and stay latched")
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 1)

    def test_hardware_fault_not_recovered_by_power_restoration(self):
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_status(), STATUS_ERROR)
        self.h.lib.host_update_power(0)
        self.h.lib.host_update_power(1)
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 1,
                         "power restoration must not clear a latched hardware fault")
        self.assertEqual(self.h.lib.host_status(), STATUS_ERROR,
                         "a latched hardware fault must not be recovered by power return")


if __name__ == "__main__":
    unittest.main()
