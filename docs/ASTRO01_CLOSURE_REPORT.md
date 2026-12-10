# ASTRO01 — Final Closure Report

**Status:** ASTRO01 **completed and formally closed** — the final documentation increment passed
independent review and the owner accepted it; ASTRO01.8 and ASTRO01.9 are accepted and closed.
**Reference date:** 2026-12-10.
**Repositories:** `~/Dev/mount_firmware` (firmware C + firmware-owned documentation and the
historical audit) and `~/Dev/mount_panel` (gateway Go + the central shared project documentation,
relocated there as part of ASTRO01.9).

This is a self-contained closure report for the ASTRO01 astronomical/mechanical decoupling
initiative. It records accepted evidence and limitations as supplied by the owner; it does not
manufacture certification claims, timestamps, test counts or logs that were not supplied.

---

## 1. Original ASTRO01 objectives

Decouple astronomical calculation from mechanical execution across the mount product:

- The firmware becomes a complete **mechanical mount controller** (positioning, continuous
  tracking, manual movement, guiding, parking, stopping, mechanical reference).
- The gateway (**mount_panel**, Go) becomes the **astronomical mount** (site, time, sidereal time,
  coordinate transforms, geometry, GOTO planning, pier-side, tracking rates, guide directions).
- The obsolete firmware-C astronomy is removed (AST-000), replaced by the gateway Go authority.
- The wire protocol is consolidated to the restricted CSV **MOUNT v5** contract.
- The consolidated architecture is validated for **equivalence, safety and regression**.

## 2. Final architectural responsibilities

| Layer | Owns |
|---|---|
| **Firmware C** | mechanical/electromechanical behavior, physical profile parameters, mechanical scaling, signed movement rates, motion execution, GPTimer STEP generation, canonical executed-position accounting, MRES selection, mechanical and operational limits, safety admission and fault handling, static effective manual capability. |
| **Gateway Go** | astronomical calculations, time and site, coordinate transformations, geometry, GOTO planning, pier-side decisions, operational coordination, session ownership, Alpaca publication, Wails application behavior. |
| **Protocol** | MOUNT v5 (`proto = 5`): seventeen active commands, sixteen-field CAPS, firmware-owned effective manual capability, unified `TRACKING` id 6, retired id 7, `SLEW_AND_TRACK` id 9, strict CSV grammar, independent accessory protocols, no MOUNT v4 compatibility mode. |

## 3. Completed milestones

- **MOUNT v4 firmware** CP1–CP6 (owner-validated, audit K.3.133–K.3.141).
- **Gateway migration** GO-CP1–GO-CP5 (owner-validated, audit K.3.142–K.3.146).
- **ASTRO01.7.7 cleanup** CLEAN-CP0…CLEAN-CP5.3 (owner-accepted, audit K.3.153–K.3.163): obsolete
  firmware-C astronomy, legacy motors machinery, package/header organization, gateway Go cleanup,
  Wails/frontend cleanup, coordinated H300 rename, residual audit/documentation reconciliation,
  mechanical capability authority + MOUNT v5.
- **ASTRO01.8** validation campaigns: Stage A (hardware-free), Stage B (hardware CDC), Stage C
  (hardware-backed Alpaca), Stage D (qualitative physical) — owner-accepted (see §6–§10).

## 4. Accepted intentional behavioral changes (not regressions)

- MOUNT v5: sixteen-field CAPS with the firmware-owned static effective manual capability
  (`max_manual_dps`), `proto = 5`; the seventeen commands and their IDs are unchanged, id 7 retired.
- H300 mount identity (former `NRM-HA`/`nrm-ha` → `H300`) and the `lim_H300` NVS namespace.
- NRM logical Alpaca identities (`NRM - MOUNT`/`nrm-telescope-001`, and the three accessory names).
- Removal of the duplicated gateway `moveAxisMaxDps` constant (now firmware-reported).
- Removal of obsolete firmware-C astronomy and obsolete frontend controls (manual date/time button,
  ignored positioning-speed parameters).

## 5. Preserved mechanical and operational contracts

REF02 GPTimer STEP execution; canonical executed-position authority; H300/BFT/Monturita mechanical
profiles; H300 `lim_H300` namespace; NRM logical Alpaca identities; the SQLite event schema (v3,
retained `max_expected_dps` column); PERF01 state cache; K.3.151 cache publication; K.3.152 relative
movement + tracking preservation; E530 AbortSlew serialization; E534 Slewing semantics; the
`opMu → reqMu → mu` lock ordering (with `opMu → limitsMu` and `configMu → mu`); rejected-operation
preservation; the existing motion-safety mechanisms (HOME/SET_HOME, STOP, LIMIT/D18, MRES policy,
renewable MoveAxis authorization, PulseGuide, SLEW_AND_TRACK). No obsolete astronomical firmware
interface, historical motion engine, redundant mechanical limit or retired compatibility layer was
restored.

## 6. Software acceptance evidence (Stage A, owner-confirmed)

The owner confirmed successful completion of all seventeen hardware-free checks: Host H300, Host
BFT, Host Monturita, PROTO C and Python, ESP-IDF builds for H300/BFT/Monturita, Go build, Go vet, Go
tests, Go race tests, integration vet, CDC integration compile-only, Alpaca integration
compile-only, frontend `npm test`, frontend `npm build`, and the Wails production build. No detailed
test counts or logs are restated here beyond what was supplied.

## 7. Hardware CDC acceptance evidence (Stage B, owner-confirmed)

All three mounts (H300, BFT, Monturita) were validated. The Go CDC campaign ran seven tests per
mount (`TestHandshakeCaps`, `TestStateConfig`, `TestSessionReconnect`, `TestMoveAxisSustainedRenewal`,
`TestStopClearsManual`, `TestMoveAxisIndependentAxes`, `TestMoveAxisDuringMaintainedTracking`) —
twenty-one across the three profiles, owner-confirmed. The Python CDC campaigns ran successfully for
all three profiles, owner-confirmed. An earlier incorrect test-name invocation produced
`PASS [no tests to run]`; it was corrected using the actual test inventory and the intended test
executed successfully — the empty invocation is not acceptance evidence.

## 8. Alpaca integration acceptance evidence (Stage C, owner-confirmed)

The Alpaca Telescope integration campaigns passed for H300, BFT and Monturita. The H300 campaign
initially reached the Go test runner's default ten-minute global timeout while
`TestProlongedMixedSession` had been running ~9 s (previously completed tests had passed or been
skipped for documented reasons); the remaining tests were re-run with an explicit thirty-minute
global suite timeout and confirmed successful. This was an incomplete campaign caused by the global
execution budget, **not** a product assertion failure — no individual operation timeout, assertion,
tolerance or production behavior was changed. The owner also confirmed satisfactory functional
operation of `NRM - EAF`, `NRM - AMB` and `NRM - FAN` by functional observation (not an
independently recorded automated accessory campaign).

## 9. Accessory functional acceptance

`NRM - EAF`, `NRM - AMB`, `NRM - FAN` were confirmed functionally satisfactory by owner-performed
observations. This is distinct from the automated mount campaigns.

## 10. Qualitative physical acceptance (Stage D)

The owner confirmed satisfactory physical operation of the three mounts and accessories. Stage D is
accepted as **qualitative, observational** physical validation.

## 11. Quantitative physical validation limitations (explicit)

Stage D did **not** produce a quantitative physical measurement dataset. Consequently:

- No certified historical physical measurement baseline exists.
- No independent physical pointing-accuracy certification was established.
- No quantitative tracking-error, backlash, periodic-error or loaded-performance certification was
  established.
- No numerical equivalence to a historical physical reference can be claimed.
- Numerical accuracy must not be inferred from successful Host, CDC or Alpaca tests.

Quantitative physical characterization is preserved as **future work**, not claimed as performed.

## 12. Historical incidents and their dispositions

- **Firmware Host intermittent failure (K.3.163/K.3.164):** one unidentified intermittent
  Host-suite failure whose test name and traceback were not retained; subsequent complete runs
  succeeded; the cause remains **unknown** and is not classified as proven pre-existing, resolved or
  harmless. The log-capture policy is preserved for future recurrence.
- **Gateway test-fixture ordering defect (`motion_intent_test.go`):** a distinct gateway
  test-fixture logical ordering race (signalled before the request history was recorded) was
  identified, independently reviewed, corrected with minimal test-only changes, stress-validated
  (fifty repetitions of each affected test), and followed by a complete green gateway validation.
  The gateway fixture correction does **not** explain the unidentified firmware Host failure.

## 13. Consolidated baseline identifiers

- Firmware archive `mount_firmware(20261210-205819).zip` — commit
  `2fb709477886e291d1cf7d1149a7fb6a51dfcc44`.
- Gateway archive `mount_panel(20261210-205819).zip` — commit
  `66e01f6e2b0621f6a844fd695f19040399fcacc5`.

(Identifiers independently extracted from the reference ZIP archives.)

## 14. Remaining operational safety requirements

- H300 `lim_H300` customized-limit restoration and verification (`CONFIG_GET`) remains a mandatory
  operator prerequisite before physical movement; the exact restored limits and any independent
  verification are not recorded here unless supplied.
- HOME preservation (never redefine HOME automatically; never use `set_home` to correct drift or
  clear `position_uncertain`), position-certainty discipline, and global STOP precedence remain in
  force.

## 15. Future work explicitly outside ASTRO01

- **MA09** — experimental MRES evolution (planned/experimental).
- **AST01** — astronomical sync and reference.
- **AST04 / AST05 (incl. "Tracking ISS v2")** — comet / satellite and ISS tracking.
- **Quantitative physical characterization** — the Stage D quantitative baseline not yet captured.
- **USB01** — persistent serial-port discovery optimization (proposed).
- **UI01–UI04 / UI04.1** — device-disconnection confirmation, sidereal-multiplier labels, compact
  mount identity/status, Mount+Movement tab merge, compact coordinate entry (proposed).
- **Bright-star catalog** — small local catalog integrated into Slew to Coordinates (proposed;
  identifier to be confirmed — the requested `AST02` label conflicts with the existing
  "Multi-point alignment model").
