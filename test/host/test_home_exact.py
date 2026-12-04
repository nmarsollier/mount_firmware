"""Host tests — HOME lands exactly on the origin from any reachable position.

HOME requests the slew ceiling and then refines the resolution until the quantum
divides both axis displacements.  A position that is a multiple of 2 but not of
the nominal HOME quantum (e.g. 2, 6, 10) forces a refinement; an odd position is
not representable even at MRES 128 and must be rejected, not silently quantized.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING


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
        self.assertEqual(h.lib.host_home(), 1)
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
        self.assertEqual(h.lib.host_enqueue_slew(0.5, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_home(), 1)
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
        self.assertEqual(h.lib.host_home(), 0, "an odd position must be rejected")
        self.assertEqual(h.lib.host_ra_steps(), 1, "no partial trajectory may be published")
        self.assertEqual(h.lib.host_status(), STATUS_READY, "mount must return to READY after rejection")

    def test_home_large_distance_uses_slew_chopper_and_lands_exact(self):
        # A HOME whose displacement exceeds gentle_distance_deg shares the Slew
        # chopper policy, so it runs in SpreadCycle (1), and still lands exactly
        # on the origin.  The position is quantized to the even canonical grid so
        # every profile can represent it.
        h = self.h
        steps = round(12.0 / h.deg_per_step())
        if steps % 2 != 0:
            steps += 1
        h.lib.host_set_ra_steps(steps)
        self.assertEqual(h.lib.host_home(), 1)
        self.assertEqual(h.lib.host_chop_mode(), 1, "large HOME must use SpreadCycle")
        h.wait_status(STATUS_READY, timeout=60.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_short_distance_uses_stealth_and_lands_exact(self):
        # A short HOME (below gentle_distance_deg) keeps StealthChop (0).
        h = self.h
        h.lib.host_set_ra_steps(2)   # a couple of canonical steps
        self.assertEqual(h.lib.host_home(), 1)
        self.assertEqual(h.lib.host_chop_mode(), 0, "short HOME must keep StealthChop")
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)


if __name__ == "__main__":
    unittest.main()
