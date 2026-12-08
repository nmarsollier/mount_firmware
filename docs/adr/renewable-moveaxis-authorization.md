# D10, D24, D30 — Renewable MoveAxis authorization

- **Decision:** Accepted (D24, D30); D10 **superseded** by D24.
- **Implementation:** Partially implemented across the product. Implemented and
  validated: the firmware authorization mechanism (authorize/renew/expire/invalidate)
  and the Go protocol support (`MoveAxis` returns the authorization id;
  `MoveAxisRenew` combined per-axis outcomes). **Pending:** the gateway renewal
  scheduler (E484) and the integrated reconciliation (E486/E487, ASTRO01.7.5.4/7.5.5).
- **Validation:** Firmware authorization + Go client host/PROTO01-validated.
  **Timing not proven** — the 250 ms / 100 ms figures are experimental and
  unvalidated under real load; the accepted values are not demonstrated timing
  guarantees.

## Context

Manual continuous motion must be safety-gated by a temporal authorization so that a
lost or silent gateway cannot leave the mount moving indefinitely.

## Approved decisions

<a id="d10"></a>
### D10 — manual-movement temporal authorization (superseded by D24)

The original temporal-authorization requirement is refined into D24.

<a id="d24"></a>
### D24 — renewable MoveAxis authorization (experimental)

Duration **250 ms**, renewal **100 ms** (experimental; not proven). Firmware
monotonic time; per-axis. `MoveAxis {axis, velocity_dps}` creates/replaces the
authorization; zero velocity cancels and invalidates it. `MoveAxisRenew
{ra_authorization_id, dec_authorization_id}` reuses the originating MoveAxis
transaction id (D30); id `0` = no renewal (outcome `0`, not `13`); nonzero valid →
`0`; nonzero invalid/expired/cancelled/superseded → `13`. Each axis evaluated
independently; renewal never modifies velocity or creates a correction; renewal does
not require an active TRACKING state (E381). Expired/cancelled/replaced
authorizations cannot be reactivated; duplicate renewals must not extend more than
once. Invalidate on cancellation/expiration/replacement/tracking-termination/STOP/
fault/limit/session-replacement. `boot_id` alone does not identify session
replacement. No watchdog, no external-client monitoring.

<a id="d30"></a>
### D30 — authorization identity

The MoveAxis authorization id is the originating transaction id (no independent
generator); per-axis renewal. It becomes the principal `operation_id` only when a
MOVE_AXIS **initiates** a session from REST; a manual correction within an active
session does not replace the principal operation identity.

## Established rationale

Reusing the transaction id as the authorization id removes a second identity space;
the half-open deadline gives the firmware sole authority over when an authorization
expires, and the gateway renews only while it holds a live authorization.

## Consequences

- The gateway must schedule renewal (~100 ms) while a manual authorization is
  active, or the correction expires and the firmware removes it within ~250 ms.
- A renewal transaction id is **not** a replacement authorization identity; no
  automatic expired-authorization resurrection.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.9–§5.10, §6.6; `../audit/ASTRO01_AUDIT.md` D.2.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` B.0, D.2; E484/E486/E487 (deferred); E381, E492.

## Supersession

- D10 refined by D24.

## Implementation and validation references

- Firmware `main/motors/motors_motion_task.c` (`motors_move_axis_authorize/renew/
  expire_check/invalidate`); gateway `internal/mountproto/control.go`
  (`MoveAxis`, `MoveAxisRenew`). Gateway renewal scheduling is the active
  ASTRO01.7.5.4 investigation.
