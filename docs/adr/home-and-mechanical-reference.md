# D04, D06, D09, D25, D02, D03 — HOME, mechanical reference and recovery

- **Decision:** Accepted (D04, D06, D25, D02, D03); D09 **superseded** by D25.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated; D02/D03 integrated CDC validation
  deferred to 7.5.5 (post-loss autonomy not yet exercised end-to-end).

## Context

HOME is the mechanical reference (a safety condition). Faults, communication loss
and recovery must not silently re-authorise motion or redefine the reference.

## Approved decisions

<a id="d04"></a>
### D04 — GO HOME = gateway op; SET HOME exclusively firmware

GO HOME is a gateway operation via `SlewTo(0,0)`. SET HOME (establish the reference
from the current position) is exclusively firmware and never auto-issued.

<a id="d06"></a>
### D06 — GO HOME completes without restoring tracking

Returning HOME does not resume prior tracking.

<a id="d09"></a>
### D09 — conditional recovery during faults (superseded by D25)

The original conditional-recovery requirement is refined into D25.

<a id="d25"></a>
### D25 — fault recovery and mechanical reference authority

Initial reference: mount physically at HOME; HOME = origin; reference
firmware-owned. SET HOME only via explicit user operation, never auto. Reference
validity ≠ fault condition; a safety fault leaves the mount inactive requiring
explicit intervention; fault disappearance does not auto-resume. SET HOME
establishes reference, not fault-clear, and must not bypass an active safety
condition. Motor power return must not auto-authorise normal operation (DEF-01/
DEF-04). Position uncertainty → refuse all normal movement (E348). Driver/generator
faults → ERROR. PARKED → STOP does not unpark. Limit termination → global STOP, no
auto-escape. STOP available during fault, no latch/interlock clear.

<a id="d02"></a>
### D02 — finite move may complete after gateway loss

A finite move (SlewTo) may complete — including fine correction — after ordinary
communication loss, where mechanically safe.

<a id="d03"></a>
### D03 — base tracking may continue after loss

Maintained base tracking may continue after loss, subject to limits/safety. Manual
corrections expire by authorization (D24); timed corrections self-expire (D19).
Ordinary communication loss is not a mechanical safety fault.

## Established rationale

The mechanical reference is a safety authority that must never be silently
redefined or recovered. Autonomy after loss is scoped: deterministic finite motion
and base tracking continue; renewably-authorized manual motion expires.

## Consequences

- No automatic `SET_HOME`, `RESET`, `UNPARK` or uncertain-reference clear after
  reconnection; reconciliation observes and establishes actual state (D.4).

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.13 (SET_HOME/PARK/UNPARK/RESET); `../audit/ASTRO01_AUDIT.md`
  C.6, D.1, D.3, D.4.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, D.1–D.4; DEF-01/DEF-04 (Part F).

## Supersession

- D09 refined by D25.

## Implementation and validation references

- Firmware `main/motors/motors_enter_error_state.c`, `motors_home.c`, `motors_stop.c`;
  gateway `internal/mount/{park,reset}.go` and reconciliation (D.4).
