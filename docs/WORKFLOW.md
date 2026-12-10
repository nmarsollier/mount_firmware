# WORKFLOW — Firmware development workflow (adopts canonical)

## Authoritative shared workflow

The canonical development methodology for the combined product is
[`mount_panel/docs/WORKFLOW.md`](https://github.com/nmarsollier/mount_panel/blob/main/docs/WORKFLOW.md).
This document **adopts** that methodology and records only what is specific to the
firmware repositories (MOUNT, EAF, FAN, AMB); it does not maintain a duplicate of the
shared governance rules.

## Applicability

The canonical workflow's participants, authority hierarchy, development cycle,
execution restrictions, KISS/YAGNI/DRY, source-investigation requirements,
independent patch review, ADR/finding management, test governance, safety
governance, status terminology, documentation governance, context continuity,
reading order and directory responsibilities all apply to the firmware unchanged.

## Firmware-specific development procedures

- **Language:** C (not C++), functional style. One `.c` file per use case per module.
- **Naming:** `snake_case` functions/variables, `UPPER_CASE` macros/defines; public
  functions are prefixed with the module name followed by `_`.
- **Headers:** `#pragma once`; each domain exposes exactly one public header
  (`domain.h`) and at most one internal shared header (`domain_internal.h`). No
  feature-specific headers, no empty internal headers, no cross-module private-header
  dependencies.
- **Logging:** `ESP_LOGI`/`ESP_LOGW`/`ESP_LOGE` with a static per-file tag.
- **Results between layers:** `MotorResultCode` and `MountResult`.

## Firmware-specific testing and validation

- **Incremental validation policy (firmware C only):** during implementation and
  review corrections the agent compiles only the affected components and runs only
  the directly relevant tests (H300 profile by default); the owner runs the complete
  regression suites at checkpoint acceptance and final integration. (The gateway Go
  is validated with the complete hardware-free suite during implementation — see
  `mount_firmware/docs/VALIDATION.md` and `mount_panel/docs/DEVELOPMENT.md`.)
- **HOME-preservation safety rule (CDC suite):** never redefine HOME automatically,
  never use `set_home` to correct drift or clear `position_uncertain`, and abort the
  suite on lost position certainty or a failed return-to-origin.

## Flashing policy

The operator connects one ESP32 and selects the firmware to flash. Flashing tools
flash the selected firmware directly onto the connected device without validating
device identity, protocol version or firmware version. Applies to MOUNT, EAF, FAN
and AMB.

## Local execution restrictions

Never commit or push without explicit owner authorization; never run builds, tests,
flashing or hardware operations on the assistant's own initiative; the owner
performs all execution and reviews patches independently.
