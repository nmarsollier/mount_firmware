# Documentation — navigation and directory responsibilities (firmware)

This repository (`mount_firmware`) holds the firmware documentation: development and validation
procedures, the firmware-owned normative specifications (PROTO01, MA09), the historical ASTRO01
audit and analysis records, and the mechanical/electronic technical references. The **shared
product documentation** — the global roadmap, the product/architecture contract, the ADRs and the
PERF01 contract — is authoritative in `mount_panel`.

## Directory responsibilities

| Directory | Responsibility |
|---|---|
| `docs/` (root) | Firmware development, validation and workflow procedures. |
| `docs/specifications/` | Firmware-owned normative specifications: the PROTO01 protocol (`PROTO01_SPECIFICATION.md` / `PROTO01_COMMON.md`) and MA09. |
| `docs/audit/` | Historical findings, investigations, implementation records and validation evidence. |
| `docs/analysis/` | Firmware-specific active, unresolved investigations. |
| `docs/reference/` | Technical reference material and external/component documentation (TMC, motors). |

## Authoritative entry points

- **Shared product documentation** (in `mount_panel`): global roadmap (`docs/ROADMAP.md`), product
  and architecture (`docs/PRODUCT_AND_ARCHITECTURE.md`), decisions (`docs/adr/README.md`, D01–D37),
  PERF01 cache contract (`docs/specifications/PERF01.md`), and the canonical workflow
  (`docs/WORKFLOW.md`).
- **Protocol** — [`specifications/PROTO01_SPECIFICATION.md`](specifications/PROTO01_SPECIFICATION.md)
  and [`specifications/PROTO01_COMMON.md`](specifications/PROTO01_COMMON.md) (firmware-owned).
- **MA09** — [`specifications/MA09_SPECIFICATION.md`](specifications/MA09_SPECIFICATION.md).
- **PCNT01** — [`specifications/PCNT01_SPECIFICATION.md`](specifications/PCNT01_SPECIFICATION.md)
  (step-pulse verification diagnostic).
- **Historical audit** — [`audit/ASTRO01_AUDIT.md`](audit/ASTRO01_AUDIT.md).
- **Hardware reference** — [`reference/TMC.md`](reference/TMC.md),
  [`reference/MOTOR_17HM19-1684S.md`](reference/MOTOR_17HM19-1684S.md).
- **Profile dimensioning** — [`reference/PROFILE_DIMENSIONING.md`](reference/PROFILE_DIMENSIONING.md)
  (how to choose the fixed Fine/Dynamic/Slew configuration values for a new mount profile).
- **Development rules** — [`../CLAUDE.md`](../CLAUDE.md).
- **Workflow** — [`WORKFLOW.md`](WORKFLOW.md) (adopts the canonical in `mount_panel`).
- **Development** — [`DEVELOPMENT.md`](DEVELOPMENT.md).
- **Validation** — [`VALIDATION.md`](VALIDATION.md).

The gateway repository (`mount_panel`) holds the shared product documentation and
gateway-specific implementation documentation.
