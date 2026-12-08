<a id="d36"></a>
# D36 — Minimal result codes

- **Decision:** Accepted.
- **Implementation:** Implemented.
- **Validation:** Host + PROTO01 validated.

## Context

One authoritative result-code catalog, mapped to Alpaca errors in the gateway;
human-readable text is never transmitted.

## Approved decision

Common codes `0–4` (`OK`, `INVALID_REQUEST`, `HANDSHAKE_REQUIRED`,
`INCOMPATIBLE_PROTOCOL`, `INTERNAL`) from `../specifications/PROTO01_COMMON.md` §10. Mount-domain
codes:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | success |
| 10 | OUT_OF_RANGE | a well-formed numerical value outside its permitted operational domain |
| 11 | INVALID_STATE | required execution state not satisfied (busy) |
| 12 | POSITION_UNCERTAIN | a movement refused because the mechanical reference is uncertain |
| 13 | INVALID_AUTHORIZATION | a renewal for an expired/cancelled/superseded/unknown authorization id |

`INVALID_REQUEST` (1) covers malformed syntax/structure; `OUT_OF_RANGE` (10) covers a
finite value outside its domain; the two are distinct and preserved by the gateway.
`POSITION_UNCERTAIN` (12) is emitted by admission checks, not a `MotorResultCode`.
Immediate acceptance (`result == 0`) is distinct from later mechanical completion
(observed via STATE `positioning_completed`/`termination_reason`).

## Established rationale

A minimal code set keeps the gateway's error taxonomy simple and stable, with
`INTERNAL` (4) reserved for genuine internal failures (never a per-axis `13`).

## Consequences

- Command-level `INTERNAL` vs per-axis `INVALID_AUTHORIZATION` are distinct
  (E492) in `MOVE_AXIS_RENEW`.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §8; `../specifications/PROTO01_COMMON.md` §10.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` I.5; E372, E384, E492.

## Implementation and validation references

- Firmware `main/proto/proto_internal.h` (`proto_motor_result_code`); gateway
  `internal/mountproto/cmd.go`, `internal/mountaplaca/errors.go`.
