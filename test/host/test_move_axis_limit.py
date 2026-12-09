"""Host tests — MoveAxis global speed limit (MA05).

Continuous manual motion accepts any signed rate up to the profile-owned manual
ceiling (mount_profile.max_manual_dps, 2 deg/s) inclusive, and REJECTS a setpoint
whose magnitude exceeds it — it is never silently clamped.  The approved interface
speeds (2x..256x sidereal) are all inside that range.
"""
import unittest

from harness import Harness, SIDEREAL_DPS


class MoveAxisLimitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _set(self, ra, dec):
        return self.h.lib.host_mount_move_axis_speed(ra, dec)

    def test_accepts_up_to_limit_inclusive(self):
        for v in (2.0, -2.0, 1.999, -1.999):
            self.assertEqual(self._set(v, 0.0), 1, f"ra={v}")
            self.assertEqual(self._set(0.0, v), 1, f"dec={v}")
        self.assertEqual(self._set(0.0, 0.0), 1)  # release

    def test_rejects_above_limit(self):
        for v in (2.01, -2.01, 3.0, -3.0):
            self.assertEqual(self._set(v, 0.0), 0, f"ra={v} must be rejected")
            self.assertEqual(self._set(0.0, v), 0, f"dec={v} must be rejected")

    def test_rejects_non_finite(self):
        for v in (float("nan"), float("inf"), float("-inf")):
            self.assertEqual(self._set(v, 0.0), 0, f"ra={v} must be rejected")
            self.assertEqual(self._set(0.0, v), 0, f"dec={v} must be rejected")

    def test_accepts_arbitrary_intermediate_values(self):
        for v in (0.001, 0.37, 1.414):
            self.assertEqual(self._set(v, 0.0), 1, f"ra={v}")
            self.assertEqual(self._set(-v, 0.0), 1, f"ra={-v}")
        self.assertEqual(self._set(0.0, 0.0), 1)

    def test_predefined_sidereal_speeds_within_limit(self):
        # 2x, 8x, 32x, 128x and 256x sidereal are all below 2 deg/s and are
        # valid continuous rates (the interface options, not a firmware list).
        for mult in (2, 8, 32, 128, 256):
            v = SIDEREAL_DPS * mult
            self.assertLess(v, 2.0, f"{mult}x sidereal must be < 2 deg/s")
            self.assertEqual(self._set(v, 0.0), 1, f"{mult}x sidereal = {v}")
        self.assertEqual(self._set(0.0, 0.0), 1)

    def test_mres_sized_for_continuous_dimensioning_and_fixed(self):
        # The manual session reserves the pulse budget for the profile-owned
        # continuous dimensioning speed, so any setpoint up to the manual ceiling
        # needs no mid-session resolution change; the resolution stays fixed at the
        # approved per-profile value (NRM 16 / BFT 8 / Monturita 128).
        expected = self.h.continuous_mres()
        self.assertEqual(self._set(0.5, 0.0), 1)
        self.assertEqual(self.h.lib.host_microsteps_active(), expected)
        self.assertEqual(self._set(1.5, 0.0), 1)   # update within the session
        self.assertEqual(self.h.lib.host_microsteps_active(), expected)
        self.assertEqual(self._set(-2.0, 0.0), 1)  # reversal within the session
        self.assertEqual(self.h.lib.host_microsteps_active(), expected)
        self.assertEqual(self._set(0.0, 0.0), 1)

    def test_chopper_stays_stealth_through_manual_session(self):
        # StealthChop (0) is fixed for the whole manual session: valid updates,
        # reversals and rejected setpoints must never change it.
        self.assertEqual(self._set(0.5, 0.3), 1)
        self.assertEqual(self.h.lib.host_chop_mode(), 0)
        self.assertEqual(self._set(1.5, 1.2), 1)    # valid update
        self.assertEqual(self.h.lib.host_chop_mode(), 0)
        self.assertEqual(self._set(-2.0, -1.0), 1)  # reversal
        self.assertEqual(self.h.lib.host_chop_mode(), 0)
        self.assertEqual(self._set(3.0, 0.0), 0)    # invalid both-axis (one axis)
        self.assertEqual(self.h.lib.host_chop_mode(), 0)
        self.assertEqual(self.h.lib.host_mount_move_axis_rate(1, 2.5), 0)  # invalid single
        self.assertEqual(self.h.lib.host_chop_mode(), 0)
        self.assertEqual(self._set(0.0, 0.0), 1)

    # ── admission: an invalid setpoint leaves the session untouched ────
    def test_invalid_setpoint_from_rest_starts_nothing(self):
        # From rest, an out-of-range setpoint is rejected and does not open a
        # manual session nor change the boot resolution.
        boot_mres = self.h.lib.host_microsteps_active()
        self.assertEqual(self._set(3.0, 0.0), 0)
        self.assertEqual(self._set(0.0, -3.0), 0)
        self.assertEqual(self.h.lib.host_manual_move(), 0)
        self.assertEqual(self.h.lib.host_microsteps_active(), boot_mres)

    def test_invalid_both_axis_update_preserves_active_session(self):
        # A rejected both-axis update must not alter either admitted setpoint, the
        # resolution, the chopper, or the manual session, and must not remain
        # pending.  Start with BOTH axes moving, then try to change both (RA
        # invalid, DEC valid).
        self.assertEqual(self._set(1.0, 0.7), 1)
        mres = self.h.lib.host_microsteps_active()
        chop = self.h.lib.host_chop_mode()
        self.assertEqual(self.h.lib.host_manual_move(), 1)
        self.assertEqual(self._set(3.0, 1.5), 0)   # RA invalid → whole request rejected
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)
        self.assertEqual(self.h.lib.host_chop_mode(), chop)
        self.assertAlmostEqual(self.h.lib.host_ra_speed(), 1.0, places=6)
        self.assertAlmostEqual(self.h.lib.host_dec_speed(), 0.7, places=6)
        self.assertEqual(self.h.lib.host_manual_move(), 1)
        # The rejected setpoint is not pending: a later valid update applies.
        self.assertEqual(self._set(0.5, 0.4), 1)
        self.assertAlmostEqual(self.h.lib.host_ra_speed(), 0.5, places=6)
        self.assertAlmostEqual(self.h.lib.host_dec_speed(), 0.4, places=6)
        self.assertEqual(self._set(0.0, 0.0), 1)

    def test_invalid_single_axis_update_preserves_other_axis(self):
        # A rejected single-axis update must not change that axis, the other
        # axis, the resolution, the chopper or the session.
        self.assertEqual(self.h.lib.host_mount_move_axis_rate(0, 1.0), 1)
        self.assertEqual(self.h.lib.host_mount_move_axis_rate(1, 0.7), 1)
        mres = self.h.lib.host_microsteps_active()
        chop = self.h.lib.host_chop_mode()
        self.assertEqual(self.h.lib.host_mount_move_axis_rate(0, 3.0), 0)  # invalid RA
        self.assertEqual(self.h.lib.host_microsteps_active(), mres)
        self.assertEqual(self.h.lib.host_chop_mode(), chop)
        self.assertAlmostEqual(self.h.lib.host_ra_speed(), 1.0, places=6)
        self.assertAlmostEqual(self.h.lib.host_dec_speed(), 0.7, places=6)
        self.assertEqual(self.h.lib.host_manual_move(), 1)
        self.assertEqual(self._set(0.0, 0.0), 1)


if __name__ == "__main__":
    unittest.main()
