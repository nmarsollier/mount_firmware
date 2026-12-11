"""Host tests — SlewAndTrack composite (ASTRO01.7.4, D17/D33/D29).

The production motors layer admits a complete finite destination + explicit maintained
tracking candidate, runs the generalized finite positioning (fine correction + definitive
verification), then establishes the tracking session locally.  These tests exercise the
production entry points; MOUNT v2 behavior is unchanged.
"""
import time
import unittest

from harness import Harness, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_PARKED = 5
MOTOR_ERR_BUSY = 6
MOTOR_ERR_POSITION_UNCERTAIN = 8

STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_ERROR = 4

TERM_NONE = 0
TERM_COMPLETED = 1
TERM_STOPPED = 2
TERM_LIMIT = 3
TERM_FAULT = 4

# Operational limits installed by the harness (host_main.c).
RA_LO_DEG, RA_HI_DEG = -100.0, 100.0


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


class SlewAndTrackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _sat(self, ra_deg, dec_deg, track_ra, track_dec, op_id):
        return self.h.lib.host_slew_and_track(ra_deg, dec_deg, track_ra, track_dec,
                                              op_id)

    def _wait_move(self, axis):
        getter = self.h.lib.host_ra_steps if axis == 0 else self.h.lib.host_dec_steps
        start = getter()
        self.h.wait_until(lambda: getter() != start, 1.0, f"axis {axis} moves")

    def _canonical(self, deg):
        """Non-mutating canonical step count for `deg` (the exact firmware conversion)."""
        return self.h.lib.host_deg_to_steps(deg)

    def _target_on_grid(self, primary_q, base=20.0):
        """A pure-RA degree whose primary-grid destination coincides with the definitive
        (finest) destination, so the internal fine correction is a no-op and no MRES switch
        precedes the positioning-to-tracking transition."""
        lo = self._canonical(RA_LO_DEG)
        hi = self._canonical(RA_HI_DEG)
        step = self.h.deg_per_step()
        for k in range(128):
            for sign in (1.0, -1.0):
                deg = base + sign * k * step
                t = self._canonical(deg)
                if _reachable(t, primary_q, lo, hi, 0) == _reachable(t, 2, lo, hi, 0):
                    return deg
        raise AssertionError(f"no degree near {base} lands on the primary grid")

    # ── successful operation ─────────────────────────────────────────────────

    def test_successful_positioning_then_tracking(self):
        h = self.h
        self.assertEqual(self._sat(5.0, 3.0, 0.5, -0.3, 42), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_operation_id(), 42)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_termination_reason(), TERM_NONE)

    def test_independent_signed_base_velocities(self):
        # After positioning, the explicit signed base velocities are active on both axes.
        h = self.h
        self.assertEqual(self._sat(5.0, 3.0, 0.5, -0.3, 7), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0 and h.lib.host_dec_steps() != dec0,
                     2.0, "both axes move under their base velocities")
        self.assertGreater(h.lib.host_ra_steps(), ra0, "RA base is positive")
        self.assertLess(h.lib.host_dec_steps(), dec0, "DEC base is negative")

    def test_fine_correction_then_tracking(self):
        # A destination off the primary grid still establishes tracking after fine correction.
        h = self.h
        self.assertEqual(self._sat(4.9, 2.7, 0.5, 0.0, 9), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    # ── initial rejection ────────────────────────────────────────────────────

    def test_invalid_tracking_params_rejected(self):
        h = self.h
        # A non-finite or ceiling-exceeding tracking velocity is rejected before any
        # side effect (the fixed configuration selection is firmware-owned, so there is no
        # caller-owned selection input to reject).
        self.assertEqual(self._sat(5.0, 0.0, float("nan"), 0.0, 1), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._sat(5.0, 0.0, float("inf"), 0.0, 1), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(self._sat(5.0, 0.0, 5.0, 0.0, 1), MOTOR_ERR_OUT_OF_RANGE)
        # No movement or configuration side effect.
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_ra_steps(), 0)

    def test_invalid_destination_rejected(self):
        h = self.h
        self.assertEqual(self._sat(200.0, 0.0, 0.5, 0.0, 1), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_ra_steps(), 0, "no movement")

    def test_rejection_from_parked(self):
        h = self.h
        h.lib.host_motors_park()
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 1), MOTOR_ERR_PARKED)

    def test_admission_from_tracking(self):
        # SLEW_AND_TRACK admits from an active tracking session (the v4 contract supersedes
        # D28): it terminates the previous tracking and positions, then establishes the
        # explicitly requested tracking velocities.
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(SIDEREAL_DPS, 0.0, 1), 0)   # start sidereal tracking
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    # ── E472: finite vs continuous admission ────────────────────────────────

    def test_authorized_move_axis_rejected_during_positioning(self):
        # While the finite phase is active, a renewable manual correction is refused.
        h = self.h
        self.assertEqual(self._sat(5.0, 3.0, 0.5, -0.3, 42), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 1), MOTOR_ERR_BUSY)

    # ── termination ─────────────────────────────────────────────────────────

    def test_stop_during_primary_positioning_no_tracking(self):
        h = self.h
        self.assertEqual(self._sat(20.0, 20.0, 0.5, 0.0, 5), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_positioning_completed(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)

    def test_unexpected_limit_no_tracking(self):
        h = self.h
        self.assertEqual(self._sat(20.0, 0.0, 0.5, 0.0, 6), MOTOR_OK)
        h.lib.host_gen_set_ra_max_limit(0.5)
        # The finite-move limit finish is reported as soon as the axis is clamped and
        # settled (K.3.138 D18 correction), so the wait covers only the time to reach the
        # 0.5° limit, not the full 20° slew.  The pending tracking continuation is dropped.
        h.wait_status(STATUS_READY, timeout=15.0)
        self.assertEqual(h.lib.host_positioning_completed(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "pending tracking continuation dropped; no tracking established")

    def test_later_tracking_fault_preserves_positioning_completed(self):
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 10), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        # A later fault preserves the completed-positioning outcome.
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_termination_reason(), TERM_FAULT)

    def test_tracking_establish_failure_leaves_positioning_incomplete(self):
        # D33/E477: a failure during the positioning-to-tracking transition (the tracking
        # MRES switch) leaves positioning_completed false and records FAULT.  The fixture
        # targets the transition itself, not the fine correction: the destination lands
        # directly on the primary grid (so the fine correction is a no-op and no earlier MRES
        # switch consumes the injected failure), and the fixed Dynamic MRES differs from the
        # fixed Slew MRES so the tracking establishment performs a real (and
        # failable) MRES switch after the injection is armed.
        h = self.h
        max_slew = h.lib.host_max_slew_dps()
        accel = h.lib.host_slew_accel_dps2()
        primary_mres = h.slew_mres()
        track_mres = h.dynamic_mres()
        if track_mres == primary_mres:
            self.skipTest("continuous MRES equals the primary MRES: no transition switch")
        primary_q = h.canonical_microsteps() // primary_mres

        # A destination large enough to reach the cruise where the limits allow it (trapezoid),
        # snapped onto the primary grid so the primary reaches the definitive destination
        # directly (no fine correction).  A fast profile whose trapezoid distance
        # (max_slew_dps² / accel) exceeds the RA operational limit is clamped to the limit: the
        # resulting triangle is still a long, well-observed primary phase that reaches the same
        # tracking-establishment switch.
        base = min(max_slew * max_slew / accel + 5.0, RA_HI_DEG - 5.0)
        target_deg = self._target_on_grid(primary_q, base)
        t = self._canonical(target_deg)
        lo = self._canonical(RA_LO_DEG)
        hi = self._canonical(RA_HI_DEG)
        definitive = _reachable(t, 2, lo, hi, 0)
        self.assertEqual(_reachable(t, primary_q, lo, hi, 0), definitive,
                         "fixture: the primary must land on the definitive grid")

        self.assertEqual(self._sat(target_deg, 0.0, 0.5, 0.0, 15), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), primary_mres,
                         "fixture: the actual primary resolution must match the assumption")
        h.lib.host_tmc_set_microsteps_fail(1)
        h.wait_status(STATUS_ERROR, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), definitive,
                         "finite positioning must reach the definitive destination before "
                         "the tracking establishment fails")
        self.assertEqual(h.lib.host_positioning_completed(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_FAULT)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "a failed transition must not establish tracking")

    # ── lifecycle ───────────────────────────────────────────────────────────

    def test_idle_stop_preserves_outcome(self):
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 11), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        # Stop the tracking session → STOPPED.
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)
        # An idle STOP does not rewrite the outcome.
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)

    def test_legacy_operation_does_not_inherit_slew_and_track_identity(self):
        # E480: a later finite operation must not inherit the SlewAndTrack identity
        # or outcome.
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 42), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_operation_id(), 42)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)
        # A subsequent SLEW_TO establishes its own originating operation identity.
        self.assertEqual(h.lib.host_slew_to(2.0, 0.0, 1), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_operation_id(), 1, "own operation id, not the prior 42")
        self.assertEqual(h.lib.host_termination_reason(), TERM_COMPLETED)

    def test_manual_authorization_during_tracking(self):
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 12), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 13), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 13)

    # ── safety ──────────────────────────────────────────────────────────────

    def test_position_uncertainty_rejected(self):
        h = self.h
        h.lib.host_update_power(0)   # power loss sets position_uncertain
        h.lib.host_update_power(1)   # recover to READY (position_uncertain persists)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 1), MOTOR_ERR_POSITION_UNCERTAIN)

    def test_motors_stop_during_error(self):
        # D25: the internal STOP still terminates movement while ERROR is latched, without
        # clearing the fault latch.
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 14), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        # STOP during ERROR returns HARDWARE_ERROR but leaves the fault latch set.
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_has_hardware_fault(), 1)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    def test_fault_not_overwritten_by_stop(self):
        # E478: an ordinary STOPPED publication must not overwrite a FAULT that already
        # invalidated the operation.
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 20), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(h.lib.host_termination_reason(), TERM_FAULT)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_termination_reason(), TERM_FAULT,
                         "STOP must not overwrite FAULT")

    def test_move_axis_from_rest_resets_lifecycle(self):
        # E480: a MoveAxis-initiated session from REST is a new principal operation and must
        # not inherit a prior SlewAndTrack identity or positioning result.
        h = self.h
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 42), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_operation_id(), 42)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 1), MOTOR_OK)
        self.assertEqual(h.lib.host_operation_id(), 1,
                         "MoveAxis from REST establishes its originating authorization id "
                         "(D30/D33/E491)")
        self.assertEqual(h.lib.host_positioning_completed(), 0)


if __name__ == "__main__":
    unittest.main()
