"""Host tests — MoveAxis / PulseGuide interaction (checkpoint 2, D28/§12).

A valid nonzero MoveAxis cancels all active PulseGuide components on both axes, after
validating the complete post-cancellation candidate; a zero MoveAxis cancels only the
selected axis's manual component.  PulseGuide requires maintained tracking with no active
manual component on either axis and is rejected with INVALID_STATE otherwise, never
deferred or queued.  These tests drive the production entry points directly.
"""
import time
import unittest

from harness import Harness

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_NOT_READY = 3
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_PARKED = 5

STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_PARKED = 3
STATUS_ERROR = 4


class MoveAxisGuideInteractionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)

    def _tracking(self, ra_dps=0.5, dec_dps=0.0, op_id=1):
        return self.h.lib.host_tracking_start(ra_dps, dec_dps, op_id)

    def _guide(self, axis, offset_dps=0.1, duration_ms=1000):
        return self.h.lib.host_motors_guide(axis, offset_dps, duration_ms)

    def _authorize(self, axis, velocity, auth_id):
        return self.h.lib.host_move_axis_authorize(axis, velocity, auth_id)

    # ── MoveAxis priority: a nonzero MoveAxis cancels active guides ──────────

    def test_moveaxis_cancels_ra_guide(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "RA guide cancelled by MoveAxis")

    def test_moveaxis_cancels_dec_guide(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(1), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "DEC guide cancelled by MoveAxis")

    def test_moveaxis_cancels_simultaneous_guides(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(self._guide(1), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "both guides cancelled by MoveAxis")

    def test_moveaxis_cross_axis_cancellation(self):
        # A MoveAxis on RA cancels an active guide on the other axis too.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(1), MOTOR_OK)   # DEC guide
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)  # RA manual
        self.assertEqual(h.lib.host_guiding(), 0, "DEC guide cancelled by RA MoveAxis")

    def test_moveaxis_cross_axis_cancellation_dec_to_ra(self):
        # A MoveAxis on DEC cancels an active guide on RA (both directions covered).
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)   # RA guide
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(1, 0.5, 42), MOTOR_OK)  # DEC manual
        self.assertEqual(h.lib.host_guiding(), 0, "RA guide cancelled by DEC MoveAxis")

    def test_invalid_moveaxis_preserves_guides(self):
        # A malformed (non-finite) MoveAxis is rejected and preserves the guides.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_guiding(), 1, "guide preserved")

    def test_invalid_moveaxis_preserves_simultaneous_guides(self):
        # A malformed (non-finite) MoveAxis is rejected and preserves simultaneous guiding.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(self._guide(1), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, float("nan"), 42), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_guiding(), 1, "both guides preserved")

    def test_moveaxis_promotes_when_base_plus_manual_exceeds_ceiling(self):
        # A manual velocity individually within range promotes to High when its combination with the
        # base exceeds the Fine ceiling.  A valid nonzero MoveAxis still cancels the guide.
        h = self.h
        ceiling = h.fine_max_velocity_dps()
        self.assertEqual(self._tracking(ceiling - 0.2, 0.0), MOTOR_OK)  # Fine base
        self.assertEqual(self._guide(0, 0.1, 2000), MOTOR_OK)            # Fine-compatible guide
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, ceiling, 42), MOTOR_OK)     # promotes to High
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled by a valid MoveAxis")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "authorization established")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 1, "manual applied")
        h.wait_until(lambda: h.lib.host_continuous_config() == 1, 5.0, "promoted to High")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), 2.0 * ceiling - 0.2, places=6,
                               msg="effective = base + manual, promoted not saturated")

    def test_moveaxis_promotes_above_fine(self):
        # A manual velocity above the Fine ceiling promotes to High, and the valid nonzero MoveAxis
        # cancels the active guide.
        h = self.h
        self.assertEqual(self._tracking(0.004, 0.0), MOTOR_OK)   # Fine
        self.assertEqual(self._guide(0, 0.1, 1000), MOTOR_OK)    # Fine-compatible guide
        self.assertEqual(h.lib.host_guiding(), 1)
        above = h.fine_max_velocity_dps() * 1.5
        self.assertEqual(self._authorize(0, above, 42), MOTOR_OK)  # promotes, not rejected
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled by a valid MoveAxis")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "authorization established")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 1, "manual applied")
        h.wait_until(lambda: h.lib.host_continuous_config() == 1, 5.0, "promoted to High")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), 0.004 + above, places=6,
                               msg="effective velocity preserved at the requested rate")

    def test_moveaxis_candidate_validation_uses_post_cancellation(self):
        # The candidate is validated against the components that remain after cancellation:
        # base + manual fits the High ceiling, even though base + manual + guide would exceed it
        # if the guide stayed.  base + guide fits the Fine ceiling, so the guide is valid first.
        h = self.h
        fine = h.fine_max_velocity_dps()
        high = h.high_max_velocity_dps()
        base = fine * 0.4
        guide = fine * 0.3
        manual = high - base - guide * 0.5
        self.assertEqual(self._tracking(base, 0.0), MOTOR_OK)     # base (within Fine)
        self.assertEqual(self._guide(0, guide, 2000), MOTOR_OK)   # base + guide fits Fine
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, manual, 42), MOTOR_OK)  # base + manual fits High
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled")

    # ── zero MoveAxis preserves guides and cancels only the selected axis ────

    def test_zero_moveaxis_preserves_guides(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # redundant zero
        self.assertEqual(h.lib.host_guiding(), 1, "guide preserved by zero MoveAxis")

    def test_zero_moveaxis_cancels_only_selected_axis(self):
        # Zero MoveAxis on RA cancels only RA's manual component; DEC's manual, the base
        # and any guides are preserved.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "RA auth invalidated")
        self.assertEqual(h.lib.host_move_axis_auth_id(1), 43, "DEC auth preserved")

    # ── PulseGuide admission ────────────────────────────────────────────────

    def test_guide_rejected_with_ra_manual(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._guide(1), MOTOR_ERR_NOT_READY)

    def test_guide_rejected_with_dec_manual(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._guide(1), MOTOR_ERR_NOT_READY)

    def test_guide_rejected_with_both_manual(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._authorize(1, 0.5, 43), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._guide(1), MOTOR_ERR_NOT_READY)

    def test_guide_rejected_without_maintained_tracking(self):
        h = self.h
        # READY (no session) → no maintained tracking.
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)

    def test_guide_rejected_during_moveaxis_session(self):
        # A MoveAxis-initiated (non-maintained) session with a manual component.
        h = self.h
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)

    # ── state admission (D28): TRACKING-maintained admits; SLEWING/PARKED/ERROR reject ──

    def test_guide_rejected_during_slewing(self):
        # During finite positioning there is no maintained tracking: INVALID_STATE, never
        # deferred or queued, and the slew is undisturbed.
        h = self.h
        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "slew undisturbed")
        h.lib.host_motors_stop()
        h.wait_status(STATUS_READY, timeout=30.0)

    def test_guide_rejected_from_parked(self):
        # PARKED has no maintained tracking: rejected, preserving PARKED.
        h = self.h
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_PARKED)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")

    def test_guide_rejected_from_error(self):
        # A latched ERROR rejects the guide with HARDWARE_ERROR, preserving the fault.
        h = self.h
        self.assertEqual(h.lib.host_enter_hardware_fault(), 1)
        self.assertEqual(self._guide(0), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR, "ERROR preserved")

    def test_guide_accepted_with_maintained_tracking_no_manual(self):
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)

    def test_guide_accepted_after_manual_cancelled(self):
        # After every manual component is cancelled, maintained tracking remains and — once the
        # Fine restoration completes — the guide is accepted again.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(self._authorize(0, 0.0, 0), MOTOR_OK)   # cancel the manual (restores Fine)
        h.wait_until(lambda: h.lib.host_continuous_pending_target() == -1, 5.0,
                     "restoration complete")
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)

    def test_guide_rejection_preserves_components(self):
        # A rejected guide preserves base, manual, authorizations and mechanical config.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        mres = h.lib.host_microsteps_active()
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "session preserved")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "auth preserved")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES preserved")

    def test_guide_accepted_after_manual_expiry(self):
        # After the manual authorization expires (not only explicit cancellation), the
        # coordinator removes the manual component while maintained tracking survives, so — once
        # the Fine restoration completes — the guide is accepted again.
        h = self.h
        self.assertEqual(self._tracking(), MOTOR_OK)
        self.assertEqual(self._authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._guide(0), MOTOR_ERR_NOT_READY)
        h.wait_until(lambda: h.lib.host_move_axis_auth_id(0) == 0, 3.0,
                     "manual authorization expired")
        self.assertEqual(h.lib.host_tracking_maintained(), 1, "maintained tracking survives")
        h.wait_until(lambda: h.lib.host_continuous_pending_target() == -1, 5.0,
                     "restoration complete")
        self.assertEqual(self._guide(0), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        h.wait_not_guiding(timeout=5.0)

    def test_guide_cancellation_preserves_position_continuity(self):
        # A partially executed guide, cancelled by MoveAxis, must not produce a backward
        # position jump: the already-emitted guide steps are consolidated, never undone.
        h = self.h
        ceiling = h.fine_max_velocity_dps()
        self.assertEqual(self._tracking(ceiling * 0.4, 0.0), MOTOR_OK)         # base within Fine
        self.assertEqual(self._guide(0, ceiling * 0.4, 2000), MOTOR_OK)        # base+guide < ceiling
        self.assertEqual(h.lib.host_guiding(), 1)
        time.sleep(0.3)   # let the guide emit part of its displacement
        ra_peak = h.lib.host_ra_steps()
        self.assertEqual(self._authorize(0, ceiling * 0.4, 42), MOTOR_OK)      # cancels guide
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled")
        self.assertGreaterEqual(h.lib.host_ra_steps(), ra_peak,
                                "executed position must not jump backward")

    def test_guide_to_manual_transition_observables(self):
        # The guide-to-manual transition preserves the base and operation identity, applies
        # the manual component, and keeps the resolution and chopper fixed.
        h = self.h
        ceiling = h.fine_max_velocity_dps()
        self.assertEqual(self._tracking(ceiling * 0.4, 0.0, op_id=7), MOTOR_OK)  # base within Fine
        self.assertEqual(self._guide(0, ceiling * 0.4, 2000), MOTOR_OK)           # guide
        mres = h.lib.host_microsteps_active()
        self.assertEqual(self._authorize(0, ceiling * 0.4, 42), MOTOR_OK)         # cancels guide, manual
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled")
        self.assertEqual(h.lib.host_operation_id(), 7, "operation identity preserved")
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "authorization established")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 1, "manual component active")
        self.assertAlmostEqual(h.lib.host_ra_velocity_dps(), ceiling * 0.8, places=6,
                               msg="effective velocity = base + manual, both fractions of Fine")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES fixed")


if __name__ == "__main__":
    unittest.main()
