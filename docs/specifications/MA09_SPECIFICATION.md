# MA09 — Fixed Motion Configurations

> **DEPRECATED — historical record only.** This specification is deprecated and retained unchanged as
> a historical record. It is superseded by
> [`FINE_HIGH_DESIGN_SPECIFICATION.md`](FINE_HIGH_DESIGN_SPECIFICATION.md) (the MA10 Fine/High motion
> architecture), which is the normative reference for the new motion architecture. Do not use this
> document as the normative basis for new motion-architecture work. The remainder of this document is
> preserved unchanged.

**Status:** CP0 and CP0-R accepted by the owner (all seven decisions D-MA09-01 … D-MA09-07
approved). **CP1 (fixed profile configurations + validation), CP2 (initial Fine/Dynamic
configuration selection), CP3 (manual velocity saturation), CP4 (safe Fine-to-Dynamic promotion),
CP5 (fixed Slew + Fine final positioning), CP6 (definitive legacy removal and architectural
consolidation) and CP7 (comprehensive software regression and compatibility validation)
implemented**; pending independent review and owner validation. Experimental.
**Prerequisite:** ASTRO01 completion  
**Proposed sequence:** Before AST01  
**Protocol target:** Preserve MOUNT v5 (the accepted baseline; earlier MA09 drafts referenced v4)  
**Acceptance:** Subject to owner approval and physical validation (CP8).

## 1. Objective

Simplify the mechanical motion controller by replacing runtime MRES and driver-mode selection calculations with three fixed, profile-defined mechanical configurations.

The objectives are:

- Maximize resolution during normal astronomical tracking.
- Support high-speed continuous tracking.
- Preserve fast finite positioning.
- Support guiding and manual corrections during tracking.
- Reduce runtime calculations and unnecessary configuration decisions.
- Prevent repetitive MRES transitions during continuous motion.
- Allow independent experimental optimization of each mount profile.
- Preserve mechanical safety and executed-position accounting.

The gateway shall remain independent of the internal mechanical configuration selected by the firmware.

## 2. Mechanical configurations

The firmware shall support three fixed configurations.

| Property | Fine | Dynamic | Slew |
|---|---|---|---|
| MRES | Profile-defined | Profile-defined | Profile-defined |
| Maximum velocity | Profile-defined | Profile-defined | Profile-defined |
| Driver mode | StealthChop | StealthChop | SpreadCycle |
| Continuous motion | Yes | Yes | No |
| Finite positioning | Final correction | No | Yes |
| Continuous velocity updates | Yes | Yes | No |
| PulseGuide | Yes | Yes | No |
| MoveAxis | Yes | Yes | No |
| MoveAxis saturation | Yes | Yes | Not applicable |
| Acceleration/deceleration ramps | No for continuous motion | No | Yes |

These configurations are not additional mount states or astronomical tracking modes.

The existing mechanical controller, motion coordinator and STEP generator shall be reused.

## 3. Profile parameters

Each mount profile shall explicitly define six mechanical parameters.

```c
uint16_t fine_mres;
double fine_max_dps;

uint16_t dynamic_mres;
double dynamic_max_dps;

uint16_t slew_mres;
double slew_max_dps;
```

Driver mode shall be determined directly by the selected configuration:

- Fine: StealthChop.
- Dynamic: StealthChop.
- Slew: SpreadCycle.

No additional driver-mode selection parameters or speed-dependent chopper thresholds are required.

Existing motor, reduction, current, acceleration, deceleration, GPIO and mechanical limit parameters remain applicable.

### 3.1 Initial experimental values

| Mount | Fine MRES | Fine °/s | Dynamic MRES | Dynamic °/s | Slew MRES | Slew °/s |
|---|---:|---:|---:|---:|---:|---:|
| H300 | 128 | 0.26 | 16 | 2.5 | 8 | 6.0 |
| BFT | 128 | 0.26 | 8 | 2.5 | 8 | 4.0 |
| Monturita | 128 | 0.26 | 128 | 2.5 | 16 | 20.0 |

These values are experimental starting points.

They shall be independently adjustable without modifying motion algorithms.

No increase in the previously approved continuous-motion physical ceiling is authorized by this specification.

The Fine maximum of 0.26 °/s was approved by the owner (CP0-R) so that the current default gateway
guide correction of 0.25 °/s fits Fine combined with ordinary sidereal tracking, while preserving
Fine MRES 128 (see §10).

### 3.2 Initial pulse-budget verification

| Mount | Fine pulses/s | Dynamic pulses/s | Slew pulses/s |
|---|---:|---:|---:|
| H300 | 11,093 | 13,333 | 16,000 |
| BFT | 18,489 | 11,111 | 17,778 |
| Monturita | 74 | 711 | 711 |

All proposed configurations fit within the existing theoretical budget of 20,000 STEP pulses per second per axis.
BFT Fine (18,489 pulses/s) uses ≈ 92 % of that theoretical budget; physical suitability remains
subject to experimental validation and is not inferred from mathematical feasibility.

## 4. Architectural responsibilities

### 4.1 Gateway

The gateway shall continue to:

- Calculate astronomical positions and velocities.
- Request finite mechanical positioning.
- Request independent signed tracking velocities.
- Request manual angular velocities.
- Request timed guiding corrections.
- Manage renewable manual authorizations.

The gateway shall not:

- Select MRES.
- Select driver mode.
- Select Fine or Dynamic explicitly.
- Coordinate internal mechanical reconfiguration.
- Duplicate the firmware profile configuration.
- Stop tracking merely to change its internal mechanical configuration.

### 4.2 Firmware

The firmware shall:

- Select the appropriate fixed mechanical configuration.
- Validate requested velocities.
- Manage configuration transitions.
- Compose admitted velocity components.
- Saturate manual velocities.
- Execute finite positioning.
- Enforce pulse budgets and mechanical limits.
- Preserve canonical position accounting.
- Preserve authorization and termination semantics.

The firmware shall not distinguish between sidereal, lunar, solar, comet or satellite tracking.

Configuration selection depends exclusively on mechanical requirements.

## 5. Initial configuration selection

When starting a new maintained tracking session from REST:

- Select Fine if the requested tracking velocities and required guiding capacity fit within Fine.
- Otherwise select Dynamic if the requested velocities fit within Dynamic.
- Reject the request if it exceeds Dynamic capacity.

Both axes shall be considered before admitting the operation.

The selected configuration applies to the continuous session.

TRACKING(0,0) is a valid maintained tracking session and shall initially select Fine.

Standalone non-maintained MoveAxis from REST shall initially use Dynamic.

Finite positioning shall use Slew.

## 6. Continuous configuration lifecycle

Fine and Dynamic are internal configurations of the existing TRACKING state.

No additional public mount states shall be introduced.

The only permitted configuration promotion during an established continuous session is:

```text
Fine -> Dynamic
```

The following transition is prohibited during the same continuous session:

```text
Dynamic -> Fine
```

A new Fine configuration may be selected after the current continuous session has legitimately terminated and a new session is admitted.

A reduction in requested velocity, including a reduction to zero, shall not terminate a maintained session or cause a configuration downgrade.

This rule prevents repeated MRES reconfiguration when tracking velocities fluctuate around the Fine capacity boundary.

## 7. TRACKING command

### 7.1 Starting from REST

Select Fine or Dynamic according to the initial configuration selection rules.

### 7.2 Updating a Fine session

If the requested base velocities and applicable active components remain compatible with Fine:

- Preserve Fine.
- Apply the velocity update.
- Do not reconfigure MRES or driver mode.

If the requested base velocities require Dynamic:

- Validate the complete candidate against Dynamic capacity.
- Safely promote the existing session to Dynamic.
- Apply the new base velocities.
- Preserve applicable admitted components and lifecycle semantics.

If the candidate is invalid even under Dynamic:

- Reject it.
- Preserve the previously admitted operation.
- Do not interrupt or reconfigure the existing session.

### 7.3 Updating a Dynamic session

All valid TRACKING updates shall preserve Dynamic.

This applies even when both requested velocities become compatible with Fine or become zero.

### 7.4 Promotion authority

Only a valid TRACKING request requiring greater base-velocity capacity may trigger Fine-to-Dynamic promotion.

MoveAxis and PulseGuide shall never trigger configuration promotion.

A request must not promote the configuration solely to accommodate a manual correction that can be saturated.

When a TRACKING request requires Fine-to-Dynamic promotion while any timed guiding component is
active on either axis, the request is **rejected immediately and non-destructively** with
`OUT_OF_RANGE` (10): the previously admitted base velocities, the active PulseGuide corrections and
their deadlines, the manual components and their authorization deadlines, the existing continuous
session and the current MRES/driver configuration are all preserved. No blocking wait, no deferred
promotion, no automatic retry and no gateway change are authorized (D-MA09-03). A subsequent valid
TRACKING request may promote once no timed guiding component remains active.

## 8. Continuous velocity composition

For each axis:

```text
B = base tracking velocity
M = manual velocity component
P = timed guiding velocity
V = effective axis velocity
L = active configuration velocity limit
```

The currently approved reachable compositions remain:

```text
V = B
V = B + M
V = B + P
```

Existing mutual-exclusion and cancellation rules between MoveAxis and PulseGuide remain applicable.

The effective velocity must satisfy:

```text
-L <= V <= L
```

The controller shall continue validating all applicable component combinations.

## 9. MoveAxis

### 9.1 Configuration preservation

MoveAxis shall preserve the active continuous configuration.

A high-speed manual request during Fine tracking shall not promote the session to Dynamic.

### 9.2 Velocity saturation

A valid manual velocity request exceeding the available capacity of the active configuration shall be saturated rather than rejected solely for that reason.

The base tracking velocity shall remain unchanged.

```text
M_applied = clamp(M_requested, -L - B, L - B)

V = B + M_applied
```

The independent manual-component safety ceiling shall also be respected.

Saturation shall apply independently to each axis.

When the requested direction has no remaining velocity capacity, the applied manual velocity may be zero.

### 9.3 Authorization

Preserve the existing renewable MoveAxis authorization model:

- Original authorization identity.
- Independent axis authorization.
- Renewal deadlines.
- Expiration.
- Explicit cancellation.
- Session replacement invalidation.

Saturation shall not extend authorization lifetime.

A zero MoveAxis request shall retain its existing cancellation semantics.

The exact authorization behavior for a nonzero request saturated to zero must be explicitly defined before implementation.

### 9.4 Base velocity updates

When TRACKING modifies the base velocity while a manual component is active, the manual component shall remain within the capacity of the active or newly promoted configuration.

The base tracking velocity must never be silently reduced to accommodate manual movement.

The handling of previously saturated manual requests shall be resolved without introducing unnecessary historical state or automatic restoration mechanisms.

### 9.5 Invalid requests

Invalid numeric values, invalid operation states and unsafe mechanical conditions shall remain rejected.

The public Alpaca MoveAxis admission contract must be reconciled with mechanical saturation.

## 10. PulseGuide

PulseGuide shall preserve the active continuous configuration.

It shall never:

- Change MRES.
- Change driver mode.
- Promote Fine to Dynamic.
- Establish an independent continuous session.

Fine shall be dimensioned to support the normal astronomical guiding velocities (sidereal-fraction
rates) in combination with base tracking. The approved Fine maximum of 0.26 °/s admits the current
default gateway guide correction of 0.25 °/s combined with ordinary sidereal tracking; it does **not**
guarantee the complete configurable gateway guide-rate range (0–1 °/s) fits Fine (owner-accepted
trade-off, CP0-R).

A timed correction shall be admitted only when the complete requested correction fits within the active configuration.

PulseGuide velocity shall not be silently saturated because that would modify the requested angular correction.

An invalid correction shall preserve the previously admitted operation.

Existing duration, expiry, direction, cancellation and simultaneous-axis semantics remain applicable.

## 11. Safe Fine-to-Dynamic promotion

Promotion shall be an internal mechanical operation.

It shall not execute the public STOP command or terminate the logical maintained tracking session.

The required sequence is:

1. Validate the complete candidate operation.
2. Prevent further STEP emission safely.
3. Establish a valid mechanical reconfiguration boundary.
4. Verify STEP outputs are inactive.
5. Preserve executed canonical positions.
6. Apply Dynamic MRES.
7. Preserve StealthChop configuration.
8. Resume execution with the newly admitted velocities and applicable components.
9. Publish coherent operation state.

The implementation shall reuse existing safe mechanical reconfiguration primitives wherever possible.

No additional movement engine, scheduler or public state is required.

### 11.1 Lifecycle preservation

An internal promotion shall not:

- Establish a new communication session.
- Change the principal operation identity unnecessarily.
- Restart manual authorization deadlines.
- Restore expired authorizations.
- Restart timed corrections.
- Clear active safety conditions.
- Erase pending LIMIT or FAULT outcomes.
- Change the mechanical reference.

### 11.2 Temporal continuity

The interruption introduced by stopping STEP emission and reconfiguring MRES shall be measured.

The implementation must explicitly evaluate:

- Lost tracking displacement.
- Timed guiding displacement during the transition.
- Authorization expiration during the transition.
- Physical rotor displacement associated with MRES changes.

No unexecuted displacement may be reported as executed position.

If the complete requested behavior cannot be preserved safely, the transition policy must be reconsidered before implementation.

### 11.3 Failure handling

If mechanical reconfiguration fails after the previous motion has been interrupted, existing fault and reference-certainty rules shall apply.

The controller shall not report successful tracking continuation when mechanical execution could not be established.

No speculative rollback mechanism is required.

## 12. Slew configuration

Finite mechanical positioning shall use:

- Fixed profile-defined Slew MRES.
- Fixed profile-defined Slew maximum velocity.
- SpreadCycle.
- Existing acceleration and deceleration parameters.
- Existing trajectory mathematics.
- Existing destination and mechanical limit semantics.

Runtime MRES selection based on trajectory peak velocity shall be removed.

The primary positioning trajectory shall remain responsible for acceleration, cruise and deceleration.

The mathematical trajectory remains dependent on displacement and configured motion limits.

MRES selection does not.

## 13. Final positioning correction

The existing fine-positioning mechanism shall be retained.

When the primary Slew configuration cannot represent the definitive destination:

1. Complete the primary positioning phase.
2. Stop safely.
3. Establish the mechanical reconfiguration boundary.
4. Select Fine MRES and StealthChop.
5. Execute the remaining finite displacement.
6. Verify the executed destination.
7. Complete the operation or establish the requested continuous session.

Final correction is a finite positioning phase, not a maintained tracking session.

Fine MRES must preserve the destination representability and exact HOME guarantees established by REF02.

Reducing Fine MRES must not silently reduce existing final-positioning precision.

Short finite movements that could execute directly using Fine may be evaluated experimentally.

No additional configuration shall be introduced for short movements.

## 14. SLEW_AND_TRACK

SLEW_AND_TRACK shall retain its existing composite semantics.

The controller shall:

1. Execute finite positioning using Slew.
2. Execute final Fine correction when necessary.
3. Verify successful positioning.
4. Select the continuous configuration according to the supplied tracking velocities.
5. Establish maintained tracking.

The continuous phase begins as a new mechanical continuous session after positioning.

Consequently, Fine may be selected even if the preceding continuous session used Dynamic.

This is not a prohibited Dynamic-to-Fine transition during an active session.

STOP, LIMIT or FAULT shall prevent inappropriate tracking continuation.

Existing positioning_completed and termination semantics remain applicable.

## 15. Configuration transition matrix

| Operation | REST | Fine | Dynamic |
|---|---|---|---|
| TRACKING compatible with Fine | Fine | Fine | Dynamic |
| TRACKING requiring Dynamic | Dynamic | Dynamic | Dynamic |
| TRACKING exceeding Dynamic | Reject | Reject | Reject |
| Nonzero MoveAxis | Dynamic | Fine, saturate | Dynamic, saturate |
| MoveAxis cancellation | Existing semantics | Fine | Dynamic |
| Valid PulseGuide | Reject | Fine | Dynamic |
| SLEW_TO | Slew | Slew | Slew |
| SLEW_AND_TRACK | Slew + new tracking | Slew + new tracking | Slew + new tracking |
| TRACKING_STOP | REST | REST | REST |
| STOP | REST | REST | REST |

This table applies only when all existing state, safety, reference and mechanical admission conditions are satisfied.

It does not supersede PARKED, ERROR, SLEWING or other existing MOUNT v4 command-admission rules.

For non-maintained MoveAxis sessions, the existing automatic session termination behavior remains applicable.

## 16. Protocol compatibility

MA09 shall attempt to preserve the existing MOUNT v4 wire protocol.

The firmware already receives the information necessary to distinguish:

- Base tracking requests.
- Manual corrections.
- Timed guiding corrections.
- Finite positioning.
- Composite positioning and tracking.
- Authorization renewals.

No explicit Fine or Dynamic field is expected to be necessary.

The following command formats should remain unchanged:

- TRACKING.
- TRACKING_STOP.
- MOVE_AXIS.
- MOVE_AXIS_RENEW.
- PULSE_GUIDE.
- SLEW_TO.
- SLEW_AND_TRACK.
- STOP.

No MRES or driver-mode parameter shall be introduced into the gateway command interface.

### 16.1 CAPS

Review the meaning of the advertised maximum continuous velocity.

The existing field may continue representing the maximum Dynamic capability if that remains consistent with the public contract.

The Fine capability need not be exposed unless required to preserve correct gateway behavior.

### 16.2 STATE

Preserve existing STATE semantics.

Reported angular velocities must represent the actual admitted effective velocities, including manual saturation.

The internal mechanical configuration need not become a public state.

Diagnostic observability of the selected configuration, MRES and driver mode shall be available to the development test harness.

### 16.3 Compatibility review

Unchanged wire syntax does not automatically imply unchanged protocol semantics.

Review the existing admission and result-code contracts, particularly MoveAxis saturation.

If a protocol revision is genuinely necessary, it requires explicit owner approval.

Avoid compatibility layers and unnecessary protocol extensions.

## 17. Alpaca compatibility

The Alpaca gateway shall preserve its public contract.

Review:

- AxisRates.
- MoveAxis velocity admission.
- Slewing.
- Tracking.
- TrackingRate.
- PulseGuide.
- AbortSlew.
- GOTO tracking preservation.

Mechanical saturation must not silently contradict the documented Alpaca behavior.

The firmware shall remain the authority for mechanical execution capacity.

The gateway shall not duplicate Fine and Dynamic profile parameters to implement an independent mechanical configuration policy.

Any unavoidable public-interface limitation shall be documented and resolved before final adoption.

## 18. Mathematical simplification

Remove calculations used exclusively for:

- Runtime microstep-resolution selection.
- Continuous dimensioning velocity.
- Trajectory-peak-based MRES selection.
- Standalone guide MRES selection.
- Velocity-based chopper selection.

Retain calculations required for:

- Angular and canonical unit conversion.
- Trajectory generation.
- Acceleration and deceleration.
- STEP generation.
- Fractional accumulation.
- Velocity composition.
- Manual saturation.
- Pulse-budget verification.
- Mechanical limit enforcement.
- Fine-positioning displacement.
- Executed-position accounting.

The controller shall not search for an alternative MRES when a configured combination is invalid.

Profile configuration shall replace optimization mathematics, not execution or safety mathematics.

## 19. Profile validation

The step-by-step procedure for **dimensioning** a new mount profile — the formulas, worked examples
and a new-mount checklist — is the permanent reference
[`../reference/PROFILE_DIMENSIONING.md`](../reference/PROFILE_DIMENSIONING.md). This section states the
validation requirements that procedure must satisfy.

For each fixed configuration and each axis, verify:

- Supported MRES.
- Positive finite velocity limit.
- Pulse frequency within the established budget.
- Compatibility with canonical position units.
- Mechanical and electrical constraints.
- Valid acceleration and deceleration parameters.
- Fine tracking and guiding capacity.
- Final-positioning representability.
- Dynamic capacity not lower than Fine capacity.
- Compatibility with REF02.

Invalid combinations shall be detected by development validation and guarded against during firmware initialization.

No runtime automatic profile optimization shall be introduced.

## 20. Architectural constraints

- One mechanical controller.
- One STEP generator.
- One motion coordinator.
- Existing mount state machine.
- Three fixed mechanical configurations.
- No astronomical logic in C.
- No duplicated movement engines.
- No automatic Dynamic-to-Fine downgrade.
- No promotion caused by MoveAxis or PulseGuide.
- No additional scheduler.
- No hysteresis.
- No periodic MRES optimization.
- No MRES changes while STEP emission is active.
- No new protocol fields unless proven necessary.

Apply KISS, YAGNI and DRY.

## 21. Hardware-free regression coverage

Validate all three profiles.

### Configuration selection

- Fine tracking from REST.
- Dynamic tracking from REST.
- Zero-base maintained tracking.
- Dynamic standalone manual movement.
- Fine-to-Dynamic promotion.
- No Dynamic-to-Fine downgrade.
- Fine selection after legitimate session termination.
- Invalid TRACKING requests preserving current motion.

### Continuous motion

- Signed independent-axis velocity updates.
- Fine MoveAxis saturation.
- Dynamic MoveAxis saturation.
- Base tracking preservation.
- Manual cancellation and expiry.
- PulseGuide during Fine.
- PulseGuide during Dynamic.
- Simultaneous guiding.
- No configuration change caused by guiding.
- No configuration change caused by manual requests.
- TRACKING updates with active manual or timed components.

### Promotion safety

- STEP inactive during MRES reconfiguration.
- Canonical position preservation.
- Authorization deadline preservation.
- Timed correction deadline preservation.
- STOP, LIMIT and FAULT interaction.
- Failed mechanical reconfiguration.
- No stale component restoration.
- Coherent STATE publication.

### Finite positioning

- Fixed Slew MRES.
- Fixed SpreadCycle selection.
- Triangular and trapezoidal trajectories.
- Final Fine correction.
- Exact HOME.
- Positioning completion.
- SLEW_AND_TRACK with Fine continuation.
- SLEW_AND_TRACK with Dynamic continuation.
- Cancellation preventing tracking continuation.

Preserve applicable MOUNT v4 business-rule regression coverage under GOV-006.

## 22. Physical experimental validation

Compare the implementation against the committed ASTRO01 baseline.

Prioritize BFT and H300.

Measure:

- Tracking smoothness.
- PHD2 guiding RMS.
- Image quality at long focal lengths.
- PulseGuide effectiveness.
- Manual correction behavior.
- StealthChop stability.
- SpreadCycle slew performance.
- Maximum reliable velocities.
- Motor resonance.
- Thermal behavior.
- Mechanical repeatability.
- Physical displacement during MRES transitions.
- Tracking interruption during promotion.
- Repeated positioning and HOME accuracy.

The theoretical angular resolution shall not be treated as demonstrated physical accuracy.

## 23. Acceptance criteria

MA09 shall be adopted only if:

- Fine tracking provides satisfactory practical tracking performance.
- Fine resolution provides measurable benefits where expected.
- Dynamic tracking supports the required velocity range.
- Fine-to-Dynamic promotion is mechanically reliable.
- Manual saturation behaves predictably.
- Guiding remains accurate.
- Finite positioning remains reliable.
- Existing mechanical and reference guarantees are preserved.
- No required astronomical functionality is lost.
- The implementation is simpler and more predictable than the ASTRO01 baseline.

The existing committed architecture shall remain the comparison reference.

Final adoption requires explicit owner acceptance after physical validation.

## 24. Implementation restrictions

MA09 shall not be implemented during ASTRO01 cleanup.

Complete ASTRO01 and its equivalence regression first.

Before implementation:

1. Review the actual post-cleanup source.
2. Confirm the feasibility of safe internal promotion.
3. Resolve manual saturation and authorization edge cases.
4. Resolve PulseGuide continuity during promotion.
5. Review MOUNT v4 and Alpaca compatibility.
6. Approve the initial experimental profile parameters.
7. Prepare an incremental implementation and validation plan.

No production change is authorized by this specification alone.

## 25. Documentation

Register MA09 in ROADMAP.md as a planned experimental improvement.

This specification supersedes all earlier MA09 proposals based on:

- Gateway-selected Fine or Dynamic configurations.
- Runtime MRES optimization.
- Explicit dimensioning velocities.
- Bidirectional automatic continuous configuration transitions.

Maintain traceability to REF02, MRES-001/002/003, ASTRO01 and MOUNT v4.

Any superseded rule shall be identified explicitly during implementation approval.

