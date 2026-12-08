# Architecture Decision Records — index

The current authoritative decision records for the mount product. Each record is
keyed by the preserved **D-series identifier** (D01–D37); there is no parallel ADR
numbering. The complete historical evidence trail — including the E-series findings,
owner approvals and validation checkpoints — remains in
[`../audit/ASTRO01_AUDIT.md`](../audit/ASTRO01_AUDIT.md), which is the authoritative evidence,
not the current decision surface.

Status dimensions are independent: **Decision** (Accepted / Proposed / Superseded),
**Implementation** and **Validation** are reported separately and transcribed only
from existing evidence. "Accepted" ≠ "implemented" ≠ "validated".

| D-id | Title | Record | Decision | Implementation | Validation |
|---|---|---|---|---|---|
| D01 | `ra_reference_offset_deg` exposed; firmware owns physical characteristics | [ownership-and-wire-surface](ownership-and-wire-surface.md#d01) | Accepted | Implemented | Host + CDC |
| D02 | Finite move may complete after gateway loss | [home-and-mechanical-reference](home-and-mechanical-reference.md#d02) | Accepted | Implemented | Integrated CDC deferred (7.5.5) |
| D03 | Base tracking may continue after loss | [home-and-mechanical-reference](home-and-mechanical-reference.md#d03) | Accepted | Implemented | Integrated CDC deferred (7.5.5) |
| D04 | GO HOME = SlewTo(0,0); SET HOME firmware-only | [home-and-mechanical-reference](home-and-mechanical-reference.md#d04) | Accepted | Implemented | Host + CDC |
| D05 | Generalized exact positioning (refined by D13) | [angular-interface-and-positioning](angular-interface-and-positioning.md#d05) | Superseded by D13 | Implemented | Host + CDC |
| D06 | GO HOME completes without restoring tracking | [home-and-mechanical-reference](home-and-mechanical-reference.md#d06) | Accepted | Implemented | Host + CDC |
| D07 | Gateway owns intent; firmware owns execution | [ownership-and-wire-surface](ownership-and-wire-surface.md#d07) | Accepted | Implemented | Host + CDC |
| D08 | Firmware astronomical UTC/site removed after migration | [ownership-and-wire-surface](ownership-and-wire-surface.md#d08) | Accepted | Implemented (Go) | Host + CDC |
| D09 | Conditional recovery during faults (refined by D25) | [home-and-mechanical-reference](home-and-mechanical-reference.md#d09) | Superseded by D25 | Implemented | Host |
| D10 | Manual temporal authorization (refined by D24) | [renewable-moveaxis-authorization](renewable-moveaxis-authorization.md#d10) | Superseded by D24 | Implemented | Host |
| D11 | Classify defects per stage; MA06 deferred | [defect-scheduling](defect-scheduling.md#d11) | Accepted | — (scheduling) | — |
| D12 | Angular interface (deg/dps/dps²/ms); canonical internal | [angular-interface-and-positioning](angular-interface-and-positioning.md#d12) | Accepted | Implemented | Host + CDC |
| D13 | Generalized fast positioning + fine correction | [angular-interface-and-positioning](angular-interface-and-positioning.md#d13) | Accepted | Implemented | Host + CDC |
| D14 | Absolute positioning only (revised) | [angular-interface-and-positioning](angular-interface-and-positioning.md#d14) | Accepted | Implemented | Host + CDC |
| D15 | One continuous velocity mechanism (base+manual+timed) | [continuous-velocity-mechanism](continuous-velocity-mechanism.md#d15) | Accepted | Implemented | Host + CDC |
| D16 | Independent signed base velocities | [continuous-velocity-mechanism](continuous-velocity-mechanism.md#d16) | Accepted | Implemented | Host + CDC |
| D17 | SlewAndTrack composite | [tracking-and-composite-lifecycle](tracking-and-composite-lifecycle.md#d17) | Accepted | Implemented | Host + CDC |
| D18 | Global stop on limits; no auto-restore | [global-stop-on-limits](global-stop-on-limits.md#d18) | Accepted | Implemented | Host + CDC (physical pending) |
| D19 | Timed correction replacement; no queue | [continuous-velocity-mechanism](continuous-velocity-mechanism.md#d19) | Accepted | Implemented | Host + CDC |
| D20 | Movement termination; minimal session lifecycle | [motion-admission-and-termination](motion-admission-and-termination.md#d20) | Accepted | Implemented | Host + CDC |
| D21 | Five execution states | [execution-states](execution-states.md#d21) | Accepted | Implemented | Host + CDC |
| D22 | Four-combination velocity admission | [continuous-velocity-mechanism](continuous-velocity-mechanism.md#d22) | Accepted | Implemented | Host + CDC |
| D23 | Tracking session lifecycle | [tracking-and-composite-lifecycle](tracking-and-composite-lifecycle.md#d23) | Accepted | Implemented | Host + CDC |
| D24 | Renewable MoveAxis authorization (250 ms/100 ms, experimental) | [renewable-moveaxis-authorization](renewable-moveaxis-authorization.md#d24) | Accepted | Implemented | Timing not proven |
| D25 | Fault recovery + mechanical reference authority | [home-and-mechanical-reference](home-and-mechanical-reference.md#d25) | Accepted | Implemented | Host + CDC |
| D26 | Defect scheduling per stage | [defect-scheduling](defect-scheduling.md#d26) | Accepted | — (scheduling) | — |
| D27 | 18-command catalog | [command-catalog-and-version](command-catalog-and-version.md#d27) | Accepted | Implemented | Host + CDC |
| D28 | Explicit transitions; no implicit replacement | [motion-admission-and-termination](motion-admission-and-termination.md#d28) | Accepted | Implemented | Host + CDC |
| D29 | `TrackingParams {ra,dec,max_expected_velocity_dps}` | [continuous-velocity-mechanism](continuous-velocity-mechanism.md#d29) | Accepted | Implemented | Host + CDC |
| D30 | MoveAxis authorization identity (reuse transaction id) | [renewable-moveaxis-authorization](renewable-moveaxis-authorization.md#d30) | Accepted | Implemented | Timing not proven |
| D31 | CAPS minimal (no gear/MRES/canonical/chop/pulse) | [ownership-and-wire-surface](ownership-and-wire-surface.md#d31) | Accepted | Implemented | Host + CDC |
| D32 | STATE minimal (no components/astro/canonical) | [ownership-and-wire-surface](ownership-and-wire-surface.md#d32) | Accepted | Implemented | Host + CDC |
| D33 | Operation identity (`operation_id` + completion) | [operation-identity](operation-identity.md#d33) | Accepted | Implemented | Host + CDC |
| D34 | Configuration ownership (guide rates → gateway) | [ownership-and-wire-surface](ownership-and-wire-surface.md#d34) | Accepted | Implemented (Go) | Host + CDC |
| D35 | Precision (position 6 / velocity 9 / accel 6 / duration ms) | [numeric-precision](numeric-precision.md#d35) | Accepted | Implemented | Host + CDC |
| D36 | Minimal result codes | [result-codes](result-codes.md#d36) | Accepted | Implemented | Host + CDC |
| D37 | MOUNT protocol 2 → 3; accessories unchanged | [command-catalog-and-version](command-catalog-and-version.md#d37) | Accepted | Implemented | Host + CDC |

The 14 records group closely related decisions; each D-id remains individually
identifiable and traceable within its record via the `#dnn` anchor above.
