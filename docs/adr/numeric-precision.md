<a id="d35"></a>
# D35 — Numeric precision

- **Decision:** Accepted.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

Wire serialization must have a fixed decimal precision, distinct from internal float
precision and physical accuracy.

## Approved decision

Precision (decimal counts, D35/E362): positions (`ra_deg`, `dec_deg`) and limits —
**6 decimals**; velocities (all velocity fields) — **9 decimals**; acceleration
(`accel_dps2`, `decel_dps2`) — **6 decimals**; duration — integer milliseconds.

Incoming values may carry fewer decimals; outgoing values are formatted at the
declared precision. Exact-integer serialization for int64 counters/steps; fixed-
decimal float serialization. Wire precision is distinct from internal float
precision and physical accuracy.

## Established rationale

A fixed, declared precision makes the wire deterministic and independently
verifiable without exposing the firmware's internal quantization.

## Consequences

- No floating formatting drift between firmware and gateway; both enforce identical
  grammar and bounds.

## Related normative contracts

- `../specifications/PROTO01_COMMON.md` §7; `../specifications/PROTO01_SPECIFICATION.md` §11.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` I.12; E362.

## Implementation and validation references

- Firmware `main/proto/proto_csv.c`; gateway `internal/proto/csvfield.go`.
