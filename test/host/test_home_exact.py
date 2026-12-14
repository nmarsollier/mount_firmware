"""Host tests — HOME returns to the origin (MA10 High model + Fine correction).

HOME (SLEW_TO 0,0) runs the bulk of the move at the High resolution with the hybrid chopper,
then applies a residual correction at the existing Fine configuration to land on the
Fine-representable destination.  The origin is reached exactly whenever it is representable from
the start position; otherwise HOME lands on the nearest Fine-lattice position without fabricating
a false origin.  HOME never rejects a reachable request.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING, CHOP_HYBRID

MOTOR_OK = 0
MOTOR_ERR_NOT_READY = 3

# Operational limits installed by the harness (host_main.c).
RA_LO_DEG, RA_HI_DEG = -100.0, 100.0
DEC_LO_DEG, DEC_HI_DEG = -150.0, 150.0


def _round_to_multiple(v, m):
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    res = q * m
    return -res if v < 0 else res


def _reachable(distance, quantum, lo, hi, start):
    snapped = _round_to_multiple(distance, quantum)
    dest = start + snapped
    if dest > hi:
        snapped = ((hi - start) // quantum) * quantum
    elif dest < lo:
        snapped = -(((start - lo) // quantum) * quantum)
    return snapped


class HomeExactTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _canonical(self, deg):
        return self.h.lib.host_deg_to_steps(deg)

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

    def test_home_exact_from_high_grid_multiple(self):
        q = self.h.high_quantum()
        for ra, dec in ((q, 0), (2 * q, -q), (0, 3 * q)):
            self._home_and_assert_origin(ra, dec)

    def test_home_from_origin_is_noop(self):
        self._home_and_assert_origin(0, 0)

    def test_home_off_fine_grid_start_lands_on_fine_lattice(self):
        # A start off the Fine grid (only reachable by re-referencing, never by real motion)
        # cannot reach the exact origin: HOME lands on the nearest Fine-lattice position and
        # never fabricates a false origin.
        h = self.h
        q = self.h.high_quantum()
        fine_q = h.canonical_microsteps() // h.fine_mres()
        if q <= fine_q:
            self.skipTest("Fine and High grids coincide")
        start = q + 1   # off both the High and Fine grids
        expected = start + _reachable(-start, fine_q, self._canonical(RA_LO_DEG),
                                      self._canonical(RA_HI_DEG), start)
        h.lib.host_set_ra_steps(start)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "HOME must land on the nearest Fine-lattice position, not a false origin")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_fine_corrects_fine_grid_offset(self):
        # A start offset from the High grid by a Fine-quantum multiple (the residual real Fine
        # continuous motion leaves behind) is corrected to the exact origin by the final
        # Fine-resolution move.
        h = self.h
        q = self.h.high_quantum()
        fine_q = h.canonical_microsteps() // h.fine_mres()
        if q <= fine_q:
            self.skipTest("Fine and High grids coincide")
        start = q + fine_q   # a High-grid point plus one Fine quantum
        h.lib.host_set_ra_steps(start)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0,
                         "HOME must correct the Fine-grid offset to the exact origin")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_short_slew_then_home(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_to(0.5, 0.0, 1), 0)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 2), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0,
                         "HOME after a High-grid slew must return exactly to the origin")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_large_distance_uses_hybrid_chopper(self):
        h = self.h
        q = self.h.high_quantum()
        steps = round(12.0 / h.deg_per_step())
        steps -= steps % q   # an exact multiple of the High quantum
        h.lib.host_set_ra_steps(steps)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), 0)
        self.assertEqual(h.lib.host_chop_mode(), CHOP_HYBRID,
                         "HOME must use the hybrid chopper")
        h.wait_status(STATUS_READY, timeout=60.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ── SET_HOME (unchanged reference-establishment semantics) ──

    def test_set_home_rejected_while_slewing(self):
        h = self.h
        h.lib.host_slew_to(20.0, 0.0, 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "SET_HOME must not stop the slew")
        h.lib.host_motors_stop()
        h.lib.host_wait_idle()

    def test_set_home_from_rest_references_origin(self):
        h = self.h
        h.lib.host_set_ra_steps(100)
        h.lib.host_set_dec_steps(-50)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_ra_steps(), 0, "SET_HOME must re-reference RA to zero")
        self.assertEqual(h.lib.host_dec_steps(), 0, "SET_HOME must re-reference DEC to zero")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_set_home_rejected_while_tracking(self):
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
        h = self.h
        h.lib.host_update_power(0)
        h.lib.host_update_power(1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_position_uncertain(), 1)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_position_uncertain(), 0, "SET_HOME must clear uncertainty")
        self.assertEqual(h.lib.host_status(), STATUS_READY)


if __name__ == "__main__":
    unittest.main()
