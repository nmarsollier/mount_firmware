"""Host tests — HOME lands exactly on the origin from any reachable position.

HOME requests the slew ceiling; the primary displacement is followed by an internal
fine correction at the finest resolution (MRES 128) that removes the residual, so the
origin is reached exactly.  An odd position is not representable even at MRES 128 and
must be rejected, not silently quantized.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING

MOTOR_OK = 0
MOTOR_ERR_NOT_READY = 3


class HomeExactTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _home_and_assert_origin(self, ra, dec):
        h = self.h
        h.lib.host_set_ra_steps(ra)
        h.lib.host_set_dec_steps(dec)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_exact_from_even_not_nominal_multiple(self):
        # Even positions that are not multiples of the nominal HOME quantum force
        # HOME to refine the resolution (finer quantum) to land exactly on zero.
        for ra, dec in ((2, 6), (10, 14), (22, -10), (-2, -18)):
            self._home_and_assert_origin(ra, dec)

    def test_home_exact_from_mixed_ra_dec_requirements(self):
        # RA needs a refinement, DEC is already on the nominal grid.
        self._home_and_assert_origin(2, 0)
        self._home_and_assert_origin(0, 6)

    def test_home_from_origin_is_noop(self):
        self._home_and_assert_origin(0, 0)

    def test_short_slew_then_home_exact(self):
        # Full sequence without injecting a position: a short triangular slew lands
        # on its own grid, then HOME must return exactly to zero from there.
        h = self.h
        self.assertEqual(h.lib.host_slew_to(0.5, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 2), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME after a slew")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME after a slew")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_odd_position_rejected(self):
        # An odd canonical position is not representable even at MRES 128: HOME
        # must reject it safely, leaving the counters unchanged and the mount READY.
        h = self.h
        h.lib.host_set_ra_steps(1)
        self.assertNotEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0,
                            "an odd position must be rejected")
        self.assertEqual(h.lib.host_ra_steps(), 1, "no partial trajectory may be published")
        self.assertEqual(h.lib.host_status(), STATUS_READY, "mount must return to READY after rejection")

    def test_home_large_distance_uses_slew_chopper_and_lands_exact(self):
        # A large HOME displacement uses the fixed Slew chopper policy (SpreadCycle), and
        # still lands exactly on the origin.  The position is quantized to the even
        # canonical grid so every profile can represent it.
        h = self.h
        steps = round(12.0 / h.deg_per_step())
        if steps % 2 != 0:
            steps += 1
        h.lib.host_set_ra_steps(steps)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        self.assertEqual(h.lib.host_chop_mode(), 1, "large HOME must use SpreadCycle")
        h.wait_status(STATUS_READY, timeout=60.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_short_distance_uses_slew_chopper_and_lands_exact(self):
        # MA09 CP5: the Slew configuration is always SpreadCycle, independent of distance; a
        # short HOME still lands exactly on the origin via the final Fine correction.
        h = self.h
        h.lib.host_set_ra_steps(2)   # a couple of canonical steps
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        self.assertEqual(h.lib.host_chop_mode(), 1, "Slew must use SpreadCycle")
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_set_home_rejected_while_slewing(self):
        # SET_HOME requires REST (D28/C.6, E503): during SLEWING it is rejected without
        # stopping the active operation or re-referencing the position.
        h = self.h
        h.lib.host_slew_to(20.0, 0.0, 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "SET_HOME must not stop the slew")
        h.lib.host_motors_stop()
        h.lib.host_wait_idle()

    def test_set_home_from_rest_references_origin(self):
        # SET_HOME from REST re-references the current position to the origin and clears
        # position uncertainty (D25/C.6).
        h = self.h
        h.lib.host_set_ra_steps(100)
        h.lib.host_set_dec_steps(-50)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_ra_steps(), 0, "SET_HOME must re-reference RA to zero")
        self.assertEqual(h.lib.host_dec_steps(), 0, "SET_HOME must re-reference DEC to zero")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_set_home_rejected_while_tracking(self):
        # SET_HOME requires REST (E503/E505): during TRACKING it is rejected without
        # terminating the session or re-referencing the position.  A zero-base-velocity
        # maintained session is used so the executed position stays deterministic.
        h = self.h
        h.lib.host_set_ra_steps(40)
        h.lib.host_set_dec_steps(-30)
        self.assertEqual(h.lib.host_tracking_start(0.0, 0.0, 7), 0)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "SET_HOME must not terminate the tracking session")
        self.assertEqual(h.lib.host_ra_steps(), 40, "reference must be preserved")
        self.assertEqual(h.lib.host_dec_steps(), -30, "reference must be preserved")
        h.lib.host_motors_stop()
        h.lib.host_wait_idle()

    def test_set_home_recovery_from_position_uncertain(self):
        # SET_HOME is the explicit recovery from an established position_uncertain condition
        # while REST and without an active fault (E505/D25).
        h = self.h
        h.lib.host_update_power(0)   # power loss sets position_uncertain
        h.lib.host_update_power(1)   # recover to READY (position_uncertain persists)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_position_uncertain(), 1)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_position_uncertain(), 0, "SET_HOME must clear uncertainty")
        self.assertEqual(h.lib.host_status(), STATUS_READY)


if __name__ == "__main__":
    unittest.main()
