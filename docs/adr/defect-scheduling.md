# D11, D26 — Defect scheduling and stage classification

- **Decision:** Accepted (both).
- **Implementation:** Governance/scheduling decision (not code).
- **Validation:** Not applicable (process decision).

## Context

Defects are classified and scheduled per stage so that safety corrections are not
performed out of sequence, and later telemetry work is deferred.

## Approved decisions

<a id="d11"></a>
### D11 — classify defects per stage; MA06 deferred

Defects are classified per stage; MA06 (velocity telemetry) is deferred.

<a id="d26"></a>
### D26 — defect scheduling per stage

Out-of-sequence correction of DEF-01/DEF-04 (safety defects) requires an explicit
report + owner approval; the audit does not request any without authorization.

## Established rationale

Ordered, authorized correction of safety-critical defects prevents speculative
changes and keeps telemetry work from blocking the mechanical core.

## Consequences

- A failed test never authorizes a product change; the governance hierarchy
  (owner decision → approved contract → implementation → tests) applies.

## Related normative contracts

- `CLAUDE.md` (governance section); `../audit/ASTRO01_AUDIT.md` Part F (DEF-01–DEF-07).

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, Part F; D26 critical-safety note.

## Implementation and validation references

- Process-only; no code artifact.
