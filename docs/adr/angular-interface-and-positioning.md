# D12, D14, D05, D13 — Angular interface and absolute positioning

- **Decision:** Accepted (D12, D13, D14); D05 **superseded** by D13.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

The mechanical interface needs a stable angular unit system and a positioning
primitive that reaches an absolute destination exactly, without mode flags or
relative logic leaking onto the wire.

## Approved decisions

<a id="d12"></a>
### D12 — angular interface

Physical angular quantities at the boundary: position/displacement in degrees,
velocity in degrees/second, acceleration in degrees/second², duration in
milliseconds. Canonical integer coordinates are internal firmware detail; the
gateway does not implement a quantization model. Preserve REF02 canonical position
authority.

<a id="d14"></a>
### D14 — absolute positioning only (revised)

`SlewTo` always receives absolute mechanical angular destinations
`{ra_deg, dec_deg}` starting from REST. A relative displacement is resolved by the
gateway (confirm REST → fresh executed position → absolute destination → SlewTo).
No mode flags, no relative commands, no firmware relative logic.

<a id="d05"></a>
### D05 — generalized exact positioning (superseded by D13)

The original "generalized exact positioning" requirement is refined into D13.

<a id="d13"></a>
### D13 — generalized fast positioning + fine correction

`SlewTo` performs primary fast move → residual evaluation → fine correction → final
verification, for all finite moves. Fine correction is internal to SlewTo. No speed
parameter (E358): the firmware owns finite velocity and planning policy
(`max_slew_dps`, accel/decel, chopper). Preserve REF02 + finite planner, no slowing
to erase residual, no unbounded iterations, limit-safe target quantization, never
modify counters or SET HOME.

## Established rationale

A single absolute positioning primitive with firmware-internal fine correction
eliminates mode flags and keeps the gateway free of quantization knowledge, while
preserving exact HOME reachability.

## Consequences

- No relative move on the wire; `MoveAxisBy` reimplements nudge as an absolute slew.
- Fine correction is deterministic and limit-safe; no external exact-flag.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.6 (SLEW_TO); `../PRODUCT_AND_ARCHITECTURE.md`.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.1, B.3; Part E (quantization); REF02 in the roadmap.

## Supersession

- D05 refined by D13.

## Implementation and validation references

- Firmware `main/motors/motors_slew_to_angle.c`, `motors_motion_task.c` (fine
  correction); gateway `internal/mount/slew.go`.
