# Fine/High Motion Architecture — Normative Specification

**Status:** normative specification for the MA10 roadmap initiative (ADR D38). This document is the
authoritative reference for the new motion architecture and is self-contained — it does not require
MA09, which is deprecated and retained only as a historical record.
**Identifier:** MA10 (roadmap), D38 (ADR).
**Scope:** firmware, MOUNT protocol, `mount_panel` and the Alpaca adaptation.

## 1. Scope

This specification defines the Fine/High motion architecture: two mechanical configurations, two
motion types, configuration selection and transitions, velocity limiting, planned velocity
transitions for rapid motion, finite positioning, and the protocol/telemetry and Alpaca surfaces. It
states
the desired product behavior directly. It introduces no astronomical knowledge in the firmware and
does not guarantee the tracking of every orbital trajectory; capabilities are bounded by motor and
mount.

## 2. Mechanical configurations

The firmware provides **two selectable continuous motion configurations**:

| Property | Fine | High |
|---|---|---|
| MRES | fixed per profile | fixed per profile |
| Chopper | StealthChop | hardware-controlled hybrid StealthChop/SpreadCycle |
| Velocity limit | derived from physical parameters + STEP budget | derived from physical parameters + STEP budget |

The **principal finite positioning trajectory uses the High configuration** — acceleration, cruise and
deceleration — with the hardware hybrid chopper. A **residual correction then closes the remaining
displacement at the existing Fine configuration** (Fine MRES + StealthChop) when the High move cannot
reach the Fine-representable destination directly.

## 3. Motion types

- **Continuous motion** (`TRACKING`, `MOVE_AXIS`, `PULSE_GUIDE`): a signed velocity per axis, executed
  under one of the two configurations.
- **Finite motion** (`SLEW_TO`, the finite phase of `SLEW_AND_TRACK`): an absolute position, executed by
  a principal High trajectory followed, when necessary, by a residual Fine correction (see §10).

## 4. Physical profile parameters

```c
float full_step_deg;          /* motor full-step angle (deg)                    */
float gear_ratio;             /* motor turns / axis turn                        */
uint16_t fine_mres;           /* Fine resolution (external microsteps)          */
uint16_t high_mres;           /* High resolution (external microsteps)          */
float fine_max_rpm;           /* Fine maximum motor RPM (experimental ceiling)  */
float high_max_rpm;           /* High maximum motor RPM (experimental ceiling)  */
float hybrid_threshold_rpm;   /* nominal hybrid chopper return threshold        */
float max_transition_time_s;  /* full 0→max-velocity transition time            */
```

Independent mechanical restrictions are retained where applicable. A single symmetric acceleration is
shared by continuous and finite motion, derived centrally from the maximum effective MoveAxis velocity
and the transition time (`acceleration = effective_max_moveaxis_dps / max_transition_time_s`), unless
physical validation demonstrates otherwise.

These parameters live directly on `MountProfile` (no nested Fine/High sub-structure). Per-axis data
(STEP/DIR GPIO, UART, positive-direction polarity, and physical + default operational travel limits) is
consolidated in `HardwareProfile.axes` (`AxisHardwareProfile`); board-level electronics (LED, buzzer,
IRUN/IHOLD) are in `HardwareProfile`.

### 4.1 Experimental profile targets

| Parameter | BFT | H300 | Monturita |
|---|---:|---:|---:|
| full_step_deg | 0.9 | 0.9 | 0.9 |
| gear_ratio | 500 | 302.35 | 4 |
| fine_mres | 32 | 64 | 128 |
| high_mres | 4 | 4 | 128 |
| fine_max_rpm | 80 | 80 | 2/3 |
| high_max_rpm | 350 | 350 | 40/3 |
| hybrid_threshold_rpm | 100 | 100 | 100 |
| max_transition_time_s | 2.0 | 2.0 | 2.0 |

These are **experimental design targets, not physically validated capabilities**.

## 5. Centralized capability calculation

The firmware computes effective capabilities centrally from the physical parameters. The effective
velocity limit is the minimum imposed by:

1. configured motor RPM;
2. STEP generation capacity;
3. applicable independent mechanical restrictions.

With `s = full_step_deg`, `G = gear_ratio`, `m = MRES`, `R = RPM` and `F` the per-axis STEP budget:

```text
N = 360 / s                       full steps / motor rev
P = N * m                         pulses / motor rev
K = G * m / s                     pulses / axis degree
q_arcsec = 3600 / K               arcsec / pulse
R_step = 60 * F / P               maximum RPM by STEP budget
R_mech = G * V_mech / 6           if an independent angular ceiling exists
R_eff = min(R, R_step, R_mech)    effective motor RPM
V_eff = 6 * R_eff / G             effective axis velocity (deg/s)
f_eff = R_eff * P / 60            effective STEP frequency (Hz)
budget_used = f_eff / F
```

The symmetric acceleration magnitude is derived separately, from the maximum effective MoveAxis
velocity (the High configuration's `V_eff`) and the transition time:

```text
A_axis = V_eff(High) / max_transition_time_s      (deg/s^2)
```

The limiting factor (RPM / STEP / mechanical) is observable; ties resolve deterministically
(mechanical over STEP over RPM). Conservative rounding ensures a derived value never exceeds a
ceiling. The panel **consumes** these capabilities; it does not reproduce the calculation.

### 5.1 Derived results (experimental targets)

| Capability | BFT Fine | BFT High | H300 Fine | H300 High | Monturita Fine | Monturita High |
|---|---:|---:|---:|---:|---:|---:|
| Effective °/s | 0.96 | 4.2 | 0.930213 | 6.945593 | 1 | 20 |
| STEP/s | 17066.67 | 9333.33 | 20000 | 9333.33 | 568.89 | 11377.78 |
| Nominal resolution ″ | 0.2025 | 1.62 | 0.167438 | 2.679014 | 6.328125 | 6.328125 |
| STEP budget use % | 85.33 | 46.67 | 100.00 | 46.67 | 2.84 | 56.89 |

The derived acceleration (not per-config) is BFT 2.1 °/s², H300 3.472796 °/s², Monturita 10.0 °/s² at the
2.0 s transition time.

## 6. Configuration selection

The **Fine/High selector** is the panel's **startup policy** for a new continuous motion session. It
is distinct from the **active configuration** actually in effect while a session runs.

- **Selector Fine:** start in Fine if the initial effective velocity requirements fit Fine
  capabilities; otherwise start in High if required by the initial velocity.
- **Selector High:** always start in High, regardless of the initial requested velocity. This allows a
  variable-speed session to begin at low velocity while retaining the full High velocity range for the
  whole session.

Configuration selection occurs **only when starting a new continuous motion session from REST**.

## 7. Configuration transitions

The startup policy selects the initial configuration only at session start (§6). During a session the
mechanical configuration changes only through the two transitions below, each of which decelerates the
axes to confirmed rest, applies the MRES/chopper change, then re-publishes the preserved base + manual
velocities:

- **Promotion (Fine → High).** A manual MoveAxis request or update whose composed velocity no longer
  fits the active Fine configuration promotes the session to High. The manual component is saturated
  against the High ceiling, preserving direction; a finite request is never rejected merely for
  exceeding Fine. Once High is established for manual motion, subsequent manual updates remain in High
  regardless of their velocity.
- **Restoration (High → Fine).** When the last manual motion ends (including authorization expiry) on
  a maintained session that was temporarily promoted from Fine, the preceding tracking configuration
  (Fine) is restored. A session whose tracking configuration is High (fast tracking, or the High
  startup policy) never restores Fine.

None of the following ever triggers a configuration change: tracking velocity updates, direction
reversals, authorization renewals, PulseGuide corrections, or changes to the Fine/High selector. A
base tracking update during a temporary manual promotion keeps the tracking configuration's velocity
ceiling, so a temporary promotion is never turned into a permanent configuration change by a base
update. A zero velocity on one axis does not by itself terminate the session; existing session
termination semantics are preserved. STOP, PARK, LIMIT, FAULT and power loss cancel any pending
transition and never resume motion after a protective termination. PulseGuide is never admitted while
a transition is in flight.

## 8. Velocity limiting

The owner-approved behavior is **velocity saturation at the High ceiling**: a valid requested manual
velocity that exceeds the active Fine configuration's capability **promotes the session to High**
(§7) and is then limited to the applicable High maximum, preserving direction. A request that exceeds
the High ceiling is saturated to the High maximum. No configuration is selected to satisfy an
excessive velocity request beyond High.

Malformed requests and operations prohibited by independent safety or operational contracts remain
rejected. Existing tracking, manual movement and guiding composition semantics are preserved unless a
separately approved contract change is made. Limiting applies to the resulting physical motion without
altering timed guiding displacement guarantees.

The firmware exposes, through telemetry, the distinction between:

- **requested velocity** (what the client asked for);
- **limited target velocity** (the requested velocity clamped to the active configuration's ceiling);
- **executed velocity** (the instantaneous reference actually driven, after the velocity transition).

### 8.1 Required examples

For BFT, with an effective Fine limit of 0.96 °/s:

| State | Request | Result |
|---|---|---|
| REST, Fine selector | MoveAxis 0.5 °/s | start **Fine** |
| REST, Fine selector | MoveAxis 4 °/s | start **High** |
| REST, High selector | MoveAxis 0.1 °/s | start **High** |
| Active Fine | MoveAxis 0.97 °/s | **promote to High** (exceeds Fine) |
| Active Fine | MoveAxis 4 °/s | **promote to High** |
| Active Fine | second axis requests a higher velocity | **promote to High** (global) |
| Active High | velocity decreases to sidereal | remain High |
| Active Fine | selector changes to High | no active mechanical reconfiguration |
| Active High | selector changes to Fine | no active mechanical reconfiguration |
| Promoted High | last manual ends | **restore Fine** |

## 9. Continuous velocity transitions

Continuous motion distinguishes two **speed regimes** by the instantaneous signed velocity relative
to the nominal hybrid chopper threshold (`hybrid_threshold_rpm` → axis velocity
`6·hybrid_threshold_rpm / gear_ratio`).  The regime is a property of the *motion*, not of the active
mechanical configuration: a High-configuration session moving below the threshold is ordinary fine
motion, and the threshold is never derived from an instantaneous chopper-mode register read.

- **StealthChop regime** (`|velocity| ≤ threshold`) — ordinary fine motion (sidereal tracking,
  fine variable-rate tracking, fine MoveAxis adjustments, PulseGuide).  A velocity change here is a
  **direct velocity update**: the generator's open-velocity setpoint is replaced in place, with no
  acceleration curve and no incremental limiter.
- **SpreadCycle regime** (`|velocity| > threshold`) — rapid motion (rapid MoveAxis startup,
  acceleration, deceleration, velocity change and direction reversal).  A velocity change here is a
  **planned velocity-transition curve** installed as a hot replacement in the generator.  Both the
  instantaneous executed velocity and the requested target velocity are evaluated, and a transition
  is planned whenever *either* is rapid, so a rest/low-speed → rapid change plans an acceleration
  curve, a rapid → zero or rapid → fine change plans a deceleration curve, and a reversal decelerates
  through zero before accelerating to the opposite sign.

A velocity-transition curve is a finite-difference trajectory with terminal velocity `v1`:

- `v1 ≠ 0` — the generator continues as an open velocity at `v1` once the curve expires;
- `v1 = 0` — a **controlled stop**: the curve decelerates to rest and the generator finalizes
  (DESTINATION) once the executed position settles, without waiting for a coordinator ramp.

New admissible motion replaces an active curve in hot (including a stopping curve, before physical
rest); a transition is never discarded merely because the TMC2209 autonomously switches chopper mode
while the STEP rate crosses the threshold.  The active mechanical configuration is preserved
throughout every transition.

Preventive braking clamps a target velocity at admission so ordinary deceleration `v²/(2a)` can stop
within the remaining operational-limit margin; the generator's limit clamp remains the authoritative
hard protection and always takes precedence over any planned trajectory — a stopping curve is never
continued beyond an operational limit.

## 10. Finite positioning

Finite positioning retains its position-controlled trajectory planner. The **principal trajectory runs
at the High configuration** — acceleration, cruise and deceleration — with the hardware hybrid chopper.
The final destination is quantized onto the Fine grid (256 / fine_mres), clamped to the operational
limits. After the principal trajectory completes and the motors are confirmed at rest, the remaining
displacement toward that Fine-representable destination is closed by a **residual correction at the
existing Fine configuration** (Fine MRES + StealthChop); if no residual remains, the correction is
skipped. Positioning completion is reported only after the residual correction has finished. Canonical
position units, position certainty, and the applicable finite-positioning and subsequent-tracking
contracts are preserved. The executed counter reports the actual reached position, never an unexecuted
destination.

## 11. Timed guiding

PulseGuide duration, direction, replacement, cancellation and per-axis simultaneity are preserved.
Guiding never changes the mechanical configuration. Velocity-transition curves are not applied to
timed guide corrections: the base/manual velocity change is a transition or a direct update while the
timed component keeps its timed mechanism, so the angular area `P × duration` is not altered.

## 12. TMC2209 control

- **Fine:** select `fine_mres`, `TPWMTHRS = 0`, SpreadCycle not forced.
- **High:** select `high_mres`, SpreadCycle not forced, `TPWMTHRS > 0`.

```text
TPWMTHRS = round(fCLK / (N * R_threshold * 256 / 60))
```

Each axis switches independently by its own pulse rate. There is no automatic runtime fallback to
another regime on error; a failed TPWMTHRS write follows the existing latch-a-hardware-fault path. A
permanent forced-SpreadCycle High is considered only if physical validation demonstrates a need.

## 13. Protocol and telemetry

The firmware exposes: calculated Fine/High capabilities, the selected startup policy, the active
configuration, requested velocity, limited target velocity, executed velocity and applicable
transition status. The existing coherent STATE snapshot is extended with the instantaneous (executed) velocity
reference distinct from the commanded reference; the panel invalidates its cache on reboot/profile
change and refreshes state/capabilities after selection.

This required a breaking protocol revision, delivered as **MOUNT v6** (see
`PROTO01_SPECIFICATION.md`): a 16-field CAPS, a 24-field STATE (selected policy, active configuration,
limited target and instantaneous executed velocity) and the `SELECT_CONFIG` command.  The active
configuration reports Fine during the residual finite-positioning correction and High during the
principal finite trajectory.

## 14. Alpaca integration

`AxisRates(axis)` publishes a **stable full supported velocity range**, independent of the selected
startup policy. The distinction between global mount capabilities and the lower effective limit of an
active Fine session is documented: `MoveAxis` requests that exceed an active Fine session's limit are
saturated (a firmware behavior surfaced through STATE telemetry), not silently clamped by the panel.

Velocity limitation is the desired product behavior. Strict ASCOM conformance for this behavior is not
claimed without verification; any actual interoperability or standards deviation is identified
separately. The panel does not duplicate mechanical calculations.

## 15. Validation and error handling

Reject non-finite, zero/negative inputs, unsupported MRES (not a supported power of two dividing the
canonical unit), invalid scales, overflow, non-positive acceleration and an unrepresentable hybrid
threshold. Verify High ≥ Fine in effective capacity and High MRES ≤ Fine MRES (equality valid, e.g.
Monturita). A nominal ceiling reduced only by STEP is valid with a diagnostic; a physically unsafe
configuration must block motion.

On UART failure, configuration mismatch, timer failure, uncertain reference, limits or power loss the
existing protections and recovery are preserved. No error is hidden by switching MRES. A single
executed-position source, consistent with geometry, SET_HOME and PARK/UNPARK, is kept.

## 16. Acceptance criteria

1. Exactly two selectable continuous configurations; no Dynamic. Automatic promotion (Fine → High for
   a MoveAxis that exceeds Fine) and restoration (High → Fine when the last manual motion ends) are the
   only configuration transitions, both performed at confirmed generator rest.
2. The selector is a startup policy; the active configuration changes only through promotion and
   restoration, never through tracking updates, direction reversals, authorization renewals,
   PulseGuide corrections or selector changes.
3. High is shared by fast tracking and the main finite trajectory, with autonomous per-axis hybrid
   switching.
4. A single source computes effective limits and every consumer uses its result.
5. A valid excessive velocity is limited (saturated), never promoted; malformed or unsafe requests
   remain rejected.
6. Requested, limited and executed velocity are distinguishable in telemetry.
7. HOME, destination, executed position, guiding, authorization, STOP and lifecycle are not degraded
   without an explicit contractual decision.
8. The protocol and Alpaca represent selection, capability and limitation coherently.
9. Per-profile physical limits are approved only after experimental evidence.

## 17. Relationship to MA09

MA09 (Fine/Dynamic/Slew with automatic promotion and velocity saturation) is deprecated and retained
unchanged as a historical record. This specification is independent of it and states the desired
product behavior directly; it is not a set of modifications, exceptions or amendments to MA09. Where
the two differ, this specification is authoritative.
