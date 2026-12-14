"""REF02.2B — step-generator pure logic tests (motors_step_generator.c).

Compiles the pure state machine standalone and drives it tick-by-tick with a
mock emitter.  Covers persistent position, DIR-from-error reversal, velocity /
slope change, PulseGuide and limits.  No GPTimer, GPIO or RTOS.
"""
import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

H = 25e-6          # 40 kHz emission tick
Q_ONE = 1 << 36


class StepGeneratorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        lib = Path(cls.tmp.name) / "step_generator.so"
        subprocess.run([
            "cc", "-shared", "-fPIC", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(ROOT / "test/host/stubs"), "-I" + str(ROOT / "main"), "-I" + str(ROOT / "main/motors"), "-I" + str(ROOT / "main/tmc"), "-I" + str(ROOT / "main/profiles"),
            str(ROOT / "main/motors/motors_curve.c"),
            str(ROOT / "main/motors/motors_step_generator.c"),
            str(ROOT / "test/host/step_generator_driver.c"),
            "-lm", "-o", str(lib),
        ], check=True)
        cls.lib = C.CDLL(str(lib))
        cls.lib.gen_driver_init.restype = C.c_int
        cls.lib.gen_driver_load_trajectory.argtypes = [C.c_int64, C.c_double, C.c_double,
                                                       C.c_double, C.c_uint32]
        cls.lib.gen_driver_load_trajectory.restype = C.c_int
        cls.lib.gen_driver_load_velocity.argtypes = [C.c_double, C.c_double, C.c_uint32]
        cls.lib.gen_driver_load_velocity.restype = C.c_int
        cls.lib.gen_driver_guide.argtypes = [C.c_int64, C.c_int64]
        cls.lib.gen_driver_guide.restype = C.c_int
        cls.lib.gen_driver_set_limits.argtypes = [C.c_int64, C.c_int64]
        cls.lib.gen_driver_step.argtypes = [C.c_int64]
        cls.lib.gen_driver_step.restype = C.c_int
        cls.lib.gen_driver_falling.restype = None
        cls.lib.gen_driver_stop.restype = None
        cls.lib.gen_driver_set_max_pending.argtypes = [C.c_int64]
        cls.lib.gen_driver_set_max_pending.restype = None
        cls.lib.gen_driver_load_transition.argtypes = [C.c_int64, C.c_int64, C.c_int64, C.c_uint32]
        cls.lib.gen_driver_load_transition.restype = C.c_int
        for name in ("executed", "pending", "n_total", "d1"):
            getattr(cls.lib, "gen_driver_" + name).restype = C.c_int64
        for name in ("pulse_count", "last_dir", "dir", "pulse_high", "running", "finish"):
            getattr(cls.lib, "gen_driver_" + name).restype = C.c_int

    def setUp(self):
        self.lib.gen_driver_init()

    # ── helpers ──
    def load(self, distance, v_max=64000.0, accel=64000.0, quantum=1):
        return self.lib.gen_driver_load_trajectory(distance, v_max, accel, H, quantum)

    def step(self, n=1):
        self.lib.gen_driver_step(n)

    def tick(self):
        """One emission opportunity: step then simulate the falling edge."""
        self.lib.gen_driver_step(1)
        self.lib.gen_driver_falling()

    def drive(self, n):
        for _ in range(n):
            self.tick()

    def drive_finite(self, dest, quantum):
        """Drive enough ticks to complete a finite move + trailing emission."""
        n_total = self.lib.gen_driver_n_total()
        self.drive(n_total + abs(dest) // quantum + 10)

    # ── tests ──
    def test_pulse_count_exact_canonical(self):
        for dest in (100, 500, 1000, -500, -1000):
            self.setUp()
            self.assertEqual(self.load(dest), 1, dest)
            self.drive_finite(dest, 1)
            self.assertEqual(self.lib.gen_driver_executed(), dest, dest)

    def test_pulse_count_quantized(self):
        # E33: the destination must be a multiple of the quantum; multiples emit
        # exactly dest/quantum pulses.
        for dest in (64, 640, -640):
            for q in (1, 8, 64):
                self.setUp()
                self.assertEqual(self.load(dest, quantum=q), 1, (dest, q))
                self.drive_finite(dest, q)
                self.assertEqual(self.lib.gen_driver_executed(), dest, (dest, q))
                self.assertEqual(self.lib.gen_driver_pulse_count(), abs(dest) // q, (dest, q))

    def test_direction_from_error(self):
        self.assertEqual(self.load(500), 1)
        self.drive_finite(500, 1)
        self.assertEqual(self.lib.gen_driver_dir(), 1)
        self.assertEqual(self.lib.gen_driver_last_dir(), 1)

    def test_position_persistent(self):
        # executed is NOT reset on a new load (E05).
        self.assertEqual(self.load(100), 1)
        self.drive_finite(100, 1)
        self.assertEqual(self.lib.gen_driver_executed(), 100)
        self.assertEqual(self.load(50), 1)
        self.drive_finite(50, 1)
        self.assertEqual(self.lib.gen_driver_executed(), 150)

    def test_velocity_continuous(self):
        v = 8000.0   # 8000 steps/s
        self.assertEqual(self.lib.gen_driver_load_velocity(v, H, 1), 1)
        self.drive(4000)   # 4000 ticks * 25 us = 0.1 s
        self.assertAlmostEqual(self.lib.gen_driver_executed(), v * 0.1, delta=2)

    def test_slope_change_continuity(self):
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(2000)   # 0.05 s at 8000 steps/s -> 400 steps
        self.assertEqual(self.lib.gen_driver_load_velocity(-4000.0, H, 1), 1)
        self.drive(2000)   # 0.05 s at -4000 steps/s -> -200 steps from 400
        self.assertAlmostEqual(self.lib.gen_driver_executed(), 200, delta=2)

    def test_reversal_autonomous(self):
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(2000)
        self.assertEqual(self.lib.gen_driver_dir(), 1)
        # reverse: DIR flips autonomously (E04)
        self.assertEqual(self.lib.gen_driver_load_velocity(-8000.0, H, 1), 1)
        self.drive(4000)
        self.assertEqual(self.lib.gen_driver_dir(), -1)

    def test_pulse_guide(self):
        # velocity 0 base + a guide of 1 step/tick for 100 ticks -> 100 steps,
        # emitted one pulse per tick, then frozen after expiry.
        self.assertEqual(self.lib.gen_driver_load_velocity(0.0, H, 1), 1)
        self.assertEqual(self.lib.gen_driver_guide(self.q(1.0), 100), 1)
        self.drive(200)
        self.assertEqual(self.lib.gen_driver_executed(), 100)
        # after expiry the displacement freezes
        self.drive(200)
        self.assertEqual(self.lib.gen_driver_executed(), 100)

    def test_limits_clamp(self):
        self.lib.gen_driver_set_limits(0, 2000)
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(4000)   # would be ~800 steps, but clamped to 2000
        self.assertLessEqual(self.lib.gen_driver_executed(), 2000)

    def test_open_velocity_finishes_at_limit(self):
        # E88: an open (non-finite) axis stops exactly at the limit, leaving no
        # recoverable debt (executed == limit, pending == 0).
        self.lib.gen_driver_set_limits(0, 2000)
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(20000)   # ~4000 steps requested, clamped at 2000
        self.assertEqual(self.lib.gen_driver_running(), 0)       # stopped
        self.assertEqual(self.lib.gen_driver_finish(), 2)        # GEN_FINISH_LIMIT
        self.assertEqual(self.lib.gen_driver_executed(), 2000)   # exactly at the limit
        self.assertEqual(self.lib.gen_driver_pending(), 0)       # no abandoned debt

    def test_guide_pushing_to_limit_does_not_finish(self):
        # E88: a PulseGuide actively pushing the axis to a limit must not latch a
        # permanent stop; the axis keeps running (clamped) while the guide lasts.
        self.lib.gen_driver_set_limits(0, 100)
        self.assertEqual(self.lib.gen_driver_load_velocity(0.0, H, 1), 1)
        self.assertEqual(self.lib.gen_driver_guide(self.q(1.0), 200), 1)
        self.drive(150)   # guide drives the axis to 100 (clamped) while still active
        self.assertEqual(self.lib.gen_driver_executed(), 100)
        self.assertEqual(self.lib.gen_driver_running(), 1)       # NOT finished
        self.assertEqual(self.lib.gen_driver_finish(), 0)        # GEN_FINISH_NONE

    def test_stop_cancels(self):
        self.assertEqual(self.load(1000), 1)
        self.drive(200)
        self.lib.gen_driver_stop()
        executed = self.lib.gen_driver_executed()
        self.assertEqual(self.lib.gen_driver_dir(), 0)
        self.drive(200)
        self.assertEqual(self.lib.gen_driver_executed(), executed)

    def test_no_burst_on_delay(self):
        self.assertEqual(self.load(1000), 1)
        self.lib.gen_driver_step(5000)
        self.assertLessEqual(self.lib.gen_driver_pulse_count(), 1)

    # ── E10–E16 regressions ──
    def test_stop_preserves_pulse_state(self):
        # E10: STOP cancels the math but preserves the electrical pulse state and
        # the applied DIR, so the hardware can finish the falling edge.
        self.assertEqual(self.load(1000), 1)
        for _ in range(10000):
            self.step(1)
            if self.lib.gen_driver_pulse_high():
                break
        self.assertEqual(self.lib.gen_driver_pulse_high(), 1)
        self.lib.gen_driver_stop()
        self.assertEqual(self.lib.gen_driver_pulse_high(), 1)   # preserved
        self.assertEqual(self.lib.gen_driver_dir(), 1)          # DIR preserved

    def test_finite_finalization(self):
        # E11: a finite trajectory finishes (running -> false, DESTINATION).
        self.assertEqual(self.load(500), 1)
        self.drive_finite(500, 1)
        self.assertEqual(self.lib.gen_driver_running(), 0)
        self.assertEqual(self.lib.gen_driver_finish(), 1)  # GEN_FINISH_DESTINATION

    def test_stop_then_new_after_guide(self):
        # E13: STOP cancels the guide; a new trajectory does not re-apply the
        # historical guide displacement.
        self.assertEqual(self.lib.gen_driver_load_velocity(0.0, H, 1), 1)
        self.assertEqual(self.lib.gen_driver_guide(self.q(1.0), 100), 1)
        self.drive(120)
        executed = self.lib.gen_driver_executed()
        self.lib.gen_driver_stop()
        self.assertEqual(self.lib.gen_driver_load_velocity(0.0, H, 1), 1)
        self.drive(100)
        self.assertEqual(self.lib.gen_driver_executed(), executed)   # no re-apply

    def test_invalid_limits_preserved(self):
        # E16: an invalid limit config leaves the existing limits untouched.
        self.lib.gen_driver_set_limits(0, 2000)
        self.lib.gen_driver_set_limits(2000, 0)   # invalid: min >= max
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(4000)
        self.assertLessEqual(self.lib.gen_driver_executed(), 2000)   # old limit active

    def test_overflow_fault(self):
        # E15: a huge velocity overflows the accumulator -> step returns false.
        self.assertEqual(self.lib.gen_driver_load_velocity(1e12, H, 1), 1)
        faulted = False
        for _ in range(20):
            if self.lib.gen_driver_step(1) == 0:
                faulted = True
                break
        self.assertTrue(faulted)

    # ── E19/E22 regressions ──
    def test_consecutive_moves_from_nonzero(self):
        # E19: consecutive moves from a non-zero position; the finish is
        # DESTINATION (not LIMIT) because the relative displacement is compared,
        # never the absolute executed.
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.drive(1000)
        base = self.lib.gen_driver_executed()
        self.assertGreater(base, 0)
        self.lib.gen_driver_stop()       # E33: the axis must be at rest first
        self.assertEqual(self.load(100), 1)
        self.drive_finite(100, 1)
        self.assertEqual(self.lib.gen_driver_executed(), base + 100)
        self.assertEqual(self.lib.gen_driver_finish(), 1)   # DESTINATION

    def test_finite_rejected_on_active_axis(self):
        # E33: a finite trajectory requires rest; loading while a velocity is
        # active is rejected.
        self.assertEqual(self.lib.gen_driver_load_velocity(8000.0, H, 1), 1)
        self.assertEqual(self.load(100), 0)   # rejected (axis running)

    def test_destination_non_multiple_rejected(self):
        # E33: a displacement not a multiple of the quantum is rejected.
        self.assertEqual(self.load(100, quantum=8), 0)   # 100 % 8 != 0
        self.assertEqual(self.load(96, quantum=8), 1)    # 96 % 8 == 0

    def test_finish_distinguishes_limit(self):
        # E19: a finite move truncated by a limit -> finish == LIMIT.
        self.lib.gen_driver_set_limits(0, 100)
        self.assertEqual(self.load(500), 1)
        self.drive_finite(500, 1)
        self.assertEqual(self.lib.gen_driver_executed(), 100)
        self.assertEqual(self.lib.gen_driver_finish(), 2)   # LIMIT

    def test_debt_limit_no_emission(self):
        # E22: pending debt beyond the recovery ceiling faults before emitting.
        self.lib.gen_driver_set_max_pending(50 * Q_ONE)
        self.assertEqual(self.lib.gen_driver_load_velocity(1e6, H, 1), 1)
        faulted = False
        for _ in range(20):
            if self.lib.gen_driver_step(1) == 0:
                faulted = True
                break
        self.assertTrue(faulted)

    # ── E26/E27 regressions ──
    def test_guide_rejected_during_finite(self):
        # E26: PulseGuide is rejected while a finite trajectory is active.
        self.assertEqual(self.load(500), 1)
        self.assertEqual(self.lib.gen_driver_guide(self.q(1.0), 100), 0)

    def test_quantum_out_of_range_rejected(self):
        # E29: quantum >= 2^27 (quantum*Q_ONE would overflow int64) is rejected.
        self.assertEqual(self.load(500, quantum=(1 << 27)), 0)
        self.assertEqual(self.load(500, quantum=(1 << 28)), 0)
        self.assertEqual(self.lib.gen_driver_load_velocity(1000.0, H, (1 << 27)), 0)

    # ── Velocity-transition curve (MA10 CP3) ────────────────────────────────

    def test_transition_small_not_rejected(self):
        # A sub-magnitude velocity change yields a single-tick curve, never a rejection.
        self.assertEqual(self.lib.gen_driver_load_transition(0, 5, 10, 1), 1)
        self.assertEqual(self.lib.gen_driver_n_total(), 1)

    def test_transition_non_divisible_ticks(self):
        # v0=100 -> v1=155 at d2_mag=10: ceil(55/10)=6 ticks, |d2| = round(55/6)=9 <= 10.
        self.assertEqual(self.lib.gen_driver_load_transition(100, 155, 10, 1), 1)
        self.assertEqual(self.lib.gen_driver_n_total(), 6)

    def test_transition_reversal_direction(self):
        # A reversal decelerates through zero and accelerates to the opposite-sign terminal
        # velocity (not the original sign).
        self.assertEqual(self.lib.gen_driver_load_transition(100, -100, 10, 1), 2)
        n = self.lib.gen_driver_n_total()
        self.assertEqual(n, 20)   # 10 decel + 10 accel ticks
        self.drive(n)
        self.assertEqual(self.lib.gen_driver_d1(), -100)
        self.assertEqual(self.lib.gen_driver_running(), 1)

    def test_transition_continuation_no_stop(self):
        # A nonzero terminal velocity continues as an open velocity after the curve expires,
        # with the generator velocity snapped to the requested terminal velocity.
        self.assertEqual(self.lib.gen_driver_load_transition(0, 100, 10, 1), 1)
        n = self.lib.gen_driver_n_total()
        self.assertEqual(n, 10)
        self.drive(n + 5)   # past the curve end
        self.assertEqual(self.lib.gen_driver_d1(), 100)
        self.assertEqual(self.lib.gen_driver_running(), 1)

    def test_transition_controlled_stop(self):
        # A zero terminal velocity stops the axis (DESTINATION finish) once the curve expires
        # and the executed position settles; it is never left running at zero velocity.
        self.assertEqual(self.lib.gen_driver_load_transition(100, 0, 10, 1), 1)
        n = self.lib.gen_driver_n_total()
        self.assertEqual(n, 10)
        self.drive(n + 5)
        self.assertEqual(self.lib.gen_driver_running(), 0)
        self.assertEqual(self.lib.gen_driver_finish(), 1)   # GEN_FINISH_DESTINATION

    @staticmethod
    def q(v):
        return int(v * Q_ONE)


if __name__ == "__main__":
    unittest.main()
