# D20, D28 — Motion admission and termination

- **Decision:** Accepted (both).
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

Admission must be explicit (required-state checks, no implicit replacement), and
termination must distinguish normal component termination from global STOP.

## Approved decisions

<a id="d28"></a>
### D28 — explicit transitions

Required execution state per operation (necessary but not sufficient): SLEW_TO /
SLEW_AND_TRACK / TRACKING_START require REST; TRACKING_UPDATE / TRACKING_STOP /
PULSE_GUIDE require TRACKING; MOVE_AXIS requires REST or TRACKING;
MOVE_AXIS_RENEW has no active-session requirement; SET_HOME requires REST + D25
conditions; PARK requires REST/SLEWING/TRACKING; UNPARK requires PARKED;
CONFIG_LIMITS requires REST. Independent safety constraints always apply
(`position_uncertain` refuses normal movement; ERROR refuses normal movement;
PARKED refuses movement; limits + D22).

**No implicit replacement:** to SlewTo/SlewAndTrack during an active session, the
gateway must TrackingStop → confirm REST → SlewTo. Incompatible requests are
rejected (`INVALID_STATE`) without modifying the valid movement. The only automatic
finite↔continuous transition is SlewAndTrack. No queues/sequence engines.

<a id="d20"></a>
### D20 — movement termination

Global STOP cancels all components and continuations without clearing faults or
interlocks. Normal component termination is distinct: MoveAxis zero/expiry removes
the manual correction; PulseGuide expiry removes the timed correction; zeroing base
does not necessarily end the session. Explicit tracking termination closes the whole
session. A temporary zero-velocity condition does not force MRES reconfiguration.

## Established rationale

Explicit transitions make admission deterministic and reject incompatible requests
without side effects; distinct termination keeps normal expiry separate from the
global-stop barrier.

## Consequences

- Rejected admission never silently becomes a different movement.
- The termination matrix (C.5) governs which components survive each event.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §8 (result codes); `../audit/ASTRO01_AUDIT.md` C.4, C.5.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.9, C.4, C.5.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (admission), `motors_stop.c`;
  gateway `internal/mount/{slew,tracking,stop}.go`.
