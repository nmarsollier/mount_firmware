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

| ID      | Scope | Dependency / exit criterion | Status                                                                                                                                                                                           |
|---------|---|-----------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| BASE01  | Pre-REF01 reproducible reference | —                           | Historical reference; not physically certified                                                                                                                                                   |
| REF01   | Common RMT executor | —                           | Implemented; suspended by a ramp-smoothness regression; retained as the BASE02 recovery point                                                                                                    |
| BASE02  | REF01 checkpoint | user commit/tag             | Pending user commit/tag                                                                                                                                                                          |
| REF02   | Mathematical generator (GPTimer + dynamic microstepping) | BASE02                      | Implemented, host-validated, CDC-functional-validated; **integral physical validation pending** (3 mounts)                                                                                       |
| MA04    | CDC safety diagnosis + physical drift | —                           | **Physical validation pending** (Monturita ~10° RA / ~8° DEC drift unresolved)                                                                                                                   |
| MA05    | MoveAxis normalization + HOME unification with Slew | —                           | Functionally approved (CDC); mechanical validation under load pending                                                                                                                            |
| MA06    | Telemetry and velocity contract | MA05                        | Pending                                                                                                                                                                                          |
| MA07    | mount_panel / Alpaca integration | —                           | Implemented (gateway + Alpaca integration, owner-validated via GO-CP1…GO-CP5); physical validation remains outstanding. The original MA06 dependency is removed — telemetry is a separate pending initiative, not a prerequisite of the delivered integration                                                          |
| MA08    | External Tracking | MA07                        | Documented, not implemented                                                                                                                                                                      |
| PROTO01 | Internal USB-CDC protocol simplification | —                           | Implemented and validated — CDC and Alpaca across all three mount profiles (owner-validated)                                                                                                                              |
| PERF01  | Shared state cache (all devices) | after PROTO01, before MA06  | Contract in `docs/specifications/PERF01.md`; implemented in the gateway                                                                                                                          |
| ASTRO01 | Astronomical/mechanical decoupling | —                           | In progress: MOUNT v4 firmware (CP1–CP6) and gateway (GO-CP1–GO-CP5) owner-validated; **7.7 CLEAN-CP0 + CLEAN-CP1.1 + CLEAN-CP1.2 + CLEAN-CP1.3 + CLEAN-CP2 + CLEAN-CP3 + CLEAN-CP4 + CLEAN-CP5 implemented** (obsolete astro modules, legacy motors, package/header organization, gateway Go cleanup, Wails/frontend cleanup, coordinated H300 rename, residual audit and documentation reconciliation), CLEAN-CP0…CLEAN-CP5 owner-accepted; **ASTRO01.7.7 closed** |
| MA09    | Fixed Motion Configurations | ASTRO01                        | Planned / Experimental — `docs/specifications/MA09_SPECIFICATION.md` (supersedes earlier MA09 proposals); not implemented during ASTRO01 cleanup                                                                                                                        |
| AST01   | Sync and astronomical reference | geometry contracts          | Pending                                                                                                                                                                                          |
| AST02   | Multi-point alignment model | AST01                       | Pending                                                                                                                                                                                          |
| AST04   | Comet tracking | —                           | Pending                                                                                                                                                                                          |
| AST05   | Satellites and ISS | MA08                        | Pending                                                                                                                                                                                          |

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

The **MOUNT v4 firmware** implementation proceeds in six authorized checkpoints (firmware C
first, Go/protocol later): 1. Continuous configuration and unified TRACKING (**checkpoint 1
complete and owner-validated** — audit K.3.133); 2. MoveAxis and PulseGuide interaction
(**complete and owner-validated** — audit K.3.135, K.3.137); 3. Finite-positioning transitions
(**complete and owner-validated** — audit K.3.134, K.3.138); 4. Control operations
(**complete and owner-validated** — audit K.3.139); 5. MOUNT v4 protocol consolidation
(**complete and owner-validated** — audit K.3.140); 6. Complete firmware validation
(**complete and owner-accepted** — audit K.3.141). The MOUNT v4 mechanical firmware
implementation is **complete and its production code is now frozen**; physical validation and
ASTRO01.7.7 (obsolete C astronomy cleanup) remain pending.

The **MOUNT v4 gateway migration** proceeds in the GO-CP sequence (the analysis `GO-CP0` and the
GO-CP1…GO-CP5 records live in the gateway's own documentation at
`mount_panel/docs/analysis/ASTRO01_GOCP0_GATEWAY_MIGRATION_ANALYSIS.md`): **GO-CP1 — MOUNT v4 protocol
migration — implemented and owner-validated** (audit K.3.142); **GO-CP2 — `opMu` replaces A3 —
implemented and owner-validated** (audit K.3.143); **GO-CP3 — consumer simplification + E532/E533/E534 —
implemented and owner-validated** (audit K.3.144); **GO-CP4 — functional and integration regression
consolidation — implemented and owner-validated** (audit K.3.145); **GO-CP5 — final gateway audit and
integration readiness — implemented, pending owner validation** (audit K.3.146). Operational deployment
remains deferred to the coordinated activation stage (ASTRO01.7.6).

**Checkpoint-5 note (protocol v4).** The firmware now speaks MOUNT protocol v4 (`proto = 4`):
command id 6 is the unified `TRACKING` (two velocity parameters) and id 7 (`TRACKING_UPDATE`) is
retired and unassigned. This is a breaking revision requiring coordinated firmware and gateway
deployment; the temporary incompatibility with the existing v3 gateway is intentional during
development and must not be operationally deployed before the coordinated activation increment
(ASTRO01.7.6).

**Checkpoint-3 carry-over (D18 compliance defect — audit K.3.134).** Resolved in checkpoint 3
(K.3.138): a finite axis truncated by an unexpected limit now reports `GEN_FINISH_LIMIT` as soon as it
is clamped and settled, so the coordinator stops the other axis immediately rather than waiting for the
originally planned trajectory to expire.

Remaining ASTRO01 increments (approved cleanup sequence, in order — not merged or renumbered):

- **ASTRO01.7.6** — astronomical activation already performed (the gateway GO-CP migration
  activated the Go astronomical authority); the single coordinated operational release
  certification remains pending (physical validation). AST-000 preserved until its Go
  replacement is validated.
- **ASTRO01.7.7** — removal of the obsolete firmware C astronomy:
  - **CLEAN-CP1.1** — firmware astronomy (`main/mount`, `main/geometry`, `slew_ramp`,
    `proto_query`) removed (audit K.3.154).
  - **CLEAN-CP1.2** — legacy motors machinery + the FW-07 guide-MRES correction (K.3.155).
  - **CLEAN-CP1.3** — package and header organization (owner-accepted, audit K.3.157).
  - **CLEAN-CP2** — gateway Go cleanup (owner-accepted, audit K.3.158).
  - **CLEAN-CP3** — Wails/frontend cleanup (owner-accepted, audit K.3.159).
  - **CLEAN-CP4** — coordinated H300 rename (owner-accepted, audit K.3.160).
  - **CLEAN-CP5** — residual audit and documentation reconciliation (owner-accepted, audit K.3.161).
  - **CLEAN-CP5.1** — repository hygiene + logical Alpaca identity + mechanical/CAPS analysis
    (owner-accepted, audit K.3.162).
  - **CLEAN-CP5.3** — mechanical capability authority + MOUNT v5 (owner-accepted, audit K.3.163).
  See [`docs/analysis/ASTRO01_7_7_CLEANUP_ANALYSIS.md`](analysis/ASTRO01_7_7_CLEANUP_ANALYSIS.md)
  (K.3.153–K.3.164). CLEAN-CP0 through CLEAN-CP5.3 are owner-accepted; ASTRO01.7.7 is closed.
- **ASTRO01.8** — equivalence, safety and regression validation.
- **ASTRO01.9** — final consolidation.

Outstanding physical validation (from the original plan, preserved in
`docs/audit/Plan_Global_Mount_Firmware.md`): REF02 integral physical validation on
all three mounts; MA04 physical drift diagnosis/closure; MA05 mechanical validation
under load; the experimental `max_continuous_dps` ceiling and the 250 ms/100 ms
authorization timing.

**Next action.** The MOUNT v4 firmware (CP1–CP6) and gateway (GO-CP1–GO-CP5) are complete and
owner-validated, and the CDC/Go CDC/Alpaca/Wails validation passed across all three profiles
(audit K.3.141–K.3.152). ASTRO01.7.7 cleanup is complete through CLEAN-CP5.3 (K.3.153–K.3.164) and
owner-accepted; both repositories are owner-committed after successful software validation, and ASTRO01.7.7 is
closed. The active checkpoint is ASTRO01.8 (equivalence, safety and regression validation), followed by
ASTRO01.9; ASTRO01.7.6
(coordinated operational deployment) is not begun until the cleanup and the equivalence regression
are complete.

## Historical and normative references

- Historical roadmap snapshot (v1.2, 2026-11-29): `docs/audit/Plan_Global_Mount_Firmware.md`.
- Historical audit + decision/finding registers: `docs/audit/ASTRO01_AUDIT.md`.
- Normative decisions: `docs/adr/`.
- Product/architecture: `docs/PRODUCT_AND_ARCHITECTURE.md`.
- Protocol: `docs/specifications/PROTO01_SPECIFICATION.md` / `docs/specifications/PROTO01_COMMON.md`.
- PERF01 contract: `docs/specifications/PERF01.md`.
