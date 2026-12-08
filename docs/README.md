# Documentation — navigation and directory responsibilities

This is the central product documentation for the mount (the `mount_firmware`
firmware and the `mount_panel` Go gateway). Directories are organized by permanent
responsibility, not by historical initiative or incidental location.

## Directory responsibilities

| Directory | Responsibility |
|---|---|
| `docs/` (root) | High-level product documentation: architecture, roadmap, workflow, and validation summaries. |
| `docs/adr/` | Approved architecture and engineering decisions (D01–D37). Index: `docs/adr/README.md`. |
| `docs/specifications/` | Authoritative product-owned normative specifications and contracts. |
| `docs/audit/` | Historical findings, investigations, implementation records and validation evidence. |
| `docs/analysis/` | Active, unresolved investigations. |
| `docs/reference/` | Technical reference material and external/component documentation. |

## Authoritative entry points

- **Product and architecture** — [`PRODUCT_AND_ARCHITECTURE.md`](PRODUCT_AND_ARCHITECTURE.md).
- **Global roadmap** — [`ROADMAP.md`](ROADMAP.md).
- **Decisions** — [`adr/README.md`](adr/README.md) (D01–D37).
- **Protocol** — [`specifications/PROTO01_SPECIFICATION.md`](specifications/PROTO01_SPECIFICATION.md)
  and [`specifications/PROTO01_COMMON.md`](specifications/PROTO01_COMMON.md).
- **PERF01 cache contract** — [`specifications/PERF01.md`](specifications/PERF01.md).
- **Historical audit** — [`audit/ASTRO01_AUDIT.md`](audit/ASTRO01_AUDIT.md).
- **Hardware reference** — [`reference/TMC.md`](reference/TMC.md),
  [`reference/MOTOR_17HM19-1684S.md`](reference/MOTOR_17HM19-1684S.md).
- **Development rules** — [`../CLAUDE.md`](../CLAUDE.md).
- **Workflow** — [`WORKFLOW.md`](WORKFLOW.md) (canonical shared methodology).
- **Development** — [`DEVELOPMENT.md`](DEVELOPMENT.md).
- **Validation** — [`VALIDATION.md`](VALIDATION.md).

The gateway repository (`mount_panel`) holds gateway-specific implementation
documentation; shared requirements, decisions and contracts are authoritative here.
