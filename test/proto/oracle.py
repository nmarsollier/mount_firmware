"""Independent oracle — geometry and astronomy without reusing the firmware.

Spherical angular distance between equatorial coordinates, handling the RA
24 h / 0 h wrap and careful with polar singularities. RA in hours; DEC in degrees.

Also the slew-time model: a closed-form replica of the firmware ramp profile so a
test can predict how long a goto must take from the observed axis distance.  All
mechanical ramp parameters are passed in explicitly — the oracle keeps no
per-mount constants; the caller supplies the CAPABILITIES ``accel_dps2`` (the
MA10 symmetric acceleration) and the finite-slew velocity (``high_velocity_dps``).
"""
import math


def slew_time(distance_deg, speed_dps, accel_dps2):
    """Single-axis finite slew duration (s) under the symmetric acceleration ``accel_dps2``.

    A finite slew is a trapezoid (constant acceleration up to the cruise speed,
    then constant deceleration back to zero — both of magnitude ``accel_dps2``), or a
    triangle when the move is too short to reach the cruise speed.
    """
    if distance_deg <= 0.0:
        return 0.0
    v = speed_dps
    a = accel_dps2
    d_accel = v * v / (2.0 * a)
    if distance_deg >= 2.0 * d_accel:  # trapezoid
        return 2.0 * v / a + (distance_deg - 2.0 * d_accel) / v
    v_peak = math.sqrt(distance_deg * a)  # triangle
    return 2.0 * v_peak / a


def goto_time(ra_dist_deg, dec_dist_deg, speed_dps, accel_dps2):
    """Duration of a two-axis slew: the slower axis (larger distance) wins."""
    return max(slew_time(ra_dist_deg, speed_dps, accel_dps2),
               slew_time(dec_dist_deg, speed_dps, accel_dps2))


def angular_separation_deg(ra1_h, dec1_deg, ra2_h, dec2_deg):
    """Spherical angular distance (degrees) between two equatorial positions.

    Uses unit vectors to be correct near the pole, where a direct RA
    subtraction loses meaning.
    """
    ra1 = math.radians((ra1_h % 24.0) * 15.0)
    ra2 = math.radians((ra2_h % 24.0) * 15.0)
    d1 = math.radians(dec1_deg)
    d2 = math.radians(dec2_deg)

    x1 = math.cos(d1) * math.cos(ra1)
    y1 = math.cos(d1) * math.sin(ra1)
    z1 = math.sin(d1)
    x2 = math.cos(d2) * math.cos(ra2)
    y2 = math.cos(d2) * math.sin(ra2)
    z2 = math.sin(d2)

    dot = x1 * x2 + y1 * y2 + z1 * z2
    dot = max(-1.0, min(1.0, dot))
    return math.degrees(math.acos(dot))


def normalize_hours(h):
    """Normaliza RA a [0, 24)."""
    return h % 24.0


def wrap_ha(h):
    """Wrap an hour angle to [-12, +12)."""
    h = h % 24.0
    if h >= 12.0:
        h -= 24.0
    return h
