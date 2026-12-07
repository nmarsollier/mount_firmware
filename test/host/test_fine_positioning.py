"""Host tests — generalized fine positioning (ASTRO01.7.1).

A finite slew reaches its definitive canonical destination through a primary
displacement at the speed-policy resolution plus, when the primary grid is coarser
than the finest, an internal fine correction at the finest resolution (MRES 128,
quantum 2).  The definitive destination is the closest representable position to the
clamped target on the finest-resolution grid anchored at the actual executed start.
HOME reaches the exact canonical origin, and an unrepresentable (odd) origin is
rejected rather than approximated.

Fixtures are built from the profile's mechanical scale (never fixed angular
destinations), so the tests exercise their intended behaviour on every profile; a
scenario that is physically impossible on a profile (a fine correction when the
primary grid is already the finest) is skipped with an explicit reason.  Expected
destinations are computed with the non-mutating firmware conversion, so no helper
ever moves the mount under test.
"""
import unittest

from harness import (Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING,
                     STATUS_ERROR, TRACKING_SIDEREAL, TRACKING_NONE)

# Operational limits installed by the harness (host_main.c).
RA_LO_DEG, RA_HI_DEG = -100.0, 100.0
DEC_LO_DEG, DEC_HI_DEG = -150.0, 150.0


def _round_to_multiple(v, m):
    """Replica of the firmware's round-to-nearest-multiple (half up)."""
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    res = q * m
    return -res if v < 0 else res


def _reachable(distance, quantum, lo, hi, start):
    """Replica of the firmware's reachable_distance(): snap inside [lo, hi]."""
    snapped = _round_to_multiple(distance, quantum)
    dest = start + snapped
    if dest > hi:
        snapped = ((hi - start) // quantum) * quantum
    elif dest < lo:
        snapped = -(((start - lo) // quantum) * quantum)
    return snapped


class FinePositioningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _canonical(self, deg):
        """Non-mutating canonical step count for `deg` (the exact firmware
        conversion), so expected-destination calculation never disturbs the mount."""
        return self.h.lib.host_deg_to_steps(deg)

    def _definitive(self, axis, target_deg, start_steps=0):
        """The definitive destination: the closest representable position to the
        target on the finest-resolution grid anchored at `start_steps`, clamped to
        the axis limits."""
        lo = self._canonical(RA_LO_DEG if axis == 0 else DEC_LO_DEG)
        hi = self._canonical(RA_HI_DEG if axis == 0 else DEC_HI_DEG)
        target = self._canonical(target_deg)
        return start_steps + _reachable(target - start_steps, 2, lo, hi, start_steps)

    def _target_deg(self, predicate, base=20.0, max_k=128):
        """A degree near `base` whose canonical step count satisfies `predicate`,
        found by nudging the base degree by whole canonical steps.  Uses the exact
        firmware conversion so it is deterministic and never disturbs the mount."""
        step = self.h.deg_per_step()
        for k in range(0, max_k):
            for sign in (1.0, -1.0):
                deg = base + sign * k * step
                if predicate(self.h.lib.host_deg_to_steps(deg)):
                    return deg
        raise AssertionError(f"no degree near {base} satisfies the predicate")

    def _target_off_grid(self, primary_q):
        """A degree whose primary and definitive destinations differ, so a fine
        correction is genuinely required (checked directly, not by residue class)."""
        lo = self._canonical(RA_LO_DEG)
        hi = self._canonical(RA_HI_DEG)
        return self._target_deg(
            lambda t: _reachable(t, primary_q, lo, hi, 0)
                      != _reachable(t, 2, lo, hi, 0))

    def _target_on_grid(self, primary_q):
        """A degree whose primary and definitive destinations coincide, so no fine
        correction is required (checked directly, not by residue class)."""
        lo = self._canonical(RA_LO_DEG)
        hi = self._canonical(RA_HI_DEG)
        return self._target_deg(
            lambda t: _reachable(t, primary_q, lo, hi, 0)
                      == _reachable(t, 2, lo, hi, 0))

    # ── exact destination, direction and magnitude ──

    def test_slew_lands_exact_representable_destination(self):
        # An odd canonical target is not representable even at MRES 128 (quantum
        # 2); the fine correction lands on the closest even position.
        h = self.h
        speed = 4.0
        target_deg = self._target_deg(lambda t: t % 2 == 1)
        self.assertEqual(self._canonical(target_deg) % 2, 1, "fixture: odd target")
        expected = self._definitive(0, target_deg)
        self.assertEqual(expected % 2, 0, "the definitive destination must be even")

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the final position must be the definitive destination")
        self.assertEqual(h.lib.host_dec_steps(), 0,
                         "a pure-RA slew must not move DEC")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must keep the reference valid")

    def test_negative_slew_lands_exact_direction_and_magnitude(self):
        h = self.h
        speed = 4.0
        target_deg = self._target_deg(lambda t: t % 2 == 1, base=-20.0)
        expected = self._definitive(0, target_deg)
        self.assertLess(expected, 0, "the fixture must land on the negative side")

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a negative slew must land on the exact negative destination")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_independent_destinations_on_both_axes(self):
        # Two distinct targets produce independent definitive destinations per axis.
        h = self.h
        speed = 4.0
        ra_deg = self._target_deg(lambda t: t % 2 == 1, base=20.0)
        dec_deg = self._target_deg(lambda t: t % 2 == 1, base=10.0)
        expected_ra = self._definitive(0, ra_deg)
        expected_dec = self._definitive(1, dec_deg)

        self.assertEqual(h.lib.host_enqueue_slew(ra_deg, dec_deg, speed), 1)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected_ra,
                         "RA must land on its own definitive destination")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec,
                         "DEC must land on its own definitive destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ── fine correction required vs not required ──

    def test_fine_correction_when_target_off_primary_grid(self):
        # A target whose primary and definitive destinations differ leaves a
        # residual: the primary runs at a coarser MRES, then the fine correction
        # reconfigures to MRES 128.  The fixture selects the target by directly
        # checking primary_destination != definitive_destination.  When the primary
        # grid is already the finest (primary_q == 2), no fine correction can ever
        # be required.
        h = self.h
        speed = 4.0
        mres = self.h.microsteps_select(speed)   # expected primary MRES (trapezoid peak == speed)
        primary_q = self.h.canonical_microsteps() // mres

        if primary_q > 2:
            target_deg = self._target_off_grid(primary_q)
        else:
            target_deg = self._target_deg(lambda t: t % 2 == 1)
        target = self._canonical(target_deg)
        expected = self._definitive(0, target_deg)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        primary_mres = h.lib.host_microsteps_active()
        self.assertEqual(primary_mres, mres,
                         "the actual primary resolution must match the fixture's assumption")

        if primary_q > 2:
            lo = self._canonical(RA_LO_DEG)
            hi = self._canonical(RA_HI_DEG)
            primary = _reachable(target, primary_q, lo, hi, 0)
            self.assertNotEqual(primary, expected,
                                "fixture: the primary leaves a nonzero residual")

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the final position must be the definitive destination")
        if primary_q > 2:
            self.assertEqual(h.lib.host_microsteps_active(), 128,
                             "the fine correction must run at the finest resolution")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_no_fine_correction_when_primary_is_exact(self):
        # A target whose primary and definitive destinations coincide is reached
        # directly by the primary: no fine correction runs, so the resolution stays
        # at the primary MRES.
        h = self.h
        speed = 4.0
        mres = self.h.microsteps_select(speed)
        primary_q = self.h.canonical_microsteps() // mres
        target_deg = self._target_on_grid(primary_q)
        target = self._canonical(target_deg)
        expected = self._definitive(0, target_deg)
        primary = _reachable(target, primary_q,
                             self._canonical(RA_LO_DEG), self._canonical(RA_HI_DEG), 0)
        self.assertEqual(primary, expected,
                         "fixture: the primary lands on the definitive")

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the primary must reach the definitive destination directly")
        self.assertEqual(h.lib.host_microsteps_active(), mres,
                         "no fine correction must keep the primary resolution")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ── exact HOME ──

    def test_home_exact_from_even(self):
        h = self.h
        h.lib.host_set_ra_steps(6)
        h.lib.host_set_dec_steps(-4)
        self.assertEqual(h.lib.host_home(), 1)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "RA must return exactly to HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "DEC must return exactly to HOME")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_home_odd_rejected(self):
        h = self.h
        h.lib.host_set_ra_steps(1)
        self.assertEqual(h.lib.host_home(), 0, "an odd position must be rejected")
        self.assertEqual(h.lib.host_ra_steps(), 1,
                         "no partial trajectory may be published")
        self.assertEqual(h.lib.host_status(), STATUS_READY,
                         "the mount must return to READY after rejection")

    # ── failure and cancellation ──

    def test_failed_fine_correction_latches_fault(self):
        # A slew whose odd target requires a fine correction, with the MRES switch
        # forced to fail after the primary resolution is committed.  The failed
        # correction must be reported as a fault, never as success.
        h = self.h
        speed = 4.0
        primary_q = self.h.canonical_microsteps() // self.h.microsteps_select(speed)
        if primary_q == 2:
            self.skipTest("fine correction cannot be exercised on a profile whose "
                          "primary grid is already the finest (primary_q == 2)")
        target_deg = self._target_off_grid(primary_q)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.lib.host_tmc_set_microsteps_fail(1)
        h.wait_status(STATUS_ERROR, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_has_hardware_fault(), 1,
                         "a failed fine correction must latch a hardware fault")
        self.assertEqual(h.lib.host_tracking(), TRACKING_NONE,
                         "a failed correction must not restore tracking")

    def test_stop_before_fine_correction_no_fault(self):
        # STOP during the primary cancels the whole operation: no fine correction,
        # no spurious fault, and the reference stays valid.  The cancelled
        # destination is legitimately not reached.
        h = self.h
        self.assertEqual(h.lib.host_enqueue_slew(50.0, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_mount_stop(), 1)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_has_hardware_fault(), 0,
                         "STOP must not manufacture a hardware fault")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a graceful STOP must preserve the reference")
        self.assertNotEqual(h.lib.host_ra_steps(), self._definitive(0, 50.0),
                            "the cancelled slew must not reach its destination")

    def test_no_stale_correction_after_cancellation(self):
        # A cancelled slew (fine correction pending) must not leak its residual
        # into a subsequent operation: the fresh slew reaches its own definitive
        # destination, computed from the actual executed start after the STOP.
        h = self.h
        self.assertEqual(h.lib.host_enqueue_slew(50.0, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_mount_stop(), 1)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_status(), STATUS_READY)

        start = h.lib.host_ra_steps()
        target_deg, speed = 20.0, 4.0
        expected = self._definitive(0, target_deg, start_steps=start)
        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a fresh slew must reach its own destination, no stale correction")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ── global stop on an unexpected limit (D18) ──

    def test_unexpected_limit_stops_both_axes(self):
        # RA has a short trajectory and DEC a long one.  An unexpected generator
        # limit injected onto RA makes it finish with LIMIT while DEC still has
        # remaining movement; the coordinator must stop DEC too (D18), cancel the
        # pending fine correction, and not restore tracking.
        h = self.h
        self.assertEqual(h.lib.host_mount_tracking(TRACKING_SIDEREAL), 1)
        h.wait_status(STATUS_TRACKING)

        self.assertEqual(h.lib.host_enqueue_slew_rates(10.0, 50.0, 4.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_gen_set_ra_max_limit(5.0)   # inject RA generator limit below its target

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking(), TRACKING_NONE,
                         "an unexpected limit must not restore tracking")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0,
                         "an unexpected limit is not a hardware fault")
        self.assertLess(h.lib.host_ra_steps(), self._canonical(6.0),
                        "RA must stop at/below the injected limit")
        self.assertLess(h.lib.host_dec_steps(), self._canonical(50.0),
                        "DEC must be stopped before reaching its destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "executed positions remain authoritative")


if __name__ == "__main__":
    unittest.main()
