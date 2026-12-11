"""Host tests — fixed mechanical configuration validation (MA09 CP1).

The three fixed configurations (Fine/Dynamic/Slew) pin a resolution and a maximum
velocity.  These tests verify, against independent expected values and the firmware's
own pulse-budget source of truth, that the compiled profile is feasible, that each
configuration's maximum STEP rate fits the normal budget, and that the parameterized
validation core rejects invalid tuples: unsupported resolutions, a non-finest Fine
resolution, non-positive/non-finite velocities, an over-budget ceiling, a Dynamic
capacity below Fine, and a manual ceiling above the Dynamic ceiling.
"""
import unittest

from harness import Harness, PROFILE, STATUS_ERROR


# Independent expected fixed configurations per profile (not read from the firmware).
EXPECTED = {
    "H300": {"fine_mres": 128, "fine_max_dps": 0.26, "dynamic_mres": 16,
             "slew_mres": 8, "dynamic_max_dps": 2.5, "slew_max_dps": 6.0,
             "max_manual_dps": 2.0},
    "bft": {"fine_mres": 128, "fine_max_dps": 0.26, "dynamic_mres": 8,
            "slew_mres": 8, "dynamic_max_dps": 2.5, "slew_max_dps": 4.0,
            "max_manual_dps": 2.0},
    "monturita": {"fine_mres": 128, "fine_max_dps": 0.26, "dynamic_mres": 128,
                  "slew_mres": 16, "dynamic_max_dps": 2.5, "slew_max_dps": 20.0,
                  "max_manual_dps": 2.0},
}


class FixedConfigValidationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()
        cls.exp = EXPECTED[PROFILE]

    def _step_hz(self, speed_dps, mres):
        """STEP rate (Hz) for `speed_dps` at resolution `mres`, reproducing the
        firmware's exact float order (steps_per_dps = gear_ratio / full_step_deg)."""
        steps_per_dps = self.h.lib.host_gear_ratio() / self.h.lib.host_full_step_deg()
        return speed_dps * steps_per_dps * mres

    def _validate(self, **overrides):
        args = dict(
            fine_mres=self.exp["fine_mres"],
            fine_max_dps=self.exp["fine_max_dps"],
            dynamic_mres=self.exp["dynamic_mres"],
            slew_mres=self.exp["slew_mres"],
            dynamic_max_dps=self.exp["dynamic_max_dps"],
            slew_max_dps=self.exp["slew_max_dps"],
            max_manual_dps=self.exp["max_manual_dps"],
            gear_ratio=self.h.lib.host_gear_ratio(),
            full_step_deg=self.h.lib.host_full_step_deg(),
        )
        args.update(overrides)
        return self.h.fixed_config_validate_for(
            args["fine_mres"], args["fine_max_dps"], args["dynamic_mres"],
            args["slew_mres"], args["dynamic_max_dps"], args["slew_max_dps"],
            args["max_manual_dps"], args["gear_ratio"], args["full_step_deg"])

    def test_compiled_profile_fixed_config_valid(self):
        self.assertTrue(self.h.fixed_config_validate(),
                        f"profile={PROFILE} fixed configuration is infeasible")

    def test_each_configuration_fits_pulse_budget(self):
        budget = self.h.pulse_budget_hz()
        for name, speed, mres in (
                ("Fine", self.exp["fine_max_dps"], self.exp["fine_mres"]),
                ("Dynamic", self.exp["dynamic_max_dps"], self.exp["dynamic_mres"]),
                ("Slew", self.exp["slew_max_dps"], self.exp["slew_mres"])):
            hz = self._step_hz(speed, mres)
            self.assertLessEqual(hz, budget,
                                 f"{PROFILE} {name} STEP rate {hz} exceeds budget {budget}")

    def test_unsupported_mres_rejected(self):
        for bad in (0, 1, 3, 6, 96, 256):
            for field in ("fine_mres", "dynamic_mres", "slew_mres"):
                self.assertFalse(self._validate(**{field: bad}),
                                 f"{field}={bad} must be rejected")

    def test_fine_must_be_finest_resolution(self):
        # REF02/D-MA09-07: Fine is the finest resolution; a coarser Fine loses
        # final-position representability and must be rejected.
        for bad in (64, 8):
            self.assertFalse(self._validate(fine_mres=bad),
                             f"fine_mres={bad} must be rejected")

    def test_non_positive_or_non_finite_velocity_rejected(self):
        for bad in (0.0, -0.26, float("nan"), float("inf")):
            for field in ("fine_max_dps", "dynamic_max_dps", "slew_max_dps",
                          "max_manual_dps"):
                self.assertFalse(self._validate(**{field: bad}),
                                 f"{field}={bad} must be rejected")

    def test_mechanical_scale_inputs_validated_independently(self):
        # Zero / negative / non-finite scale inputs must be rejected even when their
        # quotient would be positive (a negative/negative pair yields a positive ratio).
        for gear in (0.0, -1.0, float("nan"), float("inf")):
            self.assertFalse(self._validate(gear_ratio=gear),
                             f"gear_ratio={gear} must be rejected")
        for full_step in (0.0, -0.9, float("nan"), float("inf")):
            self.assertFalse(self._validate(full_step_deg=full_step),
                             f"full_step_deg={full_step} must be rejected")
        gear = self.h.lib.host_gear_ratio()
        full_step = self.h.lib.host_full_step_deg()
        self.assertFalse(self._validate(gear_ratio=-gear, full_step_deg=-full_step),
                         "negative/negative scale must be rejected")

    def test_budget_boundary(self):
        # A synthetic unit scale (1 step per dps) makes the budget boundary exact:
        # 156.25 dps at 128 microsteps is exactly 20000 Hz, and 157.0 dps exceeds it.
        base = dict(fine_mres=128, dynamic_mres=16, slew_mres=8,
                    dynamic_max_dps=200.0, slew_max_dps=200.0, max_manual_dps=2.0,
                    gear_ratio=1.0, full_step_deg=1.0)
        self.assertTrue(self._validate(fine_max_dps=156.25, **base),
                        "156.25 dps (exact budget) must be accepted")
        self.assertFalse(self._validate(fine_max_dps=157.0, **base),
                         "157.0 dps (over budget) must be rejected")

    def test_dynamic_capacity_below_fine_rejected(self):
        self.assertFalse(self._validate(dynamic_max_dps=0.1),
                         "dynamic_max_dps < fine_max_dps must be rejected")

    def test_manual_ceiling_above_dynamic_rejected(self):
        self.assertFalse(self._validate(max_manual_dps=3.0),
                         "max_manual_dps > dynamic_max_dps must be rejected")

    def test_equality_boundaries_accepted(self):
        # Dynamic capacity equal to Fine capacity (with a manual ceiling that still
        # fits), and the manual ceiling equal to the Dynamic ceiling, are admissible.
        self.assertTrue(self._validate(dynamic_max_dps=self.exp["fine_max_dps"],
                                       max_manual_dps=self.exp["fine_max_dps"]),
                        "dynamic_max_dps == fine_max_dps must be accepted")
        self.assertTrue(self._validate(max_manual_dps=self.exp["dynamic_max_dps"]),
                        "max_manual_dps == dynamic_max_dps must be accepted")


class FixedConfigInitGuardTests(unittest.TestCase):
    """The non-recoverable initialization-failure lifecycle (CP1-R R02).

    The `motors_init()` guard (which latches a hardware fault when the compiled fixed
    configuration is infeasible) is not itself exercised by the host harness — `motors_init.c`
    is excluded from the host build because it defines `motors_state`/`motors_state_lock`, which
    the harness redefines.  These tests exercise the mechanism the guard relies on, through the
    production `motors_enter_hardware_fault` / `motors_update_power` entry points: the fault latch
    is permanent and is not cleared by the power-restoration path.  The 3-line guard wiring is
    verified by code review and by the ESP-IDF build/boot at the owner's acceptance step.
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
        # Re-asserting the fault must not clear it.
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 1)

    def test_hardware_fault_not_recovered_by_power_restoration(self):
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_status(), STATUS_ERROR)
        # Power loss then return: a latched hardware fault is not a recoverable
        # power-loss condition, so the mount must stay in ERROR.
        self.h.lib.host_update_power(0)
        self.h.lib.host_update_power(1)
        self.assertEqual(self.h.lib.host_has_hardware_fault(), 1,
                         "power restoration must not clear a latched hardware fault")
        self.assertEqual(self.h.lib.host_status(), STATUS_ERROR,
                         "a latched hardware fault must not be recovered by power return")


if __name__ == "__main__":
    unittest.main()
