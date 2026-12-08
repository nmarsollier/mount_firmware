# D15, D16, D19, D22, D29 — Continuous velocity mechanism

- **Decision:** Accepted (all).
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

Continuous motion (tracking + manual corrections + timed corrections) must be one
mechanism with a single dimensioning value, never competing generators.

## Approved decisions

<a id="d15"></a>
### D15 — one continuous velocity mechanism

`effective_velocity = base + manual + timed` per axis, one continuous movement,
never competing generators. Base persists (D03); manual is a renewable correction;
timed is a self-expiring correction.

<a id="d16"></a>
### D16 — independent signed base velocities

Independent signed base velocities on both axes.

<a id="d19"></a>
### D19 — timed correction replacement, no queue

`PulseGuide`: independently timed signed correction per axis; a new valid request
replaces the prior (and its remaining duration); invalid replacement preserves the
existing; axes independent; no accumulation/queue; on expiry remove only its
contribution. Firmware owns deterministic timing.

<a id="d22"></a>
### D22 — four-combination velocity admission

Validate all four reachable combinations `B`, `B+M`, `B+P`, `B+M+P` within the
admissible domain, per axis. Validate the complete candidate before accepting;
atomic reject (preserve prior references/corrections/authorizations; no reconfigure;
no clamp). Preserve pulse/MRES/StealthChop/combined-axis/limits/direction/replacement
constraints.

<a id="d29"></a>
### D29 — `TrackingParams` single dimensioning

`TrackingParams { ra_velocity_dps, dec_velocity_dps, max_expected_velocity_dps }` —
independent signed base velocities plus a single nonnegative dimensioning value for
both axes. Firmware selects the finest MRES for the dimensioning + constraints.
`max_expected_velocity_dps` bounds the complete admitted B+M+P combination (D22),
distinct from the MoveAxis functional ceiling (2.0, E522) and the REF02 internal
sizing (3.0).

## Established rationale

A single composition law (additive velocities) with a single dimensioning input
removes competing generators and makes admission a closed-form check over four
combinations.

## Consequences

- No continuous-motion ramps without evidence + approval (D22).
- Atomic rejection: an inadmissible candidate never partially publishes.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.7 (TRACKING_START/UPDATE/STOP), §5.11
  (PULSE_GUIDE); `../audit/ASTRO01_AUDIT.md` B.4, B.5, B.8, C.2.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, B.4, B.5, B.8, C.2.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (`motors_continuous_apply`,
  `continuous_combinations_fit`, `motors_tracking_start/update`);
  `main/motors/motors_pulse_guide.c`.
