"""ctypes bindings for the host harness (libhost_<profile>.so).

The library compiles the production mount/motors C (scheduler, queue, motion
loop, step generation) with RTOS/RMT/time mocked, so the tests below exercise the
real firmware code rather than a stub that fakes movement.
"""
import ctypes as C
import os
from pathlib import Path
import time

PROFILE = os.environ.get("NRM_TEST_PROFILE") or "H300"
LIB = Path(__file__).resolve().parent / f"libhost_{PROFILE}.so"

# motors.h enums
STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_PARKED = 3
STATUS_ERROR = 4

# TmcChopMode (kept in sync with tmc.h).
CHOP_STEALTH = 0
CHOP_SPREAD = 1
CHOP_HYBRID = 2

# Guide rates are mount-agnostic astronomical constants.  The per-mount step
# scale (deg/step) is read from the compiled profile via host_deg_per_step()
# rather than hardcoded, so a new profile needs no harness change.
SIDEREAL_DPS = 0.004178074
GUIDE_DPS = SIDEREAL_DPS * 0.5            # 0.002089037 — NOT 0.5 deg/s


class HostStep(C.Structure):
    _fields_ = [
        ("axis", C.c_int),
        ("t_us", C.c_int64),
        ("dir_gpio", C.c_int),
    ]


class Capability(C.Structure):
    """MA10 derived effective capability, mirrored from motors_capability_t."""
    _fields_ = [
        ("rpm_eff", C.c_double),
        ("velocity_dps", C.c_float),
        ("step_hz", C.c_float),
        ("resolution_arcsec", C.c_float),
        ("budget_used", C.c_float),
        ("limiting_factor", C.c_int),
    ]


class StepcheckSnapshot(C.Structure):
    """Flat PCNT01 diagnostic snapshot, mirrored from host_main.c StepcheckSnapshot."""
    _fields_ = [
        ("available", C.c_int),
        ("ra_valid", C.c_int),
        ("ra_elapsed_us", C.c_int64),
        ("ra_expected", C.c_double),
        ("ra_emitted_valid", C.c_int64),
        ("ra_detected_valid", C.c_int64),
        ("ra_emitted_total", C.c_int64),
        ("ra_detected_total", C.c_int64),
        ("dec_valid", C.c_int),
        ("dec_elapsed_us", C.c_int64),
        ("dec_expected", C.c_double),
        ("dec_emitted_valid", C.c_int64),
        ("dec_detected_valid", C.c_int64),
        ("dec_emitted_total", C.c_int64),
        ("dec_detected_total", C.c_int64),
    ]


class Harness:
    def __init__(self):
        self.lib = C.CDLL(str(LIB))
        self._bind("host_init", None, [])
        self._bind("host_reset", None, [])
        self._bind("host_wait_idle", None, [])
        self._bind("host_motors_guide", C.c_int, [C.c_int, C.c_float, C.c_uint32])
        self._bind("host_status", C.c_int, [])
        self._bind("host_guiding", C.c_int, [])
        self._bind("host_guide_truncated", C.c_int, [])
        self._bind("host_position_uncertain", C.c_int, [])
        self._bind("host_tracking_maintained", C.c_int, [])
        self._bind("host_continuous_config", C.c_int, [])
        self._bind("host_continuous_pending_target", C.c_int, [])
        self._bind("host_continuous_set_policy", None, [C.c_int])
        self._bind("host_continuous_policy", C.c_int, [])
        self._bind("host_exec_velocity_dps", C.c_float, [C.c_int])
        self._bind("host_ra_velocity_dps", C.c_float, [])
        self._bind("host_dec_velocity_dps", C.c_float, [])
        self._bind("host_ra_limited_dps", C.c_float, [])
        self._bind("host_dec_limited_dps", C.c_float, [])
        self._bind("host_arm_expire_on_switch", None, [])
        self._bind("host_force_limit_in_resume", None, [])
        self._bind("host_move_axis_ra_active", C.c_int, [])
        self._bind("host_move_axis_dec_active", C.c_int, [])
        self._bind("host_has_hardware_fault", C.c_int, [])
        self._bind("host_fault_reason", C.c_int, [])
        self._bind("host_gen_fault", C.c_int, [])
        self._bind("host_advance_us", None, [C.c_int64])
        self._bind("host_ra_speed", C.c_float, [])
        self._bind("host_dec_speed", C.c_float, [])
        self._bind("host_continuous_begin", C.c_int, [])
        self._bind("host_continuous_begin_dynamic", C.c_int, [])
        self._bind("host_continuous_begin_moveaxis", C.c_int,
                   [C.c_float, C.c_float])
        self._bind("host_continuous_apply", C.c_int,
                   [C.c_float, C.c_float, C.c_float, C.c_float])
        self._bind("host_continuous_set_base", C.c_int, [C.c_float, C.c_float])
        self._bind("host_continuous_set_manual", C.c_int, [C.c_float, C.c_float])
        self._bind("host_move_axis_authorize", C.c_int, [C.c_int, C.c_float, C.c_uint32])
        self._bind("host_move_axis_renew", C.c_int, [C.c_int, C.c_uint32])
        self._bind("host_move_axis_invalidate_auths", None, [])
        self._bind("host_move_axis_auth_id", C.c_uint32, [C.c_int])
        self._bind("host_move_axis_auth_deadline", C.c_int64, [C.c_int])
        self._bind("host_move_axis_expire_now", None, [C.c_int])
        self._bind("host_time_now_us", C.c_int64, [])
        self._bind("host_slew_and_track", C.c_int,
                   [C.c_float, C.c_float, C.c_float, C.c_float, C.c_uint32])
        self._bind("host_slew_to", C.c_int,
                   [C.c_float, C.c_float, C.c_uint32])
        self._bind("host_operation_id", C.c_uint32, [])
        self._bind("host_positioning_completed", C.c_int, [])
        self._bind("host_termination_reason", C.c_int, [])
        self._bind("host_motors_stop", C.c_int, [])
        self._bind("host_motors_park", C.c_int, [])
        self._bind("host_motors_unpark", C.c_int, [])
        self._bind("host_tracking_stop", C.c_int, [])
        self._bind("host_set_limits", C.c_int, [C.c_float, C.c_float, C.c_float, C.c_float])
        self._bind("host_limits_ra_min", C.c_float, [])
        self._bind("host_limits_ra_max", C.c_float, [])
        self._bind("host_limits_dec_min", C.c_float, [])
        self._bind("host_limits_dec_max", C.c_float, [])
        self._bind("host_microsteps_active", C.c_int, [])
        self._bind("host_chop_mode", C.c_int, [])
        self._bind("host_hybrid_threshold", C.c_int, [])
        self._bind("host_hybrid_tpwmthrs", C.c_int, [])
        self._bind("host_update_power", None, [C.c_int])
        self._bind("host_enter_hardware_fault", C.c_int, [])
        self._bind("host_gen_enter_error", None, [])
        self._bind("host_tmc_set_reinit_fail", None, [C.c_int])
        self._bind("host_tmc_set_microsteps", None, [C.c_uint16])
        self._bind("host_tmc_set_microsteps_fail", None, [C.c_int])
        self._bind("host_ra_steps", C.c_int64, [])
        self._bind("host_dec_steps", C.c_int64, [])
        self._bind("host_axis_running", C.c_int, [C.c_int])
        self._bind("host_set_ra_deg", None, [C.c_float])
        self._bind("host_set_dec_deg", None, [C.c_float])
        self._bind("host_set_ra_steps", None, [C.c_int64])
        self._bind("host_set_dec_steps", None, [C.c_int64])
        self._bind("host_set_home", C.c_int, [])
        self._bind("host_tracking_start", C.c_int,
                   [C.c_float, C.c_float, C.c_uint32])
        self._bind("host_set_ra_max_limit", None, [C.c_float])
        self._bind("host_gen_set_ra_max_limit", None, [C.c_float])
        self._bind("host_gen_set_dec_max_limit", None, [C.c_float])
        self._bind("host_gen_force_limit_finish", None, [C.c_int])
        self._bind("host_gen_force_stuck_pulse", None, [C.c_int])
        self._bind("host_force_limit_and_expire", None, [C.c_int])
        self._bind("host_force_limit_and_set_base", C.c_int, [C.c_int, C.c_float, C.c_float])
        self._bind("host_force_limit_and_stop_and_wait", C.c_int, [C.c_int])
        self._bind("host_force_limit_and_tracking_stop", C.c_int, [C.c_int])
        self._bind("host_step_count", C.c_int, [])
        self._bind("host_step_get", None, [C.c_int, C.POINTER(HostStep)])
        self._bind("host_dir_positive_level", C.c_int, [C.c_int])
        self._bind("host_dir_level_read", C.c_int, [C.c_int])
        self._bind("host_dir_level_set", None, [C.c_int, C.c_int])
        self._bind("host_fine_mres", C.c_int, [])
        self._bind("host_high_mres", C.c_int, [])
        self._bind("host_fine_max_rpm", C.c_float, [])
        self._bind("host_high_max_rpm", C.c_float, [])
        self._bind("host_hybrid_threshold_rpm", C.c_float, [])
        self._bind("host_max_transition_time_s", C.c_float, [])
        self._bind("host_accel_dps2", C.c_float, [])
        self._bind("host_fine_max_velocity_dps", C.c_float, [])
        self._bind("host_high_max_velocity_dps", C.c_float, [])
        self._bind("host_fine_resolution_arcsec", C.c_float, [])
        self._bind("host_high_resolution_arcsec", C.c_float, [])
        self._bind("host_validate_motion_profile", C.c_int, [])
        self._bind("host_validate_fine_high_params", C.c_int,
                   [C.c_int, C.c_int, C.c_float, C.c_float, C.c_float,
                    C.c_double, C.c_double])
        self._bind("host_capability_compute", C.c_int,
                   [C.c_double, C.c_double, C.c_int, C.c_double,
                    C.c_double, C.c_double, C.POINTER(Capability)])
        self._bind("host_deg_per_step", C.c_float, [])
        self._bind("host_deg_to_steps", C.c_int64, [C.c_float])
        self._bind("host_geometry", C.c_int, [])
        self._bind("host_canonical_microsteps", C.c_int, [])
        self._bind("host_curve_peak_velocity", C.c_double, [C.c_int64, C.c_double, C.c_double, C.c_double])
        self._bind("host_plan_transition", C.c_int,
                   [C.c_int64, C.c_int64, C.c_int64, C.POINTER(C.c_int64), C.POINTER(C.c_int64)])
        self._bind("host_pulse_budget_hz", C.c_int, [])
        self._bind("host_gear_ratio", C.c_float, [])
        self._bind("host_full_step_deg", C.c_float, [])
        self._bind("host_stepcheck_available", C.c_int, [])
        self._bind("host_stepcheck_tick", None, [])
        self._bind("host_stepcheck_sample", None, [C.POINTER(StepcheckSnapshot)])
        self._bind("host_u32_delta", C.c_uint, [C.c_uint, C.c_uint])
        self._bind("host_expected_hz", C.c_double, [C.c_double, C.c_uint, C.c_double, C.c_double])
        self._bind("host_measure_condition", C.c_int,
                   [C.c_int, C.c_int, C.c_int, C.c_int,
                    C.c_double, C.c_double, C.c_double])
        self.lib.host_init()

    def _bind(self, name, restype, argtypes):
        fn = getattr(self.lib, name)
        fn.restype = restype
        fn.argtypes = argtypes

    def reset(self):
        self.lib.host_reset()

    def deg_per_step(self):
        """Angular step scale (deg/step) from the compiled mount profile."""
        return self.lib.host_deg_per_step()

    def geometry(self):
        """Mount geometry: 0 = German equatorial, 1 = fork."""
        return self.lib.host_geometry()

    def canonical_microsteps(self):
        """Canonical internal resolution (firmware-wide constant)."""
        return self.lib.host_canonical_microsteps()

    def pulse_budget_hz(self):
        return self.lib.host_pulse_budget_hz()

    # ── MA10 Fine/High physical motion parameters ──
    def fine_mres(self):
        """Fine resolution (external microsteps, MA10)."""
        return self.lib.host_fine_mres()

    def high_mres(self):
        """High resolution (external microsteps, MA10)."""
        return self.lib.host_high_mres()

    def fine_max_rpm(self):
        """Fine maximum motor RPM (MA10)."""
        return self.lib.host_fine_max_rpm()

    def high_max_rpm(self):
        """High maximum motor RPM (MA10)."""
        return self.lib.host_high_max_rpm()

    def hybrid_threshold_rpm(self):
        """Nominal hybrid chopper return threshold (MA10)."""
        return self.lib.host_hybrid_threshold_rpm()

    def max_transition_time_s(self):
        """Full 0→max-velocity transition time (MA10)."""
        return self.lib.host_max_transition_time_s()

    def accel_dps2(self):
        """Derived symmetric acceleration magnitude (deg/s^2, MA10)."""
        return self.lib.host_accel_dps2()

    def fine_max_velocity_dps(self):
        """Fine effective velocity ceiling (deg/s, MA10)."""
        return self.lib.host_fine_max_velocity_dps()

    def high_max_velocity_dps(self):
        """High effective velocity ceiling (deg/s, MA10)."""
        return self.lib.host_high_max_velocity_dps()

    def fine_resolution_arcsec(self):
        """Fine nominal angular resolution (arcsec/pulse, MA10)."""
        return self.lib.host_fine_resolution_arcsec()

    def high_resolution_arcsec(self):
        """High nominal angular resolution (arcsec/pulse, MA10)."""
        return self.lib.host_high_resolution_arcsec()

    def validate_motion_profile(self):
        """Whether the compiled profile's MA10 Fine/High parameters are feasible."""
        return bool(self.lib.host_validate_motion_profile())

    def validate_fine_high_params(self, fine_mres, high_mres, fine_max_rpm,
                               high_max_rpm, hybrid_threshold_rpm,
                               gear, full_step):
        """Parameterized Fine/High validation core (synthetic scenarios)."""
        return bool(self.lib.host_validate_fine_high_params(
            fine_mres, high_mres, fine_max_rpm, high_max_rpm,
            hybrid_threshold_rpm, gear, full_step))

    def capability_compute(self, full_step_deg, gear_ratio, mres, max_rpm,
                           v_mech_dps=0.0, step_budget_hz=None):
        """Parameterized MA10 capability derivation; returns (ok, Capability)."""
        if step_budget_hz is None:
            step_budget_hz = self.pulse_budget_hz()
        out = Capability()
        ok = self.lib.host_capability_compute(
            full_step_deg, gear_ratio, mres, max_rpm,
            v_mech_dps, step_budget_hz, C.byref(out))
        return bool(ok), out

    def steps_per_pulse(self):
        """Canonical counter steps advanced by one STEP pulse at the active resolution."""
        return self.canonical_microsteps() // self.lib.host_microsteps_active()

    def high_quantum(self):
        """Canonical steps per emitted pulse at the High resolution (finite positioning)."""
        return self.canonical_microsteps() // self.high_mres()

    # ── STEP observability ──
    def step_records(self):
        n = self.lib.host_step_count()
        out = []
        for i in range(n):
            s = HostStep()
            self.lib.host_step_get(i, C.byref(s))
            out.append(s)
        return out

    def dec_steps_recorded(self):
        return [s for s in self.step_records() if s.axis == 1]

    def ra_steps_recorded(self):
        return [s for s in self.step_records() if s.axis == 0]

    # ── polling ──
    def wait_until(self, pred, timeout, desc):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            last = pred()
            if last:
                return last
            time.sleep(0.01)
        raise AssertionError(f"timeout waiting for {desc} (last={last!r})")

    def state_summary(self):
        """One-line snapshot of the observed execution state, for timeout diagnostics.

        `fault` is the motors-layer fault latch; `gen_fault` is the active generator
        fault latch; `fault_reason` is the captured generator reason (current only when
        `gen_fault` is 1 — the capture survives gen_hw_clear_fault(), the latch does not).
        """
        return (f"status={self.lib.host_status()} "
                f"ra_steps={self.lib.host_ra_steps()} "
                f"dec_steps={self.lib.host_dec_steps()} "
                f"mres={self.lib.host_microsteps_active()} "
                f"fault={self.lib.host_has_hardware_fault()} "
                f"gen_fault={self.lib.host_gen_fault()} "
                f"fault_reason={self.lib.host_fault_reason()} "
                f"uncertain={self.lib.host_position_uncertain()} "
                f"tracking_maintained={self.lib.host_tracking_maintained()}")

    def wait_status(self, status, timeout=5.0):
        try:
            return self.wait_until(lambda: self.lib.host_status() == status,
                                   timeout, f"status={status}")
        except AssertionError as e:
            raise AssertionError(f"{e}; observed {self.state_summary()}") from None

    def wait_idle_status(self, timeout=5.0):
        """Wait until status is READY or TRACKING (motion loop quiescent)."""
        return self.wait_until(
            lambda: self.lib.host_status() in (STATUS_READY, STATUS_TRACKING),
            timeout, "status=ready|tracking")

    def wait_not_guiding(self, timeout=5.0):
        return self.wait_until(lambda: self.lib.host_guiding() == 0,
                               timeout, "guiding=false")

    # ── PCNT01 step-check diagnostic ──
    def stepcheck_available(self):
        return bool(self.lib.host_stepcheck_available())

    def stepcheck_tick(self):
        self.lib.host_stepcheck_tick()

    def stepcheck_sample(self):
        s = StepcheckSnapshot()
        self.lib.host_stepcheck_sample(C.byref(s))
        return s

    def u32_delta(self, prev, cur):
        return self.lib.host_u32_delta(prev, cur)

    def expected_hz(self, velocity_dps, mres):
        return self.lib.host_expected_hz(velocity_dps, mres,
                                         self.lib.host_gear_ratio(),
                                         self.lib.host_full_step_deg())
