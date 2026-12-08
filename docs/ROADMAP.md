# ROADMAP — Mount product global development roadmap

**Status:** canonical global development roadmap. Supersedes the historical
`Plan_Global_Mount_Firmware.md` snapshot, preserved at
[`docs/audit/Plan_Global_Mount_Firmware.md`](audit/Plan_Global_Mount_Firmware.md).
Full historical evidence and the D/E decision/finding registers live in
[`docs/audit/ASTRO01_AUDIT.md`](audit/ASTRO01_AUDIT.md); current normative decisions in
[`docs/adr/`](adr/README.md).

## Purpose

Single authoritative roadmap for the mount product — the MOUNT firmware and the Go
gateway (`mount_panel`). The EAF/FAN/AMB firmwares follow the same ownership
principles and appear here only for product-level initiatives that span the whole
product. This document establishes the delivery order, dependencies, exit criteria
and current implementation/validation status; it does **not** duplicate the
normative contracts (product/architecture in `PRODUCT_AND_ARCHITECTURE.md`, protocol
in `specifications/PROTO01_SPECIFICATION.md`/`specifications/PROTO01_COMMON.md`, decisions in `docs/adr/`).

## Approved astronomical sequence

```
ASTRO01 → AST01 → AST02 → AST04 → AST05
```

There is **no AST03**. This is the approved sequence. Dependencies may justify
**proposing** a roadmap change, but any actual change to the sequence requires
explicit owner approval. Early research does not authorize implementing a later
initiative out of order.

## Initiative registry

| ID | Scope | Dependency / exit criterion | Status |
|---|---|---|---|
| BASE01 | Pre-REF01 reproducible reference | — | Historical reference; not physically certified |
| REF01 | Common RMT executor | — | Implemented; suspended by a ramp-smoothness regression; retained as the BASE02 recovery point |
| BASE02 | REF01 checkpoint | user commit/tag | Pending user commit/tag |
| REF02 | Mathematical generator (GPTimer + dynamic microstepping) | BASE02 | Implemented, host-validated, CDC-functional-validated; **integral physical validation pending** (3 mounts) |
| MA04 | CDC safety diagnosis + physical drift | — | **Physical validation pending** (Monturita ~10° RA / ~8° DEC drift unresolved) |
| MA05 | MoveAxis normalization + HOME unification with Slew | — | Functionally approved (CDC); mechanical validation under load pending |
| MA06 | Telemetry and velocity contract | MA05 | Pending |
| MA07 | mount_panel / Alpaca integration | MA06 | Pending |
| MA08 | External Tracking | MA07 | Documented, not implemented |
| PROTO01 | Internal USB-CDC protocol simplification | — | Implemented and validated (CDC 3 profiles; Alpaca NRM-HA/BFT; Monturita Alpaca integration pending) |
| PERF01 | Shared state cache (all devices) | after PROTO01, before MA06 | Contract in `docs/specifications/PERF01.md`; implemented in the gateway |
| ASTRO01 | Astronomical/mechanical decoupling | — | In progress: 7.5.3 and **7.5.4 closed** (owner-validated Go checkpoints); **7.5.5 in analysis** |
| AST01 | Sync and astronomical reference | geometry contracts | Pending |
| AST02 | Multi-point alignment model | AST01 | Pending |
| AST04 | Comet tracking | — | Pending |
| AST05 | Satellites and ISS | MA08 | Pending |

## Current checkpoint

ASTRO01.7.5.3 and ASTRO01.7.5.4 are closed as owner-validated Go development
checkpoints (not integrated or physical validation). ASTRO01.7.5.4 — session
lifecycle, authorization renewal and reconciliation — delivered the approved A3
architecture (session-bound motion-intent admission, serialized authorization
publication, the session-bound renewal worker, obsolete-session isolation), with
owner-confirmed build, vet and race-enabled Go regression success; see
[`docs/analysis/ASTRO01_7_5_4_SESSION_RENEWAL_RECONCILIATION_ANALYSIS.md`](analysis/ASTRO01_7_5_4_SESSION_RENEWAL_RECONCILIATION_ANALYSIS.md)
and audit checkpoints K.3.77–K.3.84. A race-enabled pass does **not** establish
exhaustive concurrency correctness, and a Go pass does **not** establish physical CDC
timing.

ASTRO01.7.5.5 — integrated validation (build + unit test + CDC against a live mount) — is
in **analysis**; see
[`docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md`](analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md).
Its execution is not authorized.

Remaining ASTRO01 increments (preserved, not begun):

- **ASTRO01.7.6** — astronomical activation and the single coordinated operational
  deployment (AST-000 preserved until its Go replacement is validated).
- **ASTRO01.7.7** — removal of the obsolete firmware C astronomy.
- **ASTRO01.8** — equivalence, safety and regression validation.
- **ASTRO01.9** — consolidation and closure.

Outstanding physical validation (from the original plan, preserved in
`docs/audit/Plan_Global_Mount_Firmware.md`): REF02 integral physical validation on
all three mounts; MA04 physical drift diagnosis/closure; MA05 mechanical validation
under load; the experimental `max_continuous_dps` ceiling and the 250 ms/100 ms
authorization timing.

**Next action.** Resume the ASTRO01.7.5.5 **analysis** (not execution) — the integrated
validation plan (validation matrix, reusable infrastructure, timing-measurement
methodology, physical prerequisites, owner-side commands). No production or test change
is authorized; ASTRO01.7.6 is not begun.

## Historical and normative references

- Historical roadmap snapshot (v1.2, 2026-11-29): `docs/audit/Plan_Global_Mount_Firmware.md`.
- Historical audit + decision/finding registers: `docs/audit/ASTRO01_AUDIT.md`.
- Normative decisions: `docs/adr/`.
- Product/architecture: `docs/PRODUCT_AND_ARCHITECTURE.md`.
- Protocol: `docs/specifications/PROTO01_SPECIFICATION.md` / `docs/specifications/PROTO01_COMMON.md`.
- PERF01 contract: `docs/specifications/PERF01.md`.
