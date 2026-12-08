<a id="d18"></a>
# D18 — Global stop on limits

- **Decision:** Accepted.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated; physical limit-stop validation pending.

## Context

A mechanical/operational limit must terminate the whole movement safely, never
auto-restore, and distinguish rejection from limit termination.

## Approved decision

On a mechanical/operational limit, terminate the whole movement: stop both axes,
cancel the finite move, pending fine correction, base velocities, MoveAxis
corrections/authorizations, PulseGuide corrections, and pending SlewAndTrack
continuation; report the reason; no auto-restore. Anticipate stopping distance where
the mechanism requires. Three cases (E383): (a) **rejection** of an invalid movement
request (never silently becomes a different movement); (b) **limit-safe target
quantization** of an admitted destination to a reachable position inside the domain;
(c) **unexpected limit termination** during execution → global STOP. Rejection does
not cancel a prior valid movement; reaching a limit does not imply reference loss; a
manual recovery movement from a position outside newly configured limits must stay
within physical limits and must not move farther into the prohibited domain; no
automatic escape, reference change, or recovery.

## Established rationale

A limit is a safety boundary: the response is a global, non-restoring stop, with
rejection and termination kept distinct so a rejected request never mutates valid
motion.

## Consequences

- The AbortSlew policy never restores tracking after a LIMIT/FAULT termination.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §6.5 (termination_reason); `../audit/ASTRO01_AUDIT.md` B.7.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.7, C.5 (termination matrix).

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (coordinator limit branch, E383).
