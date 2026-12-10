# VALIDATION — Firmware validation summary

Current validation overview. This document distinguishes **validation
requirements** from **validation evidence**, and distinguishes host validation from
physical validation and implementation completion from operational activation. The
detailed historical evidence (per-checkpoint results, findings, corrections) lives
in `docs/audit/ASTRO01_AUDIT.md`; this file is the current overview, not a duplicate.

## Validation methodology

Three tiers, executed by the owner and reported in the audit:

1. **Host** — production C compiled with the RTOS and hardware generator
   (REF02/GPTimer) mocked; exercises the mathematical core, admission, tracking and
   authorization logic without hardware.
2. **Protocol (proto_unit)** — pure CSV framing/parser/handshake/idempotency/session
   conformance, no hardware.
3. **CDC** — the protocol suite against a real mounted device (auto-detected port),
   plus mechanical/physical scenarios.

Physical/bench validation is a distinct, higher tier and is tracked separately.

## Incremental validation policy (agent execution)

The incremental restriction applies to **firmware C only**. For the **Go gateway**
(`mount_panel`), complete hardware-free build and regression validation is authorized during
implementation (see below).

During firmware implementation and review corrections, the agent:

- Compiles the affected components.
- Executes only the tests directly relevant to the implemented change and its affected
  dependency regressions.
- Uses **NRM-HA** as the default firmware test profile.
- Executes additional profiles only when the change specifically affects their mechanical
  configuration or profile-dependent behaviour.
- Does **not** run `make -C test/host test-all`, the full regression suite, or all-profile
  validation.
- Does not repeat unaffected protocol or integration tests.
- Reports the exact commands executed and their focused results, and clearly distinguishes
  focused validation from complete regression validation.

For the **Go gateway** (`mount_panel`), the agent is authorized to run complete hardware-free
validation during implementation — `go build ./...`, `go vet ./...`, `go test ./...`, and
`go test -race ./...` (plus frontend `node --test` when frontend changes are involved) — when
appropriate after implementation and before checkpoint delivery, without repeating suites whose
sources have not changed. Hardware, serial, CDC, real-device Alpaca integration, flashing,
Git, SQL and user-data restrictions remain unchanged.

The **owner** executes the complete regression suites at checkpoint acceptance and final
integration milestones, and owner acceptance remains mandatory for checkpoint closure. This
policy reduces execution time without reducing regression coverage, safety requirements or
final acceptance criteria.

## Testing strategy (owner-approved)

- **Alpaca integration is the primary functional regression suite** (gateway
  `mount_panel/test/alpaca`, `integration` tag): end-to-end functional equivalence against a
  live mount through the production gateway.
- **UI testing complements Alpaca** for application-specific functionality (settings,
  observer-site missing-vs-valid-zero, connection chips, joystick enablement/speed/release,
  control availability vs state, RA/DEC/LST rendering, error presentation).
- **Specialised lower-level suites** (firmware `test/host` + `test/proto`; gateway unit +
  `test/cdc`) remain responsible for implementation-specific guarantees (mechanical motion,
  protocol, session, authorization renewal).

The ASTRO01.7.5.5 migration objective is complete functional equivalence through the Alpaca
suite, not a larger number of direct CDC tests.

## Firmware profile coverage

- **NRM-HA** (German equatorial), **BFT** (fork), **Monturita** (bench German
  equatorial). All three profiles are built and exercised; the host suite runs
  across every profile.

## Host validation

- Scope: fine positioning, tracking, MoveAxis authorization, slew admission and
  completion, stop barrier, unified tracking, microstep selection, curve/step
  generator, profile contract, emission delay.
- Commands: `make -C test test-host` (or `make -C test/host test-all`).
- Status: **host-validated** — the owner has confirmed the host suite green across
  profiles at multiple checkpoints (see the audit K.3.x). Exact pass counts are not
  restated here.

## Protocol validation

- Scope: framing, numeric grammar, handshake, idempotency, session recovery,
  transport conformance (PROTO01_COMMON §12).
- Command: `make -C test test-proto`.
- Status: **validated** (owner-confirmed; see the audit).

## CDC integration validation

- Scope: the seven mechanical CDC modules migrated to MOUNT v3, plus tracking/
  authorization/limits scenarios; HOME-preservation rules apply throughout.
- Commands: `make -C test test-cdc NRM_TEST_PROFILE=…` per profile.
- Status: **CDC-functional-validated** for the migrated mechanical suite (collection
  accepted; functional runs owner-confirmed at ASTRO01.7.5.2/7.5.3). The deferred
  astronomical CDC files remain excluded from collection until their Go replacement
  is operationally validated.

## Mechanical and physical validation

- **Pending** and required before closing REF02/MA04/MA05: integral physical
  validation on all three mounts (NRM-HA, BFT, Monturita) — the ~10° RA / ~8° DEC
  Monturita drift (MA04) is unresolved; the `max_continuous_dps` continuous ceiling
  (2.5, experimental) awaits bench validation for resonances, direct start, reversal,
  desync, vibration-without-rotation, repeatability and load; MoveAxis mechanical
  validation under load is pending.
- Not claimed: physical smoothness, positional drift across MRES transitions, and
  STOP-during-fine-correction (not deterministically interruptible in the host
  harness).

## Cross-component validation

- Gateway ↔ firmware CDC communication against the MOUNT v3 client is the
  ASTRO01.7.5.5 integrated-validation increment (pending). Alpaca NRM-HA/BFT were
  exercised against the earlier protocol; Monturita Alpaca integration is pending.

## Safety validation requirements

Preserved and mandatory (HOME-preservation rules, CLAUDE.md): the CDC suite must
never redefine HOME, never use `set_home` to correct drift or clear
`position_uncertain`, and must abort on lost position certainty or failed stop.
STOP-during-ERROR (DEF-05), SET HOME gating (D25), CONFIG_LIMITS-at-rest (E378) and
MoveAxis renewal/expiry are the named CDC safety cases.

## Outstanding physical validation

- REF02 integral physical validation (3 mounts) — condition to close REF02.
- MA04 physical drift diagnosis/closure.
- MA05 mechanical validation under load.
- The experimental 250 ms/100 ms MoveAxis authorization timing and the 2.5°/s
  continuous ceiling — accepted values, not demonstrated guarantees.

## Known limitations

- Sub-microsecond fault-between-publication-stages interleavings are not
  deterministically exercised (no simulation framework).
- Power-liveness (`s_power_ok`) is a cached liveness indicator, not a motion
  component; its staleness is a documented benign gap.
- Reported historical figures (e.g. the REF01.4/MA04 counts in the roadmap) are
  reported values, not independent re-execution.

## Current development checkpoint

- **ASTRO01.7.5.3** — closed as an owner-validated Go development checkpoint (not
  integrated or physical validation).
- **ASTRO01.7.5.4** — closed: the A3 session-lifecycle / authorization-renewal /
  reconciliation architecture is implemented and owner-confirmed Go-validated (build,
  vet, race-enabled regression, full regression). A race-enabled pass does not establish
  exhaustive concurrency correctness, and a Go pass does not establish physical CDC
  timing.
- **ASTRO01.7.5.5** — integrated validation, in analysis
  (`docs/analysis/ASTRO01_7_5_5_INTEGRATED_VALIDATION_ANALYSIS.md`); execution not
  authorized.
- Next: ASTRO01.7.6 (coordinated activation), ASTRO01.7.7 (obsolete C astronomy removal),
  then ASTRO01.8 (equivalence/safety/regression validation) and ASTRO01.9 (consolidation
  and closure).

## References

- `docs/audit/ASTRO01_AUDIT.md` — historical evidence, findings, K.3.x checkpoints.
- `docs/ROADMAP.md` — initiative status and dependencies.
- `test/README.md` — suite structure and commands.
