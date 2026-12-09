#  Master product, domain and architecture specification

**Status:** living document, consolidation proposal for owner approval.
**Scope:** `mount_firmware`, `mount_panel` (Go gateway) and their integration contracts.
**Reference date:** 2 December 2026 (Mendoza, Argentina).

This document defines the product in the long term. It is not a REF02 PRD, a test
report or a patch history. It must survive refactors and stay up to date whenever
the owner approves functional or architectural changes.

## How to read and maintain this document

- **Contract:** an approved decision that must be preserved; its identifiers are stable.
- **Reference implementation:** a description of the known code; it may evolve without changing the contracts.
- **Planned:** a future objective, not a currently available capability.
- **Pending:** a question that needs evidence or an explicit decision. Do not turn it into a guarantee by inference.

## Index

1. [Vision and scope](#1-vision-and-scope)
2. [Product governance](#2-product-governance)
3. [Mount family](#3-mount-family)
4. [System architecture](#4-system-architecture)
5. [Astronomical domain and coordinates](#5-astronomical-domain-and-coordinates)
6. [References and safety](#6-references-and-safety)
7. [Functional behaviour](#7-functional-behaviour)
8. [Mathematical motion model](#8-mathematical-motion-model)
9. [Physical generator and real time](#9-physical-generator-and-real-time)
10. [Microstepping and drivers](#10-microstepping-and-drivers)
11. [Concurrency and lifecycle](#11-concurrency-and-lifecycle)
12. [Configuration and persistence](#12-configuration-and-persistence)
13. [Internal communication](#13-internal-communication)
14. [Mount Panel and Alpaca integration](#14-mount-panel-and-alpaca-integration)
15. [Diagnostics and validation](#15-diagnostics-and-validation)
16. [Astronomical evolution](#16-astronomical-evolution)
17. [Roadmap and status](#17-roadmap-and-status)
18. [Document maintenance](#18-document-maintenance)

---

# Part I — Product and principles

## 1. Vision and scope

MOUNT_FIRMWARE is a control system for equatorial mounts used in astrophotography, conceived to
operate different mechanical configurations through shared software. Its purpose is
to obtain smooth, precise and reproducible motion, to integrate existing
astronomical tools and to make it possible to understand what happened during a
session.

The primary user is the mount operator. N.I.N.A., PHD2 and the panel interface are
clients of the system, not authorities over the physical position. The project does
not assume commercialization nor intends to replicate other manufacturers' features
indiscriminately.

**PROD-001 — Priority objectives.** Mechanical safety, position coherence, tracking
continuity, smoothness, interoperability and maintainability. Performance is
optimised without degrading those properties.

**PROD-002 — Scope.** Two-axis control, astronomical pointing, tracking, guiding,
manual motion, mechanical reference, parking, configuration, limits and diagnostics.
Sync, multi-point alignment, polar compensation and moving objects are evolution
lines, not promises of current availability.

**PROD-003 — Layer authority.** The firmware is a complete **mechanical mount
controller** operating in angular coordinates (positioning, continuous tracking,
manual movement, guiding, parking, stopping, mechanical reference) — not merely a
stepper-motor controller. Go implements the **astronomical mount** (coordinates,
sidereal/lunar/solar rates, geometry, planning). Each layer owns its business rules
and validation authority: the firmware owns mechanical admission, safe transitions,
execution state, limits and safety; Go owns astronomy, public API semantics,
compound operations and serialization. Moving astronomy to Go must not expose
unnecessary internal mechanical transitions through the protocol.

Expanding toward accessories (focuser, temperature, ventilation, vibration) may
share integration infrastructure, but it does not force the mount firmware into a
general observatory controller. Accessory control keeps its own scope.

## 2. Product governance

### 2.1 Normative authority

**GOV-001 — Hierarchy.** The owner's explicit decisions prevail over the approved
contracts; the contracts prevail over the implementation and its tests. Code is
evidence of what is implemented, not authority over what should be implemented.

**GOV-002 — Contract changes.** Do not alter functional rules, geometry, units,
limits, accelerations, speeds, safety policies or protected architectural decisions
without explicit authorization. A request to fix tests, optimise or refactor is not
authorization to change the product. Do not edit this document retrospectively to
legitimize an unapproved change.

**GOV-003 — Test failures.** Before modifying code or tests, identify the contract,
reproduce the behaviour and classify the problem: implementation defect, test
defect, environment/hardware, or specification insufficiency. Fix the cause while
preserving the contract. If the evidence is insufficient, diagnose; if the contract
must change, present alternatives and request a decision. Other non-conflicting
defects may be resolved meanwhile.

**GOV-004 — Review.** Every delivery must state the affected contracts, the
observable changes, the tests removed or modified and why, the actual results and
the open items. Do not hide regressions by relaxing tolerances, arbitrarily raising
timeouts or removing contract tests. Do not commit, push or flash without the
corresponding authorization.

**GOV-005 — Cross-layer defect investigation.** When a defect or regression is
observed across the firmware/gateway boundary (mechanical vs astronomical
behaviour, protocol, session, admission), investigate both layers from source
evidence before attributing the cause. Classify each finding — confirmed defect,
coverage gap, or suspected/missing-evidence — and record the evidence and the
disposition. A green test on one layer does not by itself implicate the other; do
not "fix" one layer to mask a defect in the other.

**GOV-006 — Business-rule regression coverage.** Every business rule a layer owns
must have explicit, traceable regression coverage, mapped in the coverage matrix.
Tests verify the product; they do not redefine it to pass. An uncovered rule is
recorded as a gap, never as "equivalent coverage"; when a rule changes, its
coverage and the matrix are updated together, and contract tests are not removed to
hide regressions.

### 2.2 Engineering principles

KISS: minimize mechanisms and states. YAGNI: do not anticipate infrastructure
without need. DRY: share genuinely common responsibilities, do not abstract over
superficial similarity. Prefer experimental evidence over speculative compensation.
Complexity belongs where it belongs: astronomy in the domain, computation in
planning, real time in the generator, integration in the panel.

A diagnosed red test is preferable to a green suite that violates the product.
Protected example: lowering the tracking MRES to admit an incompatible guiding
change is a contract regression, even if it makes a test pass.

## 3. Mount family

**PROF-001 — Single firmware.** The mechanical, electrical and geometric
differences live in profiles selected at build time. Do not fork the generator nor
duplicate business logic per mount.

Reference implementation: `main/profiles/profile_*.c` of the inspected snapshot.

| Parameter | NRM-HA | BFT (BFM mount) | Monturita |
|---|---:|---:|---:|
| ID | `nrm-ha` | `bft` | `monturita` |
| Geometry | German | Equatorial fork | German |
| Total reduction | 300:1 | 500:1 | 4:1 |
| Motor step | 0.9° | 0.9° | 1.8° |
| Max GoTo | 6°/s | 4°/s | 10°/s |
| Max manual | 1°/s | 1°/s | 4°/s |
| Max continuous (experimental) | 2.5°/s | 2.5°/s | 2.5°/s |
| Acceleration / deceleration | 2°/s² | 2°/s² | 2°/s² |
| Reference RA offset | 90° | 0° | 90° |
| RA mechanical limits | [-180°,180°] | [-100°,100°] | [-180°,180°] |
| DEC mechanical limits | [-180°,180°] | [-135°,50°] | [-180°,180°] |
| RA default operational limits | [-100°,100°] | [-100°,100°] | [-100°,100°] |
| DEC default operational limits | [-150°,150°] | [-135°,50°] | [-150°,150°] |
| RA / DEC positive DIR (logic level) | high / low | low / low | high / low |
| IRUN / IHOLD (register, not amps) | 16 / 8 | 14 / 10 | 12 / 7 |

These values are reference implementation, not authorization to change them nor a
mechanical-safety certification. The BFT 0.9° motor step is owner-confirmed physical
hardware information (the BFT already uses 0.9° stepper motors on both axes; the prior
1.8° configuration is obsolete). The `max_continuous_dps` ceiling is an experimental,
profile-owned configurable value (2.5°/s for all three profiles), **not** a physically
validated maximum safe velocity — the final per-profile limit will be established from
physical bench evidence. Physical hardware is not inferred from code alone.

NRM-HA is the light mount; BFM is the mount dedicated to the BFT 250/1000 mm
Newtonian (reported 22 kg optical assembly). Monturita is a low-reduction
development platform; its results do not substitute validation under real load.

**PROF-002 — Capabilities.** The client discovers the properties and geometry of the
connected profile. Do not duplicate scale, limit or speed constants in Go or Python;
derive expectations from capabilities and independent oracles.

---

# Part II — Domain and behaviour

## 4. System architecture

```mermaid
flowchart TD
    A[N.I.N.A. / PHD2 / Alpaca clients] --> P[Mount Panel - Go]
    U[Web UI / operator] --> P
    P <-->|USB CDC| C[ESP32-S3 transport and protocol]
    C --> M[Mount and geometry domain]
    M --> O[Coordination and planning]
    O --> G[GPTimer mathematical generator]
    G --> T[TMC2209 RA / DEC]
    T --> E[Motors and transmission]
    F[Physical profile] --> M
    F --> O
```

**ARCH-001 — Authority.** The ESP32-S3 is the authority over the commanded position,
motion state, limits and errors. The panel translates Alpaca/REST/UI, manages the
connection and presents information. It does not rebuild the mechanical position on
its own nor substitute the firmware's validations.

**ARCH-002 — Responsibilities.** Transport frames messages; protocol validates and
dispatches; domain resolves coordinates and geometry; coordination admits operations
and manages the lifecycle; the planner computes trajectories; the generator emits
pulses; TMC configures the drivers. The ISR does not know GoTo, HOME, joystick or
astronomical coordinates.

The gateway is `mount_panel` (previously `nrm_ha_go`), at `~/Dev/mount_panel`
(module `github.com/nmarsollier/mount_panel`).

## 5. Astronomical domain and coordinates

**DOM-001 — Coordinate separation.** Distinguish celestial RA (hours), celestial DEC
(degrees), mechanical RA/DEC angles (degrees), canonical position (signed integer
per axis) and electrical phase. Celestial RA and local sidereal time may change over
time even if the axis remains still. Normalise angles per domain; do not normalise
mechanical counters as if they were celestial coordinates.

The astronomical conversion uses valid time, longitude, latitude, hemisphere,
geometry and profile references. The hour angle relates LST and RA; signs and
offsets depend on the mechanical convention. Do not assume that inverting the
hemisphere equals inverting a GPIO.

**DOM-002 — German geometry.** It must resolve valid mechanical solutions, report the
pier side according to its effective position and support meridian flip. An
impossible side request is rejected. Do not choose a side just to satisfy a test.
An interrupted flip preserves the accounted position; do not publish a non-executed
solution as reached.

**DOM-003 — Fork.** It requires no meridian flip. Select a valid mechanical solution
and avoid unnecessary travel when crossing the meridian. Pole and hemisphere
restrictions belong to the geometry, not to the common generator.

**DOM-004 — Validity.** If a coordinate cannot be computed with confidence due to
missing time or reference, indicate invalidity; do not return apparently-valid
zeros as a substitute.

## 6. References and safety

**REF-001 — HOME.** It is a mechanical reference, distinct from the celestial pole.
HOME returns to the zero canonical position on both axes without falsifying the
counters. It belongs to the Slew family: it requests the profile's slew ceiling
(`max_slew_dps`), uses the slew acceleration/deceleration, the GoTo chopper policy
(SpreadCycle for large moves, StealthChop otherwise) and the finite-curve planner,
and refines MRES until the quantum divides both displacements, reducing the speed
when needed to respect the pulse budget. Establishing a new reference (`set_home`
or equivalent) is an explicit operator act, not an automatic recovery mechanism.
Physical HOME-sensor search is not assumed if the hardware does not have it.

**REF-002 — PARK.** It is a parked operational state; do not confuse it with HOME or
with Sync. Keep the current parking contract, operation blocking and UNPARK. A PARK
order may preempt manual motion; confirm its exact final position against the
current operational specification, do not invent a parking coordinate.

**SAFE-001 — Limits.** The profile's mechanical limits bound the operational limits.
Every trajectory — including tracking, guiding and manual motion — must respect
them. Do not add arbitrary horizon restrictions. Do not widen limits to make tests
pass. Do not discard restrictive custom limits through a silent migration.

**SAFE-002 — Uncertainty.** The STEP-accounted position is not a measurement of the
real rotor. A normal STOP that accounts the emitted pulses correctly does not by
itself imply loss of reference. The reference is compromised only when the emitted
pulses may not have moved the axes — today, exclusively a motor-power loss (the TMC
drivers go mute without VM), which latches `position_uncertain` and blocks
operations that need a trustworthy reference. A normal interruption (STOP of a slew
or MoveAxis) accounts exactly the emitted STEP pulses, so it never sets
`position_uncertain`. Never invent motion nor re-zero to hide a fault. Do not
reintroduce the old RMT uncertainty rules.

**SAFE-003 — Failures.** Power loss, driver or generator failure are managed per the
safety state. Inhibit new pulses on an error that requires it; do not automatically
recover generator faults nor resume tracking for convenience. Distinguish the
rejection of an infeasible request from a hardware fault. A fault must be reported,
never masked.

## 7. Functional behaviour

### 7.1 GoTo and relative motion

**FUNC-001.** Validate destination, geometry and limits; select a reachable solution,
compute trajectories and verify the budget before publishing. A short GoTo may be
triangular; a long one, trapezoidal. Relative motion is expressed in axis units, not
celestial ones. Finish at rest and at a destination representable by the physical
quantum. Do not promise physical accuracy beyond resolution, slack and load.

If tracking existed before the motion, preserve the intent to resume it when the
operation ends normally and it is safe; a global STOP cancels that intent. A new
order during motion follows the current admission and preemption rules, not a
behaviour improvised by the client.

### 7.2 Tracking

**FUNC-002.** Support none, sidereal, lunar and solar. Tracking must be continuous,
without pauses caused by status queries, configuration writes or tasks unrelated to
the generator. An idempotent order does not restart the trajectory unnecessarily.
Axis speed is not confused with celestial RA variation. Future alignment correction
may require both axes.

### 7.3 PulseGuide

**FUNC-003.** A correction is a signed, temporal displacement, determined by
direction, configured speed in deg/s and duration. RA and DEC may be corrected
independently. During tracking the correction is superimposed on the base motion;
its completion does not cancel tracking. Without tracking an independent guide may
exist, subject to admission and limits. The DEC sign accounts for geometry and pier
side.

A zero speed disables the correction on that axis, not on the other. Changing
configuration must not introduce races nor invalidate a running session. Do not
confuse fractions of sidereal with deg/s: 0.5× sidereal is approximately
0.00209°/s, not 0.5°/s.

### 7.4 MoveAxis / joystick

**FUNC-004.** MoveAxis is a signed continuous speed, not a succession of GoTos. Keep
the last admitted setpoint per axis. An update replaces the setpoint; it does not
queue displacements. Zero releases that axis; it does not stop the other
unnecessarily. A both-axes update must be applicable coherently. A rejected request
is not memorized to run later. The speed is bounded by the profile-owned manual
ceiling `max_manual_dps` (2 deg/s) in both directions: any signed rate within
that range is accepted, and a setpoint outside it is rejected explicitly, never
silently clamped. No acceleration/deceleration ramp is applied.

CAPABILITIES exposes the predefined manual speeds (2x, 8x, 32x, 128x and 256x
sidereal) as `move_axis_speeds_dps`, and the functional limit separately as
`move_axis_max_dps` — the largest predefined speed is below the limit, so the
limit is never inferred from the table.

During a manual session the tracking intent is preserved and restored when the axes
are released. The exact composition of tracking and manual speed must respect the
current semantics and not introduce an inversion by adding or subtracting twice.
The manual session's MRES is selected once — sized for the profile-owned
dimensioning speed `continuous_mres_dps` (3 deg/s) — and, together with StealthChop,
stays fixed for the whole session.

### 7.5 STOP and finalization

**FUNC-005.** A global STOP cancels motion, corrections and pending resume, without
redefining the position. The generator safely completes the active pulse and the
counter keeps what was effectively emitted. Do not announce READY before the axes
have finished stopping. Repeating STOP while still causes no spurious effects.
Distinguish a global STOP from the normal release of MoveAxis or single-axis
control. STOP does not unpark (only `unpark` exits PARKED) and does not redefine
HOME.

### 7.6 States and admission

The operational state includes READY, SLEWING, TRACKING, PARKED and ERROR; separate
indicators may exist for guiding, manual motion, reference, power and validity. Do
not introduce states to replace a simple validation. The detailed admission
contract must live in the protocol specification and its tests. Parked blocks
motion until the authorized operation; an invalid request must not leave partially
published activity.

---

# Part III — Control architecture

## 8. Mathematical motion model

**MOT-001 — Canonical unit.** Use `AXIS_CANONICAL_MICROSTEPS` (256) integer units
per motor full step, independent of MRES. The signed canonical position per axis is
the representation of what was executed. The single degrees ↔ canonical-steps scale
(`axis_deg_per_step()` in `main/motion/axis_units.h`) is the only conversion:
round-to-nearest, rejecting non-finite input and overflow. Do not reinterpret
positions persisted from old scales without an explicit migration.

Let `R` be the total reduction (motor turns / axis turn), `θ` the full-step angle in
degrees, `p` the canonical position and `m` the MRES:

- Canonical units per axis degree: `256 × R / θ`.
- Axis angular position: `p × θ / (256 × R)`.
- Quantum per physical STEP: `q = 256 / m`.
- Commanded angular resolution: `θ / (R × m)` degrees per pulse.

**MOT-002 — Temporal model.** A trajectory represents position and its evolution
over time. The generator evaluates a common mathematical model, without per-motion
segment queues. The planner determines coefficients, durations, peaks and
destinations outside the ISR.

REF02 implementation: Q28.36 for fractional evolution, finite differences
`P += D1; D1 += D2` and multi-tick advance where applicable. Preserve fractional
accumulation to avoid systematic loss at low speeds. Validate ranges and overflow of
intermediate operations; a fixed-point format does not by itself guarantee that all
values are representable.

**MOT-003 — Finite trajectories.** Acceleration and deceleration allow computing the
effective peak of a triangular trajectory; if the speed limit is reached, add
cruise. For distance `D`, acceleration `a` and deceleration `b`, the ideal rest-to-rest
peak is `sqrt(2 × D × a × b / (a+b))`, capped by the requested speed. The discretized
final plan must be re-verified; the continuous formula alone is not a guarantee.

Coordination does not duplicate equations that belong to the planner. The planning
of both axes must be complete before publishing motion; do not execute half of a
valid request if the other half is infeasible.

## 9. Physical generator and real time

**GEN-001 — Separation.** The generator executes the trajectories and keeps the
position accounted by actually-emitted pulses. It does not interpret astronomy,
HOME, GoTo or tracking. Do not add a special generator per mode.

**GEN-002 — Timing.** Reference implementation: a shared GPTimer at 80 kHz,
alternating cleanup and emission; one emission opportunity every 25 µs. Normal
design pulse budget `GEN_NORMAL_PULSE_HZ` = 20 000 STEP/s per axis, even though up to
40 000 opportunities/s exist. Do not use the theoretical maximum as the normal
budget. Respect STEP duration and DIR setup/hold. Do not change MRES with an active
pulse nor during motion.

**GEN-003 — Delays and debt.** Recoverable delays are handled with the temporal model
and bounded debt, without inventing pulses or violating temporal constraints. If the
safe recovery capacity is exceeded, declare a fault. REF02 reference values:
`GEN_MAX_RECOVERY_TICKS=200` (5 ms at a 25 µs emission tick),
`GEN_MAX_PENDING_STEPS=8000` canonical units (~31.25 full steps). Do not widen these
thresholds to hide latency or faults; verify their unit and meaning in code.

**GEN-004 — Cache-safe.** Motion must not stop due to cache unavailability during
flash/NVS operations. The ISR and all its critical dependencies must reside in
appropriate memory; data read from the ISR cannot depend on inaccessible flash.
Verify the GPTimer and GPIO configuration, the link map and transitive calls. Do not
introduce logging, UART, dynamic allocation or blocking operations in the ISR.

The architecture replaces the previous RMT/executor mechanisms and avoids the
proliferation of queues and per-motion loops. Old reports describing RMT are not the
current specification.

## 10. Microstepping and drivers

### 10.1 Protected policy

**MRES-001 — Maximum compatible resolution.** Choose the largest allowed physical
MRES from `{128,64,32,16,8,4,2}` (i.e. within `MOTORS_MIN_MICROSTEPS` .. 
`MOTORS_MAX_MICROSTEPS`, 2..128) that respects the 20 000 pulses/s per-axis budget.
Use a common resolution for both axes, determined by the most demanding one.

`f_STEP = |v_axis| × R × MRES / θ`.

**MRES-002 — Session stability.** Select before publishing motion and keep MRES fixed
during the active session. Do not vary the resolution during acceleration, guiding
or manual updates. Change it only with the generator stopped and STEP inactive.
Verify the effective configuration of both drivers; avoid redundant UART writes when
the required resolution is already verified. A partial failure does not authorize
publishing motion with an uncertain configuration.

| Operation | Speed that determines MRES |
|---|---|
| GoTo / relative | Larger effective peak of both trajectories |
| Tracking | `max(abs(v_tracking)+guide_ra, guide_dec)` |
| Independent guiding | Maximum of the configured guide speeds |
| MoveAxis | Speed bound of the whole manual session (not just the initial setpoint) |
| HOME | Effective speed and exact representability |
| External tracking (future) | Explicit session bound, to be defined |

**MRES-003 — Tracking and guiding.** Use the effectively configured speeds, not the
maximum allowed guiding ceiling. With the usual 0.5× sidereal configuration, the
reference profiles allow MRES 128. A compatible change during the session may be
accepted without interruption; an incompatible one must be rejected without
changing MRES, stopping tracking, silently saturating or partially changing the
configuration. Read both speeds as a coherent snapshot and validate/apply under the
control lock. Also cover an active independent guide. Do not permanently reserve
1°/s of guiding to avoid rejections.

**MRES-004 — Final plan.** For a finite slew use the effective peak of the
triangular/trapezoidal profile. After quantizing the destination, verify the final
plan of both axes against the budget without arbitrary tolerance. If it does not
fit, replan with a compatible resolution or reject if infeasible.

**MRES-005 — Exact HOME.** Prioritise exact reachability of the origin. Refine the
resolution until the quantum divides both axes' displacements; reduce speed if
needed. Do not emit artificial residual motion nor adjust counters to hide error. A
mathematical impossibility is a rejection, not a hardware fault. The canonical
origin must remain intact.

**MRES-006 — No MSCNT compensation.** Keep accounting exclusively by emitted STEPs.
The experimental investigation with MRES transitions and B2 (net-zero canonical
displacement) showed no observable mechanical displacement nor vibration per the
operator; it reported 10 000 cycles with no visible drift. There are not enough
electrical logs here to assert a zero MSCNT delta. The observation does not certify
exactly-zero physical error. Approved decision: add no compensations, no extra UART
reads, no phase models and no speculative preparatory pulses. The experimental
probe must remain removed from the product.

### 10.2 Hardware and chopper

**DRV-001.** One TMC2209 per axis, STEP/DIR at 3.3 V logic and UART configuration per
profile. 12 V power in the reference design, with a separate/regulated board supply
and common ground. Confirm the physical wiring before modifying it. The normal UART
availability probe is not MSCNT instrumentation and must be kept.

**DRV-002.** MRES and chopper (StealthChop/SpreadCycle) are independent decisions. Do
not infer one automatically from the other. Keep the profile's current and polarity
configuration; do not modify IRUN/IHOLD, accelerations or wiring to accommodate a
test. Physical adjustment requires evidence and authorization.

---

# Part IV — Platform and integration

## 11. Concurrency and lifecycle

**CON-001 — Single responsibility.** Use the existing tasks and locks when they solve
the problem. Do not introduce new queues, tasks or state machines without
demonstrated need. Coordination manages admission, publication, finalization and
restoration; the planner computes; the ISR executes.

**CON-002 — Consistency.** Validations and applications that depend on active state
must be atomic with respect to other orders. Do not validate under one state and
publish later under another without protection. Reads of parameter pairs must be
coherent. Keep critical sections short; do not hold spinlocks across UART, NVS,
logging or waits.

**CON-003 — Finalization and failures.** Stop safely before reconfiguring hardware or
publishing READY. Capture the first fault coherently and report it outside the
critical context. Do not repeat the log indefinitely nor hide the cause under a
generic error when a diagnostic is available. A planning failure must not leave
axes active nor restore tracking after a concurrent STOP.

## 12. Configuration and persistence

**CFG-001 — Validation.** Site (latitude, longitude, elevation), time, guiding and
limits are domain parameters. Validate types, ranges, finite values and units.
Partial configurations preserve unsupplied fields, including under concurrency. A
rejection due to validation or incompatibility must not modify other fields nor
increment the configuration revision. This is full pre-apply validation and
side-effect-free rejection; it is **not** a full transactional guarantee — the
behaviour on a failure while applying UTC or persistence remains open (see the
pending items).

**CFG-002 — Persistence.** Do not repeatedly write NVS for motion orders, polling or
transient changes. Keep configuration identity and revision. Operational limits are
persisted under a **per-profile NVS namespace** (`lim_<profile_id>`: `lim_nrm-ha`,
`lim_bft`, `lim_monturita`) so a profile cannot recover limits persisted by a
different profile flashed on the same board. Legacy limits from the pre-isolation
`"mount"` namespace are not applied automatically: their provenance is unknown, so
an upgraded mount must have its custom operational limits reviewed and re-established
before use. Never widen operational limits silently.

Concrete pending items: migration of positions/origins from older canonical scales;
full atomicity if applying UTC fails after other fields were validated/applied. Do
not present these as resolved.

## 13. Internal communication

### 13.1 Current contract

**PROTO-001 — Responsibility.** USB CDC-ACM connects the firmware to a single
integration client. Do not move every Alpaca endpoint into the internal protocol.
Preserve request/response correlation, boot identification, configuration revision,
message limits, recovery from invalid messages and error codes. A transport
response is not confirmation that the physical motion finished.

Reference implementation: the PROTO01 restricted CSV line protocol (normative in
`specifications/PROTO01_COMMON.md` and `specifications/PROTO01_SPECIFICATION.md`) — one message per LF-terminated
line `<cmd>,<id>[,<field>...]\n`, numeric commands/states/errors, and a mandatory
handshake on every connect. The earlier `[u32 little-endian length][JSON UTF-8]`
framing is superseded. Families capabilities, state, config, control, action and
query. The model is a PC-initiated query/response with one outstanding request; do
not add push without approved need. The accessory protocol (EAF/FAN/AMB) shares the
same common CSV rules, migrated as a separate accessory stage.

### 13.2 PROTO01 — Implemented restricted CSV format

**PROTO-002 — Simplification.** A coordinated firmware/panel/tests migration toward
restricted, positional CSV, one line per message, with commands, states, booleans
and numeric errors. Explicit and stable IDs, independent of internal enums. Do not
reuse retired IDs. Locale-independent decimal point. Comma delimiter; forbid
leading/trailing comma, disallow empty fields, NUL, extra arguments and non-finite
values. Establish a strict representation of numbers and ranges; preserve empty
fields during parsing so they can be rejected.

An in-place parser with `strchr` and standard C conversions (`strtol`, `strtoul`,
`strtof` or other appropriate ones), end and overflow checking, bounded buffers, and
direct `snprintf` responses with truncation checking. Goal: zero own dynamic
allocations in the protocol layer. Do not implement a universal CSV parser. Free
text only when necessary: percent-encoding for comma, `%`, CR/LF and other
forbidden bytes per grammar; validate escapes and decode only fields defined as
text. Define UTF-8 handling, over-long messages, USB fragmentation and recovery to
the next line. Do not mix formats unnecessarily.

**PROTO-003 — Handshake.** Mandatory on every connect/reconnect, before operational
orders. An unambiguous identifier and a version independent of the firmware/panel,
with a stable handshake format. An integer version that increments for incompatible
schema, unit or semantic changes. If incompatible, block operations, report which
component to update and do not announce connected to Alpaca. Distinguish
silence/timeout from incompatibility; detect legacy JSON when possible without
sending ambiguous orders. Do not negotiate fictitious compatibility nor keep two
protocols indefinitely.

The definitive handshake shape, mount field values (`proto=2`, `device_type=0`,
`device_id` = profile id, `firmware_version`, `boot_id`) and compatibility rules are
defined in `specifications/PROTO01_SPECIFICATION.md` §4.

## 14. Mount Panel and Alpaca integration

**PANEL-001 — Integration.** The Go gateway translates the internal protocol to ASCOM
Alpaca for N.I.N.A. and PHD2 and to the web UI/API. Keep JSON where external
interfaces require it. Do not duplicate authority over motion. Discover
capabilities, keep coherent snapshots, handle reconnect/restart through boot
identity and updated state, translate errors without hiding them.

**PANEL-002 — Semantics.** Correctly expose tracking, slewing, parked state,
reference, pier side, MoveAxis and PulseGuide according to capabilities. An accepted
command does not mean it has finished. Do not report Sync as available before it is
implemented. Do not simulate an absent capability to satisfy a client.

**PANEL-003 — Reconnect policy (E226, unresolved).** The gateway does **not**
reconnect automatically: on a serial-link drop the link is torn down and the operator
re-connects from the UI. This remains an explicit, unresolved product decision — the
documentation must not describe automatic reconnection as implemented. Decide later
whether automatic reconnection is a wanted feature.

MA07 covers adaptation to the unified firmware and PROTO01, joystick, Alpaca,
connection management and diagnostics. Telemetry and storage mechanisms (SQLite
history, logs, event correlation) must help reconstruct sessions, not interfere with
real-time control. The concrete panel persistence/history scope is verified against
its repository before modifying it.

---

# Part V — Quality and evolution

## 15. Diagnostics and validation

**QA-001 — Contract tests.** Identify the tests that protect guarantees with the IDs
of this document. No other framework is needed. Separate implementation tests from
contract tests. Use independent mathematical oracles and profile capabilities; do
not duplicate constants nor recompute expectations by copying the code under test.

| Level | Objective | Limitation |
|---|---|---|
| Mathematical unit | Curves, quantization, units, limits, effective peak | Does not test hardware |
| Host | Production C with stubs, states, faults and simulated concurrency | Does not certify the real ISR or motors |
| CDC | Real firmware, protocol, sessions and consistency | Does not measure physical position by itself |
| Bench | Motors, transitions, STOP, return to HOME | Different load from the installed mount |
| Real mount | Motion under load, limits, tracking, PHD2 | Depends on mechanical conditions and seeing |

**QA-002 — Criteria.** Compile the three profiles, run the applicable host and CDC
tests, record failures/omissions/intermittency. For HOME use a timeout derived from
distance, ramp and speed with a justified margin, do not raise the speed to
accommodate a timeout. For position use the real quantum and justified tolerances.
Do not run tests that modify limits or repeatedly write flash without explicit
opt-in. Do not confuse a host result with physical validation.

**QA-003 — Observability.** Preserve information that distinguishes astronomical,
mechanical, electrical, protocol and planning problems. PHD2 RMS is an aggregate
indicator, not an isolated firmware test. Compare periodic error, stability,
calibration, response to corrections and physical return to reference under known
conditions. Do not attribute every periodic error to software without evidence.

**QA-004 — Validation status.** The functional CDC validation of the mathematical
generator and the dynamic microstepping is completed: the owner reports that the
full CDC suites of NRM-HA, BFT and Monturita pass after the per-profile limits
isolation (E113). Still pending: the persistence isolation round-trip across
profiles and the mechanical validation under real load. The MSCNT investigation
is closed by owner decision, not by proof of exactly-zero mechanical error.

**QA-005 — PROTO01 (CSV) validation status.** The restricted CSV migration is
implemented and validated. Owner-confirmed: the complete firmware CDC regression
suite passed on NRM-HA, BFT and Monturita, and a second complete CDC pass on all
three profiles passed without failures; Alpaca integration passed on NRM-HA and BFT
after the latest test corrections. Pending: Monturita Alpaca integration and the
remaining manual integration checks. The mechanical HOME reference prerequisite —
establish HOME with SetHome, never redefine it automatically — and the
`position_uncertain` latching (SAFE-002) remain explicit operator responsibilities
(REF-001).

## 16. Astronomical evolution

The following capabilities are future objectives. Each requires detailed contracts
before implementing.

**AST-000 — Calculation migration principle.** Equatorial/astronomical calculations
migrate from `mount_firmware` to `mount_panel` gradually, one calculation at a time,
with a single source of truth per calculation. Regression coverage follows the
component that owns the functionality: when a calculation moves to the Go gateway,
its tests move with it; mechanical execution, safety and deterministic-motion tests
remain in firmware. End-to-end Alpaca integration coverage is preserved throughout.

**AST01 — Sync.** Correct the correspondence between astronomical and mechanical
coordinates without modifying counters or HOME. Validate time, geometry and
reference; define the adjustment scope and persistence.

**AST02 — Multi-point alignment model.** Model systematic orientation, cone and
pointing errors with reference observations. Consider both pier sides when
applicable. Do not confuse astronomical calibration with mechanical reference
establishment. The definitive point count and algorithm remain open; the previous
3+3 calibration proposal is not an already-implemented obligation.

**AST03 — Polar compensation.** Use a geometric model to correct RA/DEC speeds during
tracking. Do not promise perfect physical alignment by software nor eliminate field
rotation. Preserve coexistence with guiding and limits; demonstrate real benefit
under comparable conditions.

**MA08 — External tracking.** External Tracking is an explicit continuous-tracking
mode that shares the internal continuous-motion implementation with MoveAxis — no
separate motion subsystem. It differs from MoveAxis only in the session policies
and the mathematical construction of the curves:

- maximum speed equal to the profile's slew maximum (`max_slew_dps`);
- acceleration and deceleration per the profile;
- SpreadCycle chopper, initially approved for experimental validation;
- MRES selected before the session starts and sized for the maximum slew;
- chopper and MRES fixed for the whole session, even when an axis momentarily
  passes through zero speed;
- mathematical continuity of position and velocity;
- controlled deceleration on normal completion, on loss of setpoints (when safety
  allows), and anticipatory braking at the operational limits;
- explicit rejection of incompatible setpoints;
- no automatic meridian flip during the session;
- the global STOP contract is preserved.

The curves must represent the required trajectory, without arbitrary smoothing
that distorts the tracking, and the mathematical generator stays agnostic of the
astronomical meaning of the motion. Do not assume manual MoveAxis alone satisfies
orbital tracking requirements. These are documented decisions for MA08, not
implemented during MA05.

**AST04 — Comets.** Track objects with variable apparent speeds using ephemerides and
the current coordinate model. Define source, time, precision and update. Do not
treat the celestial trajectory as mechanical commands without conversion.

**AST05 — Satellites and ISS.** Continuous tracking with variable speeds and
accelerations, limits and trajectory anticipation. Evaluate each profile's physical
scope, geometry, meridian crossings, temporal precision and communication losses.
Avoid unnecessary flips when mechanically safe, without cancelling limits. Do not
promise tracking any pass if it exceeds the mount's capacity. Practise with
controlled objects and conditions before demanding ISS tracking.

## 17. Roadmap and status

The order is a working proposal agreed in conversations; the detailed roadmap keeps
dependencies, tasks and acceptance criteria. Do not confuse an implemented stage
with a validated one.

| Stage | Objective | Reference status |
|---|---|---|
| Unification / MA01–MA04 | Common firmware and continuous MoveAxis | Implemented, subject to full validation |
| REF02 | Mathematical generator, cache-safe, dynamic microstepping | Implemented; CDC functional validation completed, mechanical validation pending |
| MA05 | MoveAxis speed normalization, HOME unified with Slew | Implemented; CDC functional validation completed, mechanical validation pending |
| PROTO01 | Restricted CSV and handshake | Implemented; CDC validated on 3 profiles, Alpaca on NRM-HA/BFT, Monturita Alpaca pending |
| PERF01 | Shared state cache (all device types) | Planned; after PROTO01 closure, before MA06 |
| MA06 | Telemetry of requested/executed signed speeds | Planned; check current fields |
| MA07 | Mount Panel and Alpaca | Planned |
| MA08 | External tracking | Planned |
| AST01 | Sync | Planned |
| AST02 | Multi-point alignment | Planned |
| AST03 | Polar compensation | Planned |
| AST04 | Comets | Planned |
| AST05 | Satellites and ISS | Planned |

Finish REF02 first without new speculative refactors. Then MA05/MA06, the coordinated
PROTO01/MA07 migration (reviewable commits) and the astronomical capabilities. The
roadmap may change by owner decision without altering the current contracts by
itself.

## 18. Document maintenance

**DOC-001 — Master document.** This file is permanent and normative once approved.
Keep chapters by domain; do not turn it into a development diary. `CLAUDE.md` must
link to it and require reading the relevant contracts before modifying code. Do not
substitute the document with agent-memory summaries.

**DOC-002 — Complementary documentation.** README for installation and use; technical
documentation for implemented details and wiring contracts; the roadmap for future
work; temporary reports inside `docs/` for evidence of open stages. Do not duplicate
contracts in several normative sources; do not keep a second source of truth
alongside this document.

**DOC-003 — Closure.** Update existing reports during a stage; when closing it,
preserve relevant results, limitations and decisions in permanent documentation,
remove experimental code and delete redundant reports. Do not delete results before
consolidating them. Do not delete the roadmap or contract tests when closing a
stage.

**DOC-004 — Future changes.** Every contract-change proposal states the ID, problem,
evidence, alternatives, consequences and the owner's authorization. Record the
approved change in this document and update the corresponding tests/technical
documentation. If there is no authorization, keep the previous contract and report
the conflict.

### Required initial review

Before considering this version approved, contrast it with the current HEAD and the
panel repository: exact PARK details, admission/preemption, astronomical
conventions, units and protocol schema, legacy persistence, installed hardware and
recent CDC results. Keep the uncertainties as pending. The inspected snapshot
contains historical README/CLAUDE and RMT/ISS42/fixed-microstepping descriptions; do
not turn them into current contracts. The later validation fixes must not prevail
over approved decisions without review.

**Final rule:** the product is defined by its contracts and the authorized decisions
of its owner; the tests exist to check them, not to replace them.
