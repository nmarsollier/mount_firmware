# WORKFLOW — Collaborative development methodology (canonical)

This is the canonical shared development methodology for the combined product
(MOUNT, EAF, FAN, AMB firmware and the Go gateway `mount_panel`). It is
authoritative here in `mount_firmware`; `mount_panel/docs/WORKFLOW.md` adopts it and
records only repository-specific additions. It is written to be usable
independently of any particular AI conversation or assistant memory: the documents
it references preserve the decisions, so a fresh assistant can resume work.

## 1. Participants, responsibilities and authority

| Participant | Responsibilities |
|---|---|
| **Project owner — Néstor** | Final authority. Approves decisions and contracts, performs all execution (tests, builds, flashing, hardware), validation and closure, and performs all Git operations (commits, tags, pushes). Reviews the assistant's patches independently. |
| **ChatGPT** | Architecture and requirements analysis, independent source and patch review, validation-result analysis, and preparation of implementation instructions. |
| **Claude** | Repository investigation, authorized implementation, test maintenance, documentation and reporting. |

The **authority hierarchy** (from `CLAUDE.md`, normative):

1. Explicit decisions and authorizations of the owner (Néstor).
2. Approved functional and architectural contracts (`docs/PRODUCT_AND_ARCHITECTURE.md`).
3. Production implementation.
4. Tests.

A failed test does **not** authorise changing a functional or architectural
decision. Tests verify the product; they do not redefine it.

## 2. Language conventions

- **Engineering conversations** with the owner are in **Spanish**.
- **Implementation prompts and all documentation** (`.md`, code, comments) are in
  **English**.
- Comments explain the use case, intent, reason, constraint or non-obvious
  behaviour; they never repeat what the code expresses, never duplicate configurable
  numeric values (reference the field/macro/constant by name), and never include
  development history.

## 3. Standard development cycle

1. **Read the current state.** The source code on disk is the single source of
   truth for implemented behaviour. Read the file before modifying it.
2. **Read the mandatory documentation** (see §15 reading order).
3. **Analyse.** For an architectural or functional change, present a proposal to
   the owner (contract affected, current behaviour, problem, evidence, proposed
   change, alternatives, consequences) and wait for explicit authorization.
4. **Implement** only after authorization, preserving the existing contracts and
   code style.
5. **Independent patch review.** ChatGPT reviews the source and the patch
   independently; focused correction iterations follow until the review is clean.
6. **Owner-side execution.** Néstor runs the tests/builds/flashing and reports the
   results; the assistant never claims a pass it did not execute.
7. **Documentation consolidation.** On closing an increment, consolidate the
   relevant decisions into the definitive documentation.
8. **Owner-authorized closure.** The increment closes only with the owner's
   explicit approval; the next increment is not begun before closure.

## 4. Execution restrictions

- Never commit, push, tag, flash, move hardware, delete NVS, run tests/builds/
  scripts, or execute SQL without explicit owner authorization — **no Codex and no
  unauthorized delegation of any kind**.
- **Never bypass an execution restriction through another agent or tool.** A
  restriction that applies to the assistant applies regardless of the mechanism.
- **No SQL execution or database modification without authorization.**
- **No unsupported claims** of source inspection, command execution, or validation:
  only what was actually read or executed may be reported, and the owner's results
  are reported as owner-provided, not as independent execution.
- Never modify `docs/reference/TMC.md` or `docs/reference/MOTOR_*.md` (hardware
  datasheets).
- Do not advance to the next increment without owner approval of the current one.

## 5. KISS, YAGNI and DRY

Prefer the smallest mechanism that satisfies the contract. Do not introduce
speculative infrastructure, frameworks, redundant state machines, command queues,
transaction frameworks or parallel documentation. Reuse existing synchronization,
session and caching infrastructure before adding new primitives.

## 6. Source investigation and evidence requirements

- The code on disk is the single source of truth for what is implemented; the
  documentation is the reference for what is intended.
- When documentation and code disagree, **consult the owner** — never assume one
  is correct.
- **Before proposing a change to validated production behaviour, investigate the
  test harness and fixtures** to establish whether the change is warranted.
- Cite exact file and function references (`file.c:line`) in findings and proposals.
- Do not invent commit hashes, dates, approval evidence or validation results.

## 7. Independent patch review

ChatGPT performs an independent source and patch review distinct from the
implementing assistant; the owner additionally reviews independently. The
implementing assistant must keep the working tree and documentation consistent so
the patch is reviewable, and must report any observable behaviour change, any test
removed or modified, and any remaining failure.

## 8. ADR and finding management

- **Decisions** (D01–D37) are the approved architecture/engineering decisions,
  recorded in `docs/adr/` (index `docs/adr/README.md`). Each decision carries
  decision / implementation / validation as three independent status dimensions.
- **Findings** (E-series) are defects, risks and investigations, recorded in the
  historical audit `docs/audit/ASTRO01_AUDIT.md` (Part F and the K.3.x checkpoints).
- Preserve every D-series and E-series identifier; never merge, drop or renumber.
- A new finding continues the existing sequence.
- **Explicitly distinguish** confirmed defects, hypotheses, proposals and deferred
  requirements; never present a hypothesis as a confirmed defect.

## 9. Test governance

- Tests verify the product; they do not redefine it. Never change a product
  decision to make a test pass.
- Never delete a test that protects an approved contract; never relax a tolerance
  without mathematical/physical justification; never extend timeouts
  indiscriminately.
- Preserve the **HOME safety rules**: the CDC suite must not redefine HOME
  (`set_home`/`motors_set_current_as_home`), must abort on lost position certainty,
  and must never use `set_home` to correct drift or clear `position_uncertain`.
- Investigate the test harness and fixtures before changing validated production
  behaviour.

## 10. Safety and performance governance

- Do not modify physical parameters, velocities, accelerations, limits or safety
  policies to obtain a passing test.
- Do not introduce automatic recoveries that conceal errors, do not auto-restore
  motion after a LIMIT/FAULT/uncertain reference, and do not resurrect expired
  authorizations.
- Global STOP and safety operations retain precedence over composite operations.

## 11. Implementation scope and checkpoints

Work is organized in increments (ASTRO01.1 → ASTRO01.7.5.4 … ASTRO01.9, then
AST01/AST02/AST04/AST05). Each increment records its scope, files, executed tests,
results, limitations and next step as a K.3.x checkpoint in the audit. Do not begin
the next increment until the owner closes the current one.

## 12. Status terminology

- **Accepted** (a decision) ≠ **implemented** ≠ **validated**.
- **Host-validated** ≠ **physically/CDC validated**.
- **Implemented** (development checkpoint) ≠ **operationally activated**.
- **Owner-confirmed** ≠ **independently inspected execution log** ≠ **static
  review**.
- **Experimental** parameter values (e.g. the 250 ms/100 ms authorization, the
  `max_continuous_dps` ceiling) are accepted values, not demonstrated physical or
  timing guarantees.

## 13. Documentation governance

- Single authoritative source per concern; no independently maintained duplicate
  copies of shared contracts (except the rule-governed protocol mirror).
- Do not duplicate configurable values; reference the real field/macro.
- Consolidate temporary reports into the definitive documentation when an
  increment closes; delete them only when the owner requests it.

## 14. Context continuity

Decisions, findings, contracts and validation evidence live in the repository
(`docs/adr/`, `docs/audit/`, `docs/specifications/`, `ROADMAP.md`), not in assistant
memory. A fresh assistant reads the reading order (§15) to recover the full context
across independent conversations without relying on a prior session.

## 15. Required documentation reading order

1. `CLAUDE.md` (both repositories) — rules and critical execution restrictions.
2. `docs/WORKFLOW.md` — this methodology.
3. `docs/PRODUCT_AND_ARCHITECTURE.md` — product/domain/architecture (normative).
4. `docs/ROADMAP.md` — global roadmap and current checkpoint.
5. `docs/adr/README.md` + the applicable ADR records — current decisions.
6. `docs/specifications/PROTO01_SPECIFICATION.md` and
   `docs/specifications/PROTO01_COMMON.md` — protocol and gateway-usage semantics.
7. `docs/VALIDATION.md` — current validation evidence.
8. `docs/audit/ASTRO01_AUDIT.md` — historical findings and implementation records.
9. `docs/analysis/` — the active investigation, when applicable.
10. The actual source code — the single source of truth for implemented behaviour.

## 16. Canonical documentation ownership

`mount_firmware` hosts the central product documentation (architecture, roadmap,
workflow, cross-repository decisions, protocols and their gateway-usage
requirements, session lifecycle, shared investigations/audit, validation
requirements). `mount_panel` hosts gateway-specific implementation documentation.
When ownership is ambiguous, prefer the central documentation.

## 17. Documentation directory responsibilities

| Directory | Responsibility |
|---|---|
| `docs/` (root) | High-level product docs: architecture, roadmap, workflow, development, validation. |
| `docs/adr/` | Approved architecture/engineering decisions (D01–D37). |
| `docs/specifications/` | Normative specifications and contracts. |
| `docs/audit/` | Historical findings, investigations, implementation records, validation evidence. |
| `docs/analysis/` | Active, unresolved investigations. |
| `docs/reference/` | External/component technical reference. |
