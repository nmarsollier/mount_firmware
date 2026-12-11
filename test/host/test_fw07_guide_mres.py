"""Host tests — FW-07: a standalone guide inside a zero-base maintained session
reuses the session's fixed configuration.

TRACKING(0,0) establishes a maintained Fine session (MA09 CP2) with both axes idle.  A
PulseGuide then reuses the session configuration (Fine MRES) instead of re-selecting it from
stored guide rates or the incoming velocity, so the drivers are never reconfigured and every
subsequent Fine-compatible command is still admitted.  Before the FW-07 correction the guide
re-selected the finest resolution from the frozen 0.5x-sidereal guide-rate default, which
broke any subsequent nonzero TRACKING update or MoveAxis authorization.
"""
import unittest

from harness import Harness, STATUS_TRACKING, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2

# A Fine-compatible correction magnitude (deg/s), below the Fine ceiling.
FINE_GUIDE_DPS = 0.1


class Fw07GuideMresTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _zero_base_session(self):
        """Establish TRACKING(0,0): a maintained Fine session with both axes idle."""
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(0.0, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        self.assertEqual(h.lib.host_continuous_config(), 0)  # CONTINUOUS_CONFIG_FINE
        return h.fine_mres()

    def test_guide_reuses_session_mres_then_subsequent_commands_admitted(self):
        h = self.h
        m = self._zero_base_session()
        self.assertEqual(h.lib.host_microsteps_active(), m)

        # First signed PulseGuide on RA (both axes idle): admitted, MRES unchanged.
        self.assertEqual(h.lib.host_motors_guide(0, -FINE_GUIDE_DPS, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), m)

        # Simultaneous guide on DEC while RA is still correcting: MRES unchanged.
        self.assertEqual(h.lib.host_motors_guide(1, FINE_GUIDE_DPS, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), m)

        # Guide expiry preserves the maintained session and the MRES.
        h.wait_not_guiding()
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        self.assertEqual(h.lib.host_microsteps_active(), m)

        # A subsequent Fine-compatible TRACKING update is still admitted (the FW-07 defect
        # made this reject because the guide had re-selected a different resolution).
        self.assertEqual(h.lib.host_tracking_start(SIDEREAL_DPS, 0.0, 2), MOTOR_OK)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        self.assertEqual(h.lib.host_microsteps_active(), m)

        # A subsequent Fine-compatible MoveAxis authorization is still admitted.
        self.assertEqual(h.lib.host_move_axis_authorize(0, FINE_GUIDE_DPS, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), m)

    def test_rejected_guide_preserves_session_and_mres(self):
        h = self.h
        m = self._zero_base_session()

        # A guide above the configuration ceiling is rejected and changes nothing.
        self.assertEqual(h.lib.host_motors_guide(0, 10.0, 500), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)
        self.assertEqual(h.lib.host_microsteps_active(), m)
        self.assertEqual(h.lib.host_guiding(), 0)

        # A valid Fine-compatible guide is then still admitted at the same session MRES.
        self.assertEqual(h.lib.host_motors_guide(0, -FINE_GUIDE_DPS, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), m)
        h.wait_not_guiding()
        self.assertEqual(h.lib.host_tracking_maintained(), 1)


if __name__ == "__main__":
    unittest.main()
