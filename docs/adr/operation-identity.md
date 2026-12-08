<a id="d33"></a>
# D33 — Operation identity and positioning completion

- **Decision:** Accepted.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

The gateway must observe *which* principal movement the mount is executing and
*whether* its finite positioning completed, without reconstructing lifecycle fields
from unrelated observations.

## Approved decision

`operation_id` = the transaction id of the last admitted principal movement
(SLEW_TO, SLEW_AND_TRACK, TRACKING_START, or MOVE_AXIS initiating a session from
REST).

`positioning_completed` (boolean, E375): initialised **false** when a new principal
operation is accepted; set **true** when its complete finite positioning phase
succeeds (primary displacement + fine correction); **preserved** during subsequent
tracking and its termination; **reset** only when a new principal operation replaces
the observation; remains **false** for principal operations without a finite phase.

`termination_reason` = NONE at admission; updated on termination to
COMPLETED/STOPPED/LIMIT/FAULT. Termination events update `termination_reason` but do
not replace `operation_id`. Queries, TRACKING_UPDATE, corrections, MOVE_AXIS_RENEW,
and rejected requests never overwrite the three fields. The triple persists until
the next principal movement admission.

**Completed-result preservation (E382):** a termination command (STOP, PARK, …)
that does not actually terminate an active principal operation must not
retrospectively change an already-completed result.

## Established rationale

A single coherent lifecycle tuple lets the gateway bind an abort/restore decision to
the exact principal operation it intended to interrupt, and distinguish an admitted-
then-faulted operation from a never-admitted one.

## Consequences

- AbortSlew's restoration eligibility is bound to `operation_id` + `termination_reason`
  (STOPPED), not merely to REST.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.3 (STATE fields), §6.5 (termination_reason);
  `../audit/ASTRO01_AUDIT.md` C.7.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, C.7, I.11; E375, E382, E478/E479.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (`lifecycle_set_operation`,
  `motors_mark_termination_reason`); gateway `internal/mount/slew.go`
  (`abortPreservingTracking`).
