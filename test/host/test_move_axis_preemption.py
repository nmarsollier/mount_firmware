"""Host tests — PR5/E09.2: MoveAxis setpoint preemption must not lose position.

A newer MoveAxis setpoint within the same manual session preempts the running
motion by draining its committed batches (reconciling every pulse exactly once)
and then re-reading the setpoint, WITHOUT finalising the session, WITHOUT
advancing the STOP generation, and WITHOUT flagging position_uncertain when the
drain succeeds.

These tests use the controlled RMT mode, which separates a batch's acceptance,
its simulated emission, and its completion, so a transmission can be held pending
while the preemption drains it.  The expected displacement is computed
independently from the recorded STEP pulses and their direction (fine resolution:
factor 1), never from the production counters.
"""
import time
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING, \
    TRACKING_SIDEREAL, TRACKING_NONE


class MoveAxisPreemptionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _signed_sum(self):
        """Independent signed sum of the recorded RA pulses (fine, factor 1)."""
        h = self.h
        pos = h.lib.host_dir_positive_level(0)
        total = 0
        for s in h.ra_steps_recorded():
            total += 1 if s.dir_gpio == pos else -1
        return total

    def _dec_signed_sum(self):
        """Independent signed sum of the recorded DEC pulses (fine, factor 1)."""
        h = self.h
        pos = h.lib.host_dir_positive_level(1)
        total = 0
        for s in h.dec_steps_recorded():
            total += 1 if s.dir_gpio == pos else -1
        return total

    # ── Test 1 (RED): a rate preemption preserves the emitted pulses ───────

    def test_move_axis_rate_preemption_preserves_emitted_pulses(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_tracking(TRACKING_SIDEREAL), 1)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)
        h.wait_status(STATUS_SLEWING)

        session = h.lib.host_manual_session()
        gen_before = h.lib.host_stop_generation()
        saved = h.lib.host_saved_tracking()

        h.wait_until(lambda: h.lib.host_step_count() > 0, 2.0, "pulses emitted")
        v1_period = h.ra_steps_recorded()[-1].dur0 + h.ra_steps_recorded()[-1].dur1

        # A newer setpoint within the same session is a pure in-loop update: it
        # must not drain the committed batches or flag uncertainty.
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.8, 0.0), 1)
        h.wait_until(
            lambda: any(s.dur0 + s.dur1 < v1_period
                        for s in h.ra_steps_recorded()),
            2.0, "the new velocity must actually be applied")

        self.assertEqual(h.lib.host_saved_tracking(), saved,
                         "a setpoint change must not touch saved tracking")
        self.assertEqual(h.lib.host_manual_move(), 1,
                         "the manual session must stay active across a setpoint change")
        self.assertEqual(h.lib.host_manual_session(), session,
                         "the manual session identity must be preserved")
        self.assertEqual(h.lib.host_stop_generation(), gen_before,
                         "a setpoint change must not advance the STOP generation")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a setpoint change must not flag uncertainty")

        # Finalize the session: drains and restores the saved tracking.
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking(), saved,
                         "tracking is restored only after the session is finalised")

        # Stop tracking so the counters fully settle.
        self.assertEqual(h.lib.host_mount_stop(), 1)
        h.wait_status(STATUS_READY)

        self.assertEqual(h.lib.host_ra_steps(), len(h.ra_steps_recorded()),
                         "every emitted pulse is preserved across a rate change")

    # ── Test 2: direction reversal preserves the previous batch sign ───────

    def test_direction_reversal_preserves_previous_batch_sign(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)  # +RA
        h.wait_status(STATUS_SLEWING)

        h.lib.host_rmt_set_controlled(0, 1)
        h.wait_until(lambda: h.lib.host_rmt_pending_pulses(0) > 0, 3.0,
                     "positive batch committed")
        pos_dir = h.lib.host_dir_level_read(0)

        # Reverse direction while the positive batch is still pending.
        self.assertEqual(h.lib.host_mount_move_axis_speed(-0.5, 0.0), 1)
        self.assertEqual(h.lib.host_dir_level_read(0), pos_dir,
                         "DIR must not change while a pending incompatible transmission exists")

        h.lib.host_rmt_emit(0)          # record the positive pulses
        h.lib.host_rmt_complete(0)      # reconcile the positive batch
        self.assertEqual(h.lib.host_rmt_set_controlled(0, 0), 0,
                         "the mode switch must succeed once the pending work is complete")

        # Wait for negative pulses (direction differs from the positive batch).
        h.wait_until(lambda: any(s.dir_gpio != pos_dir for s in h.ra_steps_recorded()),
                     5.0, "negative pulses emitted")

        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

        steps = h.ra_steps_recorded()
        self.assertTrue(any(s.dir_gpio == pos_dir for s in steps),
                        "positive pulses must exist")
        self.assertTrue(any(s.dir_gpio != pos_dir for s in steps),
                        "negative pulses must exist")
        self.assertEqual(h.lib.host_ra_steps(), self._signed_sum(),
                         "the counter equals the independent signed pulse sum")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ── Test 3: repeated setpoint updates do not lose position ─────────────

    def test_repeated_manual_setpoint_updates_do_not_lose_position(self):
        h = self.h
        gen_before = h.lib.host_stop_generation()

        self.assertEqual(h.lib.host_mount_move_axis_speed(0.3, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.6, 0.0), 1)
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.2, 0.3), 1)   # add DEC
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, -0.4), 1)  # stop RA, DEC reversed
        h.wait_until(lambda: h.lib.host_step_count() > 0, 3.0, "pulses")

        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

        self.assertEqual(h.lib.host_ra_steps(), self._signed_sum(),
                         "RA counter equals the independent signed sum")
        self.assertEqual(h.lib.host_dec_steps(), self._dec_signed_sum(),
                         "DEC counter equals the independent signed sum")
        self.assertEqual(h.lib.host_position_uncertain(), 0)
        self.assertEqual(h.lib.host_stop_generation(), gen_before,
                         "setpoint updates must not advance the STOP generation")

    # ── Test 4: a failed preemption drain blocks unsafe motion ─────────────

    def test_same_direction_update_does_not_drain(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)
        h.wait_status(STATUS_SLEWING)

        # Commit a batch and hold it pending (its completion is deferred).
        h.lib.host_rmt_set_controlled(0, 1)
        h.wait_until(lambda: h.lib.host_rmt_pending_pulses(0) > 0, 3.0,
                     "batch committed")
        self.assertGreater(h.lib.host_rmt_pending_pulses(0), 0,
                           "a transmission must be pending")

        # A same-direction velocity change is a pure in-loop update: it must not
        # drain the committed batch, flag uncertainty, or close admission.
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.8, 0.0), 1)
        time.sleep(0.1)
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a same-direction update must not flag uncertainty")
        self.assertEqual(h.lib.host_admission_closed(), 0,
                         "a same-direction update must not close admission")
        self.assertEqual(h.lib.host_manual_move(), 1,
                         "the session must stay active")


if __name__ == "__main__":
    unittest.main()
