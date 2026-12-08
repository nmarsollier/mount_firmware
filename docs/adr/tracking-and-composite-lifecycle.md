# D17, D23 — Tracking and SlewAndTrack lifecycle

- **Decision:** Accepted (both).
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

Finite positioning and continuous tracking combine into one composite (SlewAndTrack)
with a single local transition, and the tracking session has a minimal lifecycle
distinguishing maintained from MoveAxis-initiated sessions.

## Approved decisions

<a id="d17"></a>
### D17 — SlewAndTrack composite

`SlewAndTrackParams { slew: SlewToParams; tracking: TrackingParams }` — exactly the
same definitions, no duplicate fields/planner. Validate both → SlewTo (incl. fine
correction) → confirm success → revalidate safety → start tracking locally. No
gateway round trip in the transition. Unsuccessful positioning never triggers
tracking. STOP/fault/limit cancel pending tracking. GO HOME = SlewTo(0,0) without
tracking.

<a id="d23"></a>
### D23 — tracking session lifecycle

Maintained session stays until explicit termination/STOP/fault/limit; base may be
zero temporarily. MoveAxis-initiated session ends automatically when the last
correction ends (REST after safe stop); a surviving timed correction is preserved to
completion. Minimal internal distinction (`tracking_maintained`, D32); no separate
state machine. Explicit termination cancels the whole session.

## Established rationale

A composite that reuses the primitive definitions avoids a second planner, and a
local firmware transition avoids a round-trip race in the SlewAndTrack boundary.

## Consequences

- The gateway closes an active session (`TRACKING_STOP`) before `SLEW_TO`/
  `SLEW_AND_TRACK`, since both are REST-only (D28).

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.8 (SLEW_AND_TRACK); `../audit/ASTRO01_AUDIT.md` B.6, C.3.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, B.6, C.3.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (`motors_slew_and_track`,
  coordinator); gateway `internal/mount/slew.go`.
