# D27, D37 — Command catalog and protocol version

- **Decision:** Accepted (both).
- **Implementation:** Implemented (firmware v3 + gateway client).
- **Validation:** Host + PROTO01 validated; coordinated operational deployment is
  the ASTRO01.7.6 increment.

## Context

The wire protocol is renumbered to a minimal 18-command catalog, and the version
advances with no compatibility layer.

## Approved decisions

<a id="d27"></a>
### D27 — command inventory (18 commands)

`HANDSHAKE(0), CAPS(1), STATE(2), CONFIG_GET(3), CONFIG_LIMITS(4), SLEW_TO(5),
TRACKING_START(6), TRACKING_UPDATE(7), TRACKING_STOP(8), SLEW_AND_TRACK(9),
MOVE_AXIS(10), MOVE_AXIS_RENEW(11), PULSE_GUIDE(12), STOP(13), SET_HOME(14),
PARK(15), UNPARK(16), RESET(17)`. Removed: CONFIG_GUIDE, GO-HOME, relative MOVE,
fine-correction, tracking-mode and MoveAxis-cancel (all folded into the catalog or
moved to the gateway).

<a id="d37"></a>
### D37 — MOUNT protocol version 2 → 3; accessories unchanged

MOUNT v3 (`proto = 3`, ids 0–17) replaces MOUNT v2 (`proto = 2`, ids 0–20) with no
build flag, no dual dispatch, no permanent compatibility layer; the handshake
rejects incompatible versions with `INCOMPATIBLE_PROTOCOL`. The three accessory
firmwares (EAF/FAN/AMB) keep their own protocols unchanged. Astronomical commands/
fields removed from the wire become gateway-owned Go responsibilities; no existing
Alpaca behaviour is removed before its replacement is operational.

## Established rationale

A minimal mechanical-only catalog removes the astronomical surface from the wire and
makes the gateway the single astronomical authority, while a clean version bump
avoids a permanent compatibility layer.

## Consequences

- All 14 non-read commands are idempotency-cached (E486).
- The obsolete firmware C astronomy is preserved (AST-000) until its Go replacement
  is validated.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5 (catalog), §2 (migration); `../specifications/PROTO01_COMMON.md` §11
  (per-device command-id scoping).

## Subsequent refinements

- **MOUNT v4 protocol consolidation (checkpoint 5, 2026-12-09).** The catalog advances to 17
  commands and the version to `proto = 4`: command id 6 is the unified `TRACKING` (two velocity
  parameters, `max_expected_velocity_dps` removed from the wire) and id 7 (`TRACKING_UPDATE`) is
  retired and unassigned; every other id is preserved. `SLEW_AND_TRACK` drops the
  `max_expected_velocity_dps` wire field (four parameters). This is a breaking revision requiring
  coordinated firmware and gateway deployment; no compatibility alias, dual dispatch or
  translation layer. The accessory protocols are unchanged. This supersedes the D27 18-command
  inventory and the D37 `proto = 3` version (the historical decisions remain recorded here); the
  authoritative catalog is now `PROTO01_SPECIFICATION.md` §5 (see audit K.3.140).
- **Device-scoped command and domain-result allocation (owner-approved,
  2026-12-08).** Command ids and domain result codes are scoped **per device** and
  authoritative in each device specification; the shared command ids are `0`
  (HANDSHAKE), `1` (CAPABILITIES, reserved by AMB) and `2` (STATE / `STATE_DEVICE`),
  and the common result codes are `0–4`. This supersedes the former PROTO01_COMMON
  §11 "global allocation registry"; it preserves every existing wire assignment
  (D27/D37 catalog, accessory numbering) and introduces no new allocation rule. It
  resolves E531's policy component (see the audit K.3.76).

## Historical source references

- `../audit/ASTRO01_AUDIT.md` I.2, I.14; D37/E369; E486; K.3.76 (allocation policy).

## Implementation and validation references

- Firmware `main/proto/proto_dispatch.c`, `proto_control.c`, `proto_action.c`;
  gateway `internal/mountproto/{cmd,client,control,action}.go`.
