<a id="d21"></a>
# D21 — Execution states

- **Decision:** Accepted.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

The mechanical execution state machine must be small and unambiguous, with the
continuous session (TRACKING) distinct from finite positioning (SLEWING).

## Approved decision

Five states: **REST, SLEWING, TRACKING, PARKED, ERROR.** TRACKING = continuous
session (base + manual + timed); SLEWING = finite movement (primary + fine
correction); no separate correction states; a MoveAxis-initiated session is
TRACKING. Independent status properties distinguish active components. Reference
validity is independent of execution state. REST does not imply movement
permission. Do not publish REST before safe stop. STOP preserves PARKED/ERROR.

Wire mapping: READY→REST; SLEWING(finite)→SLEWING; TRACKING→TRACKING;
SLEWING(MoveAxis)→TRACKING; PARKED→PARKED; ERROR→ERROR. Wire `state` 0 is exposed
to the gateway as `"ready"` (the historical UI/Alpaca vocabulary).

## Established rationale

Five states are the minimum that distinguish the two movement kinds and the safety
latch (ERROR) without separate per-component states.

## Consequences

- STATE's `state` field is authoritative; component indicators
  (`tracking_maintained`, `move_axis_*_active`, `pulse_guide_*_active`) qualify it.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §6.3 (state enum); `../audit/ASTRO01_AUDIT.md` C.1.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, C.1.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (status transitions),
  `motors_stop.c`; gateway `internal/mountproto/cmd.go` (`stateNames`).
