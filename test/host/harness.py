"""ctypes bindings for the host harness (libnrm_host.so).

The library compiles the production mount/motors C (scheduler, queue, motion
loop, RMT encoding) with RTOS/RMT/time mocked, so the tests below exercise the
real firmware code rather than a stub that fakes movement.
"""
import ctypes as C
import os
from pathlib import Path
import time

PROFILE = os.environ.get("NRM_TEST_PROFILE", "nrm_ha")
LIB = Path(__file__).resolve().parent / f"libhost_{PROFILE}.so"

# motors.h enums
STATUS_READY = 0
STATUS_SLEWING = 1
STATUS_TRACKING = 2
STATUS_PARKED = 3
STATUS_ERROR = 4

TRACKING_NONE = 0
TRACKING_SIDEREAL = 1
TRACKING_LUNAR = 2
TRACKING_SOLAR = 3

# mount.h GuideDirection
NORTH = 0
SOUTH = 1
EAST = 2
WEST = 3

# Guide rates are mount-agnostic astronomical constants.  The per-mount step
# scale (deg/step) is read from the compiled profile via host_deg_per_step()
# rather than hardcoded, so a new profile needs no harness change.
SIDEREAL_DPS = 0.004178074
GUIDE_DPS = SIDEREAL_DPS * 0.5            # 0.002089037 — NOT 0.5 deg/s

# Approved per-profile continuous-motion MRES, the result of the firmware-owned
# dimensioning at mount_profile.continuous_mres_dps (3 deg/s).  These are
# INDEPENDENT expected values (not read from the firmware): NRM-HA 16, BFT 8,
# Monturita 128.  A session test asserts its active resolution against the
# literal below rather than re-deriving it from the production selector, so a
# wrong dimensioning speed cannot silently shift the expectation.
CONTINUOUS_MRES = {
    "nrm_ha": 16,
    "bft": 8,
    "monturita": 128,
}


class HostStep(C.Structure):
    _fields_ = [
        ("axis", C.c_int),
        ("t_us", C.c_int64),
        ("dir_gpio", C.c_int),
    ]


class Harness:
    def __init__(self):
        self.lib = C.CDLL(str(LIB))
        self._bind("host_init", None, [])
        self._bind("host_reset", None, [])
        self._bind("host_wait_idle", None, [])
        self._bind("host_mount_guide", C.c_int, [C.c_int, C.c_uint32])
        self._bind("host_motors_guide", C.c_int, [C.c_int, C.c_float, C.c_uint32])
        self._bind("host_mount_tracking", C.c_int, [C.c_int])
        self._bind("host_mount_move_axis_speed", C.c_int, [C.c_float, C.c_float])
        self._bind("host_mount_move_axis_rate", C.c_int, [C.c_int, C.c_float])
        self._bind("host_mount_stop", C.c_int, [])
        self._bind("host_mount_park", C.c_int, [])
        self._bind("host_mount_unpark", C.c_int, [])
        self._bind("host_set_guide_rate_ra", C.c_int, [C.c_float])
        self._bind("host_set_guide_rate_dec", C.c_int, [C.c_float])
        self._bind("host_set_guide_rates", C.c_int, [C.c_float, C.c_float])
        self._bind("host_get_guide_rate_ra", C.c_float, [])
        self._bind("host_get_guide_rate_dec", C.c_float, [])
        self._bind("host_guide_rates_fit", C.c_int, [C.c_float, C.c_float])
        self._bind("host_slew_duration", C.c_float, [C.c_float, C.c_float])
        self._bind("host_status", C.c_int, [])
        self._bind("host_tracking", C.c_int, [])
        self._bind("host_guiding", C.c_int, [])
        self._bind("host_guide_truncated", C.c_int, [])
        self._bind("host_position_uncertain", C.c_int, [])
        self._bind("host_tracking_maintained", C.c_int, [])
        self._bind("host_ra_velocity_dps", C.c_float, [])
        self._bind("host_dec_velocity_dps", C.c_float, [])
        self._bind("host_move_axis_ra_active", C.c_int, [])
        self._bind("host_move_axis_dec_active", C.c_int, [])
        self._bind("host_has_hardware_fault", C.c_int, [])
        self._bind("host_fault_reason", C.c_int, [])
        self._bind("host_gen_fault", C.c_int, [])
        self._bind("host_advance_us", None, [C.c_int64])
        self._bind("host_ra_speed", C.c_float, [])
        self._bind("host_dec_speed", C.c_float, [])
        self._bind("host_manual_move", C.c_int, [])
        self._bind("host_saved_tracking", C.c_int, [])
        self._bind("host_enqueue_slew", C.c_int, [C.c_float, C.c_float, C.c_float])
        self._bind("host_enqueue_slew_rates", C.c_int, [C.c_float, C.c_float, C.c_float, C.c_float])
        self._bind("host_slew_to_angle", C.c_int, [C.c_float, C.c_float, C.c_int])
        self._bind("host_continuous_begin", C.c_int, [])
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
        self._bind("host_home", C.c_int, [])
        self._bind("host_set_home", C.c_int, [])
        self._bind("host_tracking_start", C.c_int,
                   [C.c_float, C.c_float, C.c_uint32])
        self._bind("host_set_ra_max_limit", None, [C.c_float])
        self._bind("host_gen_set_ra_max_limit", None, [C.c_float])
        self._bind("host_gen_set_dec_max_limit", None, [C.c_float])
        self._bind("host_gen_force_limit_finish", None, [C.c_int])
        self._bind("host_force_limit_and_expire", None, [C.c_int])
        self._bind("host_force_limit_and_stop_and_wait", C.c_int, [C.c_int])
        self._bind("host_force_limit_and_tracking_stop", C.c_int, [C.c_int])
        self._bind("host_step_count", C.c_int, [])
        self._bind("host_step_get", None, [C.c_int, C.POINTER(HostStep)])
        self._bind("host_dir_positive_level", C.c_int, [C.c_int])
        self._bind("host_dir_level_read", C.c_int, [C.c_int])
        self._bind("host_dir_level_set", None, [C.c_int, C.c_int])
        self._bind("host_max_slew_dps", C.c_float, [])
        self._bind("host_max_continuous_dps", C.c_float, [])
        self._bind("host_max_manual_dps", C.c_float, [])
        self._bind("host_continuous_mres_dps", C.c_float, [])
        self._bind("host_slew_accel_dps2", C.c_float, [])
        self._bind("host_slew_decel_dps2", C.c_float, [])
        self._bind("host_deg_per_step", C.c_float, [])
        self._bind("host_deg_to_steps", C.c_int64, [C.c_float])
        self._bind("host_geometry", C.c_int, [])
        self._bind("host_canonical_microsteps", C.c_int, [])
        self._bind("host_microsteps_select", C.c_int, [C.c_float])
        self._bind("host_curve_peak_velocity", C.c_double, [C.c_int64, C.c_double, C.c_double, C.c_double])
        self._bind("host_microsteps_min", C.c_int, [])
        self._bind("host_microsteps_max", C.c_int, [])
        self._bind("host_pulse_budget_hz", C.c_int, [])
        self._bind("host_gear_ratio", C.c_float, [])
        self._bind("host_full_step_deg", C.c_float, [])
        self._bind("host_slew_gentle_distance_deg", C.c_float, [])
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

    def microsteps_select(self, max_speed_dps):
        """Selected physical resolution for a max speed (deg/s), from the firmware."""
        return self.lib.host_microsteps_select(max_speed_dps)

    def microsteps_min(self):
        return self.lib.host_microsteps_min()

    def microsteps_max(self):
        return self.lib.host_microsteps_max()

    def pulse_budget_hz(self):
        return self.lib.host_pulse_budget_hz()

    def max_manual_dps(self):
        """Profile-owned MoveAxis functional ceiling (deg/s)."""
        return self.lib.host_max_manual_dps()

    def continuous_mres_dps(self):
        """Profile-owned continuous-motion dimensioning velocity (deg/s)."""
        return self.lib.host_continuous_mres_dps()

    def continuous_mres(self):
        """Approved continuous-motion MRES for the compiled profile (explicit)."""
        return CONTINUOUS_MRES[PROFILE]

    def steps_per_pulse(self):
        """Canonical counter steps advanced by one STEP pulse at the active resolution."""
        return self.canonical_microsteps() // self.lib.host_microsteps_active()

    # ── RMT STEP observability ──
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
                f"tracking={self.lib.host_tracking()}")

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
