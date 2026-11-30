"""REF02.2A — motion-math core tests (motors_curve.c).

Compiles the experimental core standalone (with UBSan) and checks it against an
independent reference (direct evaluation of P(t)=P0+V0*t+1/2*a*t^2 in double),
plus exact integer comparisons where the arithmetic is identical.  No RMT, RTOS
or hardware is involved.
"""
import ctypes as C
import math
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

Q_ONE = 1 << 36
ULP = 2.0 ** -36
H = 25e-6          # 40 kHz tick


def steps_per_deg(full_step, gear, canonical):
    return canonical * gear / full_step


class CurveMathTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        lib = Path(cls.tmp.name) / "motors_curve.so"
        subprocess.run([
            "cc", "-shared", "-fPIC", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(ROOT / "main"), "-I" + str(ROOT / "main/motors"),
            str(ROOT / "main/motors/motors_curve.c"),
            str(ROOT / "test/host/curve_driver.c"),
            "-lm", "-o", str(lib),
        ], check=True)
        cls.lib = C.CDLL(str(lib))
        cls.lib.curve_driver_q_from_int64.argtypes = [C.c_int64, C.POINTER(C.c_int64)]
        cls.lib.curve_driver_q_from_int64.restype = C.c_int
        cls.lib.curve_driver_q_from_double.argtypes = [C.c_double, C.POINTER(C.c_int64)]
        cls.lib.curve_driver_q_from_double.restype = C.c_int
        cls.lib.curve_driver_q_to_double.argtypes = [C.c_int64]
        cls.lib.curve_driver_q_to_double.restype = C.c_double
        cls.lib.curve_driver_q_round.argtypes = [C.c_int64]
        cls.lib.curve_driver_q_round.restype = C.c_int64
        cls.lib.curve_driver_q_one.restype = C.c_int64
        cls.lib.curve_driver_max_distance.restype = C.c_int64
        cls.lib.curve_driver_q_frac_bits.restype = C.c_int

        cls.lib.curve_driver_advance_set.argtypes = [C.c_int64, C.c_int64]
        cls.lib.curve_driver_advance_p.restype = C.c_int64
        cls.lib.curve_driver_advance_d1.restype = C.c_int64
        cls.lib.curve_driver_advance_n.argtypes = [C.c_int64, C.c_int64]
        cls.lib.curve_driver_advance_n.restype = C.c_int

        cls.lib.curve_driver_plan.argtypes = [C.c_int64, C.c_double, C.c_double,
                                              C.c_double, C.c_double]
        cls.lib.curve_driver_plan.restype = C.c_int
        for name in ("count", "n_total", "disp", "destination", "v_peak"):
            getattr(cls.lib, "curve_driver_" + name).restype = C.c_int64
        for name in ("seg_n", "seg_d1", "seg_d2"):
            getattr(cls.lib, "curve_driver_" + name).argtypes = [C.c_int]
            getattr(cls.lib, "curve_driver_" + name).restype = C.c_int64
        cls.lib.curve_driver_integral.argtypes = [C.c_int64, C.POINTER(C.c_int64)]
        cls.lib.curve_driver_integral.restype = C.c_int
        cls.lib.curve_driver_desired.argtypes = [C.c_int64, C.POINTER(C.c_int64)]
        cls.lib.curve_driver_desired.restype = C.c_int

        cls.lib.curve_driver_guide_reset.restype = None
        cls.lib.curve_driver_guide_start.argtypes = [C.c_int64, C.c_int64, C.c_int64]
        cls.lib.curve_driver_guide_start.restype = C.c_int
        cls.lib.curve_driver_guide_consolidate.argtypes = [C.c_int64]
        cls.lib.curve_driver_guide_consolidate.restype = C.c_int
        cls.lib.curve_driver_guide_displacement.argtypes = [C.c_int64, C.POINTER(C.c_int64)]
        cls.lib.curve_driver_guide_displacement.restype = C.c_int

    # ── helpers ──
    def plan(self, distance, v_max, a_accel, a_decel, h=H):
        return self.lib.curve_driver_plan(distance, v_max, a_accel, a_decel, h)

    def segs(self):
        n = self.lib.curve_driver_count()
        return [(self.lib.curve_driver_seg_n(i),
                 self.lib.curve_driver_seg_d1(i),
                 self.lib.curve_driver_seg_d2(i)) for i in range(n)]

    def integral(self, t):
        out = C.c_int64()
        self.assertEqual(self.lib.curve_driver_integral(t, C.byref(out)), 1, t)
        return out.value

    def desired(self, t):
        out = C.c_int64()
        self.assertEqual(self.lib.curve_driver_desired(t, C.byref(out)), 1, t)
        return out.value

    def guide_displacement(self, now):
        out = C.c_int64()
        self.assertEqual(self.lib.curve_driver_guide_displacement(now, C.byref(out)), 1, now)
        return out.value

    def q(self, v):
        out = C.c_int64()
        self.assertEqual(self.lib.curve_driver_q_from_double(v, C.byref(out)), 1, v)
        return out.value

    @staticmethod
    def velocity(d1, d2, h=H):
        half = d2 // 2 if d2 >= 0 else -((-d2) // 2)
        return (d1 - half) / Q_ONE / h

    @staticmethod
    def accel(d2, h=H):
        return d2 / Q_ONE / (h * h)

    # ── fixed point ──
    def test_q_one_and_precision(self):
        self.assertEqual(self.lib.curve_driver_q_one(), Q_ONE)
        self.assertEqual(self.lib.curve_driver_q_frac_bits(), 36)
        self.assertAlmostEqual(self.lib.curve_driver_q_to_double(Q_ONE), 1.0, places=15)
        self.assertAlmostEqual(self.lib.curve_driver_q_to_double(1), ULP, places=18)

    def test_q_from_int64(self):
        out = C.c_int64()
        for v in (0, 1, -1, -10666, -6400000, (1 << 27) - 1, -((1 << 27) - 1)):
            self.assertEqual(self.lib.curve_driver_q_from_int64(v, C.byref(out)), 1, v)
            self.assertEqual(out.value, v * Q_ONE, v)
        # out of range -> explicit failure, no clamp / no UB
        self.assertEqual(self.lib.curve_driver_q_from_int64(1 << 27, C.byref(out)), 0)
        self.assertEqual(self.lib.curve_driver_q_from_int64(-(1 << 27), C.byref(out)), 0)

    def test_q_from_double_roundtrip(self):
        out = C.c_int64()
        for v in (0.0, 0.5, -0.5, 1.0, -1.0, 0.3375, 10666.6667, 3.1415926535,
                  -10666.6667, 1e-9, -1e-9):
            self.assertEqual(self.lib.curve_driver_q_from_double(v, C.byref(out)), 1, v)
            self.assertAlmostEqual(self.lib.curve_driver_q_to_double(out.value), v, delta=ULP)
        # non-finite and out-of-range -> explicit failure, no zero / no saturation
        for bad in (float("nan"), float("inf"), float("-inf"), 1e30, -1e30,
                    134217728.0, -134217728.0):
            self.assertEqual(self.lib.curve_driver_q_from_double(bad, C.byref(out)), 0, bad)

    def test_q_round_int64(self):
        self.assertEqual(self.lib.curve_driver_q_round(0), 0)
        self.assertEqual(self.lib.curve_driver_q_round(Q_ONE), 1)
        self.assertEqual(self.lib.curve_driver_q_round(-Q_ONE), -1)
        self.assertEqual(self.lib.curve_driver_q_round(Q_ONE // 2), 1)
        self.assertEqual(self.lib.curve_driver_q_round(-Q_ONE // 2), -1)
        self.assertEqual(self.lib.curve_driver_q_round(Q_ONE // 4), 0)
        self.assertEqual(self.lib.curve_driver_q_round(-Q_ONE // 4), 0)

    def test_q_round_int64_extremes(self):
        for q in (2 ** 63 - 1, -2 ** 63, 2 ** 62, -2 ** 62,
                  (2 ** 27 - 1) << 36, -((2 ** 27) << 36)):
            r = self.lib.curve_driver_q_round(q)
            self.assertLessEqual(abs(r), 2 ** 27, q)

    # ── finite-difference advance ──
    def test_advance_linear(self):
        for n in (1, 2, 7, 1000, 100000):
            self.lib.curve_driver_advance_set(0, self.q(3.0))
            self.assertEqual(self.lib.curve_driver_advance_n(0, n), 1)
            self.assertEqual(self.lib.curve_driver_advance_p(), self.q(3.0) * n)

    def test_advance_quadratic_matches_single_tick(self):
        for (p0, d1_0, d2) in ((0, self.q(0.5), self.q(0.001)),
                               (self.q(10), self.q(2.0), -self.q(0.0005)),
                               (0, -self.q(0.5), -self.q(0.001))):
            for n in (1, 2, 3, 10, 100, 1000, 40000):
                self.lib.curve_driver_advance_set(p0, d1_0)
                self.assertEqual(self.lib.curve_driver_advance_n(d2, n), 1, (p0, d1_0, d2, n))
                p_batch = self.lib.curve_driver_advance_p()
                d1_batch = self.lib.curve_driver_advance_d1()
                self.lib.curve_driver_advance_set(p0, d1_0)
                for _ in range(n):
                    self.lib.curve_driver_advance_n(d2, 1)
                self.assertEqual(self.lib.curve_driver_advance_p(), p_batch, (p0, d1_0, d2, n))
                self.assertEqual(self.lib.curve_driver_advance_d1(), d1_batch, (p0, d1_0, d2, n))

    def test_advance_overflow_guard(self):
        self.lib.curve_driver_advance_set(0, 1 << 62)
        self.assertEqual(self.lib.curve_driver_advance_n(1 << 60, 1 << 40), 0)

    # ── finite trajectory planning ──
    def test_zero_distance(self):
        self.assertEqual(self.plan(0, 64000.0, 64000.0, 64000.0), 1)
        self.assertEqual(self.lib.curve_driver_count(), 0)
        self.assertEqual(self.lib.curve_driver_n_total(), 0)
        self.assertEqual(self.lib.curve_driver_disp(), 0)
        self.assertEqual(self.lib.curve_driver_destination(), 0)

    def test_invalid_inputs(self):
        for bad in (float("nan"), float("inf"), -1.0, 0.0):
            self.assertEqual(self.plan(1000, bad, 64000.0, 64000.0), 0)
            self.assertEqual(self.plan(1000, 64000.0, bad, 64000.0), 0)
            self.assertEqual(self.plan(1000, 64000.0, 64000.0, bad), 0)
            self.assertEqual(self.plan(1000, 64000.0, 64000.0, 64000.0, bad), 0)
        self.assertEqual(self.plan(1 << 40, 64000.0, 64000.0, 64000.0), 0)
        self.assertEqual(self.plan(-(1 << 40), 64000.0, 64000.0, 64000.0), 0)

    def test_trapezoidal_structure(self):
        self.assertEqual(self.plan(1066667, 64000.0, 64000.0, 64000.0), 1)
        self.assertEqual(self.lib.curve_driver_count(), 3)
        segs = self.segs()
        ns = [s[0] for s in segs]
        d2s = [s[2] for s in segs]
        self.assertGreater(ns[0], 0)
        self.assertGreater(ns[1], 0)
        self.assertGreater(ns[2], 0)
        self.assertEqual(d2s[1], 0)
        self.assertGreater(d2s[0], 0)
        self.assertLess(d2s[2], 0)

    def test_triangular_structure(self):
        self.assertEqual(self.plan(10667, 64000.0, 64000.0, 64000.0), 1)
        self.assertEqual(self.lib.curve_driver_count(), 2)

    def test_very_short_move(self):
        for dist in (1, 2, 3, 10, 100):
            self.assertEqual(self.plan(dist, 64000.0, 64000.0, 64000.0), 1, dist)
            self.assertEqual(self.lib.curve_driver_destination(), dist)
            self.assertLess(abs(self.lib.curve_driver_disp() - dist * Q_ONE), Q_ONE, dist)

    def test_start_and_end_at_rest(self):
        for (dist, vmax, aa, ad) in ((10667, 64000, 64000, 64000),
                                     (106667, 64000, 64000, 32000),
                                     (-10667, 64000, 64000, 64000)):
            self.assertEqual(self.plan(dist, vmax, aa, ad), 1)
            segs = self.segs()
            n0, d10, d20 = segs[0]
            self.assertEqual(self.velocity(d10, d20), 0.0, segs)
            nL, d1L, d2L = segs[-1]
            d1_final = d1L + nL * d2L
            self.assertLessEqual(abs(self.velocity(d1_final, d2L)),
                                 nL * ULP / H + 1e-6, segs)

    def test_segment_real_velocities(self):
        self.assertEqual(self.plan(1066667, 64000.0, 64000.0, 32000.0), 1)
        segs = self.segs()
        v_peak = self.lib.curve_driver_q_to_double(self.lib.curve_driver_v_peak()) / H
        n0, d10, d20 = segs[0]
        self.assertEqual(self.velocity(d10, d20), 0.0)
        self.assertAlmostEqual(self.velocity(d10 + n0 * d20, d20), v_peak, delta=1.0)
        n1, d11, d21 = segs[1]
        self.assertEqual(d21, 0)
        self.assertAlmostEqual(self.velocity(d11, d21), v_peak, delta=1.0)
        n2, d12, d22 = segs[2]
        self.assertAlmostEqual(self.velocity(d12, d22), v_peak, delta=1.0)
        self.assertLessEqual(abs(self.velocity(d12 + n2 * d22, d22)), n2 * ULP / H + 1e-6)

    def test_no_opposite_sign_increments(self):
        # Every D1 increment of a valid finite trajectory points in the direction
        # of motion: the first and last increment of every segment share the sign
        # of the destination, so the raw integral never reverses.
        spd = steps_per_deg(1.8, 300.0, 64)
        for dest in (10667, -10667, 106667, -106667):
            self.assertEqual(self.plan(dest, 6.0 * spd, 6.0 * spd, 6.0 * spd), 1)
            sign = 1 if dest > 0 else -1
            for n, d1_start, d2 in self.segs():
                first = d1_start
                last = d1_start + (n - 1) * d2
                self.assertGreaterEqual(first * sign, 0, (dest, n, first))
                self.assertGreaterEqual(last * sign, 0, (dest, n, last))

    def test_velocity_continuity(self):
        for (dist, vmax, aa, ad) in ((1066667, 64000, 64000, 64000),
                                     (106667, 64000, 64000, 32000),
                                     (-106667, 64000, 32000, 64000)):
            self.assertEqual(self.plan(dist, vmax, aa, ad), 1)
            segs = self.segs()
            for i in range(len(segs) - 1):
                ni, d1i, d2i = segs[i]
                d1i_end = d1i + ni * d2i
                d1n, d2n = segs[i + 1][1], segs[i + 1][2]
                self.assertLessEqual(
                    abs(self.velocity(d1i_end, d2i) - self.velocity(d1n, d2n)),
                    (ni + 1) * ULP / H + 1e-6, (dist, i))

    def test_peak_within_vmax(self):
        for dist in (10667, 106667, 1066667):
            self.assertEqual(self.plan(dist, 64000.0, 64000.0, 64000.0), 1)
            v_peak = self.lib.curve_driver_q_to_double(self.lib.curve_driver_v_peak()) / H
            self.assertLessEqual(v_peak, 64000.0 * 1.001, dist)

    def test_acceleration_within_limit(self):
        for (dist, vmax, aa, ad) in ((106667, 64000, 64000, 64000),
                                     (106667, 64000, 64000, 32000),
                                     (-106667, 64000, 32000, 64000)):
            self.assertEqual(self.plan(dist, vmax, aa, ad), 1)
            segs = self.segs()
            self.assertLessEqual(abs(self.accel(segs[0][2])), aa * 1.01, (dist, "accel"))
            self.assertLessEqual(abs(self.accel(segs[-1][2])), ad * 1.01, (dist, "decel"))

    def test_very_low_velocity(self):
        for name, (full, gear, can, _, _) in {
                "nrm_ha": (1.8, 300.0, 64, 6.0, 1.0),
                "monturita": (1.8, 4.0, 128, 10.0, 4.0)}.items():
            spd = steps_per_deg(full, gear, can)
            v = 0.004178074 * spd
            a = 6.0 * spd
            dist = int(round(0.01 * spd))
            self.assertEqual(self.plan(dist, v, a, a), 1, name)

    def test_long_asymmetric_ramp(self):
        spd = steps_per_deg(1.8, 300.0, 64)
        dist = int(round(60.0 * spd))
        self.assertEqual(self.plan(dist, 6.0 * spd, 6.0 * spd, 2.0 * spd), 1)
        self.assertEqual(self.lib.curve_driver_count(), 3)

    def test_displacement_within_bound(self):
        for dist in (1, 10, 10667, 106667, 1066667, -106667):
            self.assertEqual(self.plan(dist, 64000.0, 64000.0, 64000.0), 1)
            self.assertEqual(self.lib.curve_driver_destination(), dist)
            error = (self.lib.curve_driver_disp() - dist * Q_ONE) / Q_ONE
            self.assertLess(abs(error), 1.0, (dist, error))

    def test_duration_matches_analytic(self):
        vmax, aa, ad = 64000.0, 64000.0, 64000.0
        for dist in (10667, 106667, 1066667):
            self.assertEqual(self.plan(dist, vmax, aa, ad), 1)
            n_total = self.lib.curve_driver_n_total()
            d = dist
            d_a = vmax * vmax / (2 * aa)
            d_d = vmax * vmax / (2 * ad)
            if d >= d_a + d_d:
                t = vmax / aa + (d - d_a - d_d) / vmax + vmax / ad
            else:
                v_pk = math.sqrt(2 * d * aa * ad / (aa + ad))
                t = v_pk / aa + v_pk / ad
            self.assertAlmostEqual(n_total * H, t, delta=H * 2, msg=dist)

    # ── integral vs desired position ──
    def test_integral_monotonic_and_terminates(self):
        self.assertEqual(self.plan(106667, 64000.0, 64000.0, 64000.0), 1)
        n_total = self.lib.curve_driver_n_total()
        disp = self.lib.curve_driver_disp()
        self.assertEqual(self.integral(0), 0)
        self.assertEqual(self.integral(n_total), disp)
        self.assertEqual(self.integral(n_total + 1000), disp)
        prev = -1
        for t in range(0, n_total, max(1, n_total // 200)):
            p = self.integral(t)
            self.assertGreaterEqual(p, prev)
            prev = p

    def test_desired_boundary_condition(self):
        # At/after expiry the desired position is exactly the destination; during
        # the move it never exceeds the destination in the direction of motion.
        spd = steps_per_deg(1.8, 300.0, 64)
        for dest in (106667, -106667, 10667, -10667):
            self.assertEqual(self.plan(dest, 6.0 * spd, 6.0 * spd, 6.0 * spd), 1)
            n_total = self.lib.curve_driver_n_total()
            self.assertEqual(self.desired(n_total), dest * Q_ONE)
            self.assertEqual(self.desired(n_total + 5000), dest * Q_ONE)
            self.assertEqual(self.desired(0), 0)

    def test_desired_monotonic_in_direction(self):
        # E07: the effective desired position never reverses.
        spd = steps_per_deg(1.8, 300.0, 64)
        for dest in (106667, -106667, 10667, -10667):
            self.assertEqual(self.plan(dest, 6.0 * spd, 6.0 * spd, 6.0 * spd), 1)
            n_total = self.lib.curve_driver_n_total()
            prev = None
            for t in range(n_total + 2):
                d = self.desired(t)
                if prev is not None:
                    if dest > 0:
                        self.assertGreaterEqual(d, prev, (dest, t))
                    else:
                        self.assertLessEqual(d, prev, (dest, t))
                prev = d

    # ── E05: pulse count under the agreed emission rule ──
    def test_pulse_count_emission_rule(self):
        # The generator emits a pulse while |desired - executed| >= quantum.  The
        # destination boundary condition (clamp + snap) must yield exactly
        # floor(|destination|/quantum) pulses, for both signs and several quantums.
        spd = steps_per_deg(1.8, 300.0, 64)   # NRM-HA
        for dest in (10667, -10667, 12345, -7, 3, 100, -100):
            self.assertEqual(self.plan(dest, 6.0 * spd, 6.0 * spd, 6.0 * spd), 1)
            n_total = self.lib.curve_driver_n_total()
            sign = 1 if dest >= 0 else -1
            for quantum in (1, 8, 64):
                executed = 0
                for t in range(n_total + 1):   # +1 includes the expiry snap
                    d = self.desired(t)
                    while (d - executed) * sign >= quantum * Q_ONE:
                        executed += sign * quantum * Q_ONE
                expected = sign * (abs(dest) // quantum) * quantum * Q_ONE
                self.assertEqual(executed, expected, (dest, quantum))

    # ── independent oracle ──
    def _analytic_position(self, segs, h, t):
        p = 0.0
        for n, d1, d2 in segs:
            if t <= 0:
                break
            use = min(t, n)
            a = (d2 / Q_ONE) / (h * h)
            v0 = ((d1 - d2 / 2) / Q_ONE) / h
            p += v0 * (use * h) + 0.5 * a * (use * h) ** 2
            t -= use
        return p

    def _oracle_tolerance(self, segs):
        tol = 0.0
        for n, d1, d2 in segs:
            tol += (n * n * ULP / 4.0) + (n * ULP / 2.0)
        return tol + 1e-6

    def test_finite_difference_matches_direct_evaluation(self):
        for (dist, aa, ad) in ((106667, 64000.0, 64000.0),
                               (106667, 64000.0, 32000.0),
                               (-106667, 32000.0, 64000.0),
                               (10667, 64000.0, 64000.0)):
            self.assertEqual(self.plan(dist, 64000.0, aa, ad), 1)
            segs = self.segs()
            n_total = self.lib.curve_driver_n_total()
            tol = self._oracle_tolerance(segs)
            samples = [0, n_total] + [n_total * k // 8 for k in range(1, 8)]
            for t in samples:
                fd = self.lib.curve_driver_q_to_double(self.integral(t))
                analytic = self._analytic_position(segs, H, t)
                self.assertLess(abs(fd - analytic), tol, (dist, aa, ad, t, fd, analytic))

    # ── profiles ──
    PROFILES = {
        "nrm_ha":    (1.8, 300.0, 64, 6.0, 1.0),
        "bft":       (1.8, 500.0, 64, 4.0, 1.0),
        "monturita": (1.8, 4.0, 128, 10.0, 4.0),
        "nrm_ha_09": (0.9, 300.0, 64, 6.0, 1.0),
        "bft_09":    (0.9, 500.0, 64, 4.0, 1.0),
    }

    def test_tracking_linear_no_drift(self):
        one_hour_ticks = int(3600 / H)
        for name, (full, gear, can, _, _) in self.PROFILES.items():
            spd = steps_per_deg(full, gear, can)
            d1 = self.q(0.004178074 * spd * H)
            self.lib.curve_driver_advance_set(0, d1)
            self.assertEqual(self.lib.curve_driver_advance_n(0, one_hour_ticks), 1)
            self.assertEqual(self.lib.curve_driver_advance_p(), d1 * one_hour_ticks, name)

    def test_slew_across_profiles(self):
        for name, (full, gear, can, max_slew, _) in self.PROFILES.items():
            spd = steps_per_deg(full, gear, can)
            v_max = max_slew * spd
            a = 6.0 * spd
            dist = int(round(10.0 * spd))
            self.assertEqual(self.plan(dist, v_max, a, a), 1, name)
            self.assertEqual(self.lib.curve_driver_destination(), dist, name)

    def test_home_mathematically_reachable(self):
        spd = steps_per_deg(1.8, 300.0, 64)
        for pos in (12345, -54321, 1):
            self.assertEqual(self.plan(-pos, 6.0 * spd, 6.0 * spd, 6.0 * spd), 1, pos)
            self.assertEqual(self.lib.curve_driver_destination(), -pos)

    # ── PulseGuide ──
    def test_guide_displacement_and_expiry(self):
        self.lib.curve_driver_guide_reset()
        d1 = self.q(0.002089037 * 10666.67 * H)
        self.assertEqual(self.lib.curve_driver_guide_start(d1, 100, 40000), 1)
        self.assertEqual(self.guide_displacement(100 + 20000), d1 * 20000)
        self.assertEqual(self.lib.curve_driver_guide_consolidate(100 + 40000), 1)
        self.assertEqual(self.guide_displacement(100 + 40000), d1 * 40000)
        self.assertEqual(self.guide_displacement(100 + 999999), d1 * 40000)

    def test_guide_negative_and_replace(self):
        self.lib.curve_driver_guide_reset()
        d1 = -self.q(1.0)
        d1b = self.q(2.0)
        self.assertEqual(self.lib.curve_driver_guide_start(d1, 0, 100000), 1)
        self.assertEqual(self.lib.curve_driver_guide_start(d1b, 30000, 50000), 1)
        self.assertEqual(self.guide_displacement(30000 + 10000),
                         d1 * 30000 + d1b * 10000)
        self.assertEqual(self.lib.curve_driver_guide_consolidate(30000 + 50000), 1)
        self.assertEqual(self.guide_displacement(999999), d1 * 30000 + d1b * 50000)

    def test_guide_overflow_guard(self):
        self.lib.curve_driver_guide_reset()
        self.assertEqual(self.lib.curve_driver_guide_start(1 << 62, 0, 100), 1)
        self.assertEqual(self.lib.curve_driver_guide_consolidate(100), 0)

    # ── error propagation ──
    def test_advance_failure_propagates(self):
        self.lib.curve_driver_advance_set(0, 1 << 62)
        self.assertEqual(self.lib.curve_driver_advance_n(1 << 60, 1 << 40), 0)


if __name__ == "__main__":
    unittest.main()
