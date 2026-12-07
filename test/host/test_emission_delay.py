"""Host tests — deterministic emission-delay protection (E448).

The virtual host clock (host_time.c, advanced by the gptimer mock) lets a test
fast-forward simulated time with host_advance_us, deterministically exercising the
production GEN_FAULT_EMISSION_DELAY path in gen_timer_isr instead of depending on
accidental OS scheduling delays.

The recovery ceiling is GEN_MAX_RECOVERY_TICKS = 200 emission ticks (5 ms); the ISR
faults only when elapsed > 200.  The clock advances one timer tick per ISR (12.5 us at
80 kHz), so an injection of `us` microseconds yields exactly `elapsed = (us + 25) / 25`
at the next emission phase: 4975 us -> 200 (no fault), 5000 us -> 201 (fault).  This is
exact and phase-independent because the fractional 12.5 us period is represented without
cumulative drift.
"""
import time
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING, STATUS_ERROR


class EmissionDelayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def test_below_recovery_ceiling_no_fault(self):
        # A simulated delay below the 5 ms recovery ceiling must not fault and the
        # slew must complete normally.
        h = self.h
        rc = h.lib.host_enqueue_slew(5.0, 5.0, 4.0)
        self.assertEqual(rc, 1, h.state_summary())
        h.wait_status(STATUS_SLEWING)
        h.lib.host_advance_us(4000)   # (4000 + 25) / 25 = 161 emission ticks, below 200
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_gen_fault(), 0)
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_at_boundary_no_fault(self):
        # 4975 us + the 25 us nominal emission period == 5000 us == 200 elapsed ticks,
        # which is the largest non-faulting value (the ISR faults only when elapsed > 200).
        h = self.h
        rc = h.lib.host_enqueue_slew(5.0, 0.0, 4.0)
        self.assertEqual(rc, 1, h.state_summary())
        h.wait_status(STATUS_SLEWING)
        h.lib.host_advance_us(4975)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_gen_fault(), 0)
        self.assertEqual(h.lib.host_has_hardware_fault(), 0)

    def test_above_recovery_ceiling_fault(self):
        # A delay above the ceiling must latch GEN_FAULT_EMISSION_DELAY, stop both
        # axes, preserve the executed positions, emit no further STEP, and propagate to
        # the motors-layer ERROR state.
        h = self.h
        rc = h.lib.host_enqueue_slew(5.0, 5.0, 4.0)
        self.assertEqual(rc, 1, h.state_summary())
        h.wait_status(STATUS_SLEWING)
        h.lib.host_advance_us(8000)   # (8000 + 25) / 25 = 321 emission ticks, above 200
        h.wait_status(STATUS_ERROR, timeout=30.0)
        h.lib.host_wait_idle()

        # Fault identity and propagation.
        self.assertEqual(h.lib.host_has_hardware_fault(), 1)
        self.assertEqual(h.lib.host_gen_fault(), 1)
        self.assertEqual(h.lib.host_fault_reason(), 1, "GEN_FAULT_EMISSION_DELAY")

        # Positions remain authoritative (no reference loss).
        self.assertEqual(h.lib.host_position_uncertain(), 0)

        # Executed positions and STEP count are frozen after the fault latches.
        ra_after = h.lib.host_ra_steps()
        dec_after = h.lib.host_dec_steps()
        steps_after = h.lib.host_step_count()
        time.sleep(0.05)   # allow any spurious emission to surface
        self.assertEqual(h.lib.host_ra_steps(), ra_after,
                         "RA executed position must not change after the fault")
        self.assertEqual(h.lib.host_dec_steps(), dec_after,
                         "DEC executed position must not change after the fault")
        self.assertEqual(h.lib.host_step_count(), steps_after,
                         "no STEP must be emitted after the fault latches")


if __name__ == "__main__":
    unittest.main()
