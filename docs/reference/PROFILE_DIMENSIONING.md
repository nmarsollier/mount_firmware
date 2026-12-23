# Mount Profile Dimensioning — Fine/High mechanical configuration reference

**Status:** normative firmware reference (permanent), MA10 Fine/High.
**Audience:** a developer adding a new mount profile.
**Companion:** `FINE_HIGH_DESIGN_SPECIFICATION.md` (the normative motion architecture),
`PRODUCT_AND_ARCHITECTURE.md` (in `mount_panel`), and the production source in `main/profiles/`,
`main/motors/motors_capabilities.c`, `main/motors/motors_microsteps.c`.

This document is the single authoritative procedure for choosing the physical parameters of a new
mount profile and for deriving the effective capabilities the firmware reports.  It is
self-contained.  Historical MA09 (Fine/Dynamic/Slew) dimensioning is superseded and is not
described here.

> **All mechanical performance targets below remain experimental** and are **not** physically
> validated.  Nominal motor RPM limits and theoretical resolution are engineering candidates, not
> demonstrated physical capability.

## 1. Variables and units

| Symbol | Meaning | Unit |
|---|---|---|
| `θ` | Motor full-step angle | degrees |
| `R` | Total mechanical reduction (motor-shaft turns per axis turn) | dimensionless |
| `MRES` | Microsteps per full step (Fine or High) | microsteps |
| `RPM` | Nominal motor speed ceiling | rev/min |
| `v` | Axis angular velocity | deg/s |
| `f_STEP` | Physical STEP pulse frequency | Hz |
| `f_BUDGET` | Normal per-axis STEP frequency budget | Hz |
| `CANONICAL` | Canonical position unit (subdivisions per full step) | dimensionless |
| `res` | Nominal angular resolution per microstep | arcsec/pulse |

Firmware-wide constants (authoritative production values):

- `f_BUDGET = GEN_NORMAL_PULSE_HZ = 20 000 Hz` per axis (half of the 40 000 emission
  opportunities/s the GPTimer provides, leaving recovery headroom — `GEN_EMIT_US = 25 µs`).
- `CANONICAL = MOTORS_AXIS_CANONICAL_MICROSTEPS = 256`.
- Supported physical MRES: the powers of two `{2, 4, 8, 16, 32, 64, 128}` — the only resolutions
  the motors layer accepts (enforced by `motors_capability_compute` and the startup validation).

## 2. Mandatory formulas

All formulas are the exact production computations (`motors_microsteps.c`,
`motors_capabilities.c`).

### 2.1 Mechanical STEP frequency

```
f_STEP = |v| × (R / θ) × MRES          (Hz)
```

### 2.2 Effective velocity of one configuration

The effective motor RPM of a configuration is the minimum of the configured RPM ceiling, the
STEP-budget RPM, and any independent mechanical restriction (none in the current profiles):

```
N        = 360 / θ                      full steps per motor rev
P        = N × MRES                     pulses per motor rev
R_step   = 60 × f_BUDGET / P            maximum RPM by STEP budget
R_eff    = min(RPM, R_step)             effective motor RPM
V_eff    = 6 × R_eff / R                effective axis velocity (deg/s)
f_eff    = R_eff × P / 60               effective STEP frequency (Hz)
```

The limiting factor (RPM or STEP) is observable; ties resolve deterministically
(`motors_capability_compute`).

### 2.3 Nominal angular resolution

```
resolution_arcsec = 3600 × θ / (R × MRES)     (arcsec/pulse)
```

Theoretical commanded resolution, **not** a claim about physical pointing accuracy.

### 2.4 Canonical position increment

```
Δcanonical = CANONICAL / MRES = 256 / MRES      (canonical steps per STEP)
```

The executed-position counter advances by `Δcanonical` per emitted STEP (`motors_steps_per_pulse`).

### 2.5 Derived symmetric acceleration

The acceleration/deceleration magnitude is derived from the effective maximum MoveAxis velocity
(the High configuration's `V_eff`) and a single transition-time parameter:

```
A = V_eff(High) / max_transition_time_s       (deg/s²)
```

`max_transition_time_s` is the **nominal full-range transition dimensioning parameter** — the time
for a rest→`V_eff(High)` or `V_eff(High)`→rest transition.  It is **not** a mandatory duration for
every individual transition: an individual transition duration is derived from the actual signed
velocity difference, so a small velocity change completes in proportionally less time.

```
t_transition = |v1 - v0| / A
```

A complete direction reversal (`+v → -v`) requires **two** transition legs (decelerate through zero,
then accelerate opposite), so its total time is `(|v0| + |v1|) / A`.

### 2.6 Nominal stopping distance

```
d_stop = v² / (2·A)
```

Used by preventive braking (`brake_target`); the generator's operational-limit clamp remains the
authoritative hard protection.

## 3. Profile structure

`MountProfile` carries only the MA10 physical set plus board electronics:

- `full_step_deg`, `gear_ratio`.
- `fine_mres`, `fine_max_rpm`, `high_mres`, `high_max_rpm`.
- `hybrid_threshold_rpm`, `max_transition_time_s`.
- `HardwareProfile` (per-axis `AxisHardwareProfile` STEP/DIR/UART/polarity/physical+default limits;
  board LED/buzzer/IRUN/IHOLD).

There is **no** independent Slew/Dynamic/manual velocity field.  The finite slew uses a principal
High trajectory plus, when necessary, a residual Fine correction (see §7); the derived acceleration
uses the effective High velocity.  `max_transition_time_s` is the sole parameter governing derived
acceleration and deceleration.

## 4. Configuration selection procedure (new mount profile)

1. Establish the total reduction `R` and the motor full-step angle `θ` (0.9° or 1.8°).
2. Choose Fine and High MRES (powers of two in `[2, 128]`; High ≤ Fine, equality allowed).
3. Choose the nominal motor RPM ceilings `fine_max_rpm`, `high_max_rpm`.
4. Choose the hybrid chopper threshold `hybrid_threshold_rpm`.
5. Choose `max_transition_time_s` (initial criterion: **2.0 s** for a rest↔`V_eff(High)` transition).
6. Verify, for each configuration and axis, `f_eff ≤ f_BUDGET` (the `motors_microsteps_fits_for`
   predicate; `motors_validate_motion_profile` is the startup gate).
7. Verify `High V_eff ≥ Fine V_eff` and High MRES ≤ Fine MRES.

## 5. Worked examples (current profiles)

All three profiles use `max_transition_time_s = 2.0 s` and `hybrid_threshold_rpm = 100`.

| Profile | θ | R | Fine MRES / RPM | High MRES / RPM |
|---|---:|---:|---|---|
| H300 | 0.9 | 302.35 | 64 / 80 | 4 / 350 |
| BFT | 0.9 | 500 | 32 / 80 | 4 / 350 |
| Monturita | 0.9 | 4 | 128 / 2/3 | 128 / 40/3 |

Derived effective capabilities (nominal, experimental):

| Profile | Fine V_eff (deg/s) | High V_eff (deg/s) | Fine res (″) | High res (″) | A (deg/s²) |
|---|---:|---:|---:|---:|---:|
| H300 | 0.930213 | 6.945593 | 0.167438 | 2.679014 | 3.472796 |
| BFT | 0.96 | 4.2 | 0.2025 | 1.62 | 2.1 |
| Monturita | 1.0 | 20.0 | 6.328125 | 6.328125 | 10.0 |

For H300: Fine is STEP-limited (`R_step` = 46.875 RPM < 80), High is RPM-limited (`R_step` = 750 RPM
> 350).  BFT Fine/High are likewise RPM-limited; Monturita High is RPM-limited (its low `R` keeps
`f_STEP` far below the budget).

## 6. Monturita rationale

Monturita is a lightweight, balanced mount with a low `R/θ ≈ 4.44`, so its STEP frequency is ~75×
lower than H300's at the same velocity.  It keeps the finest MRES (128) in both Fine and High, and
its low motor RPM operating range keeps every velocity well within the STEP budget.  Its profile is
adjustable; the values above are the experimental defaults, not a physical claim.

## 7. Finite positioning quantization

The principal finite trajectory runs at High (acceleration, cruise, deceleration) with the hybrid
chopper.  The final destination is quantized onto the **Fine grid** (`Δcanonical = 256 / fine_mres`),
clamped to the operational limits.  After the principal trajectory completes and the motors are at
rest, a residual correction at the existing Fine configuration closes the remaining displacement
toward that Fine-representable destination; if no residual remains, the correction is skipped.  The
executed counter reports the actual reached position, never an unexecuted destination.

## 8. Rapid MoveAxis velocity transitions

Rapid motion (the SpreadCycle regime, `|v|` above the hybrid threshold) uses a shared
velocity-transition curve (the same curve representation and STEP generator as finite motion).
Ordinary StealthChop-regime fine motion uses direct velocity updates.  The hybrid threshold axis
velocity is:

```
v_threshold = 6 × hybrid_threshold_rpm / R       (deg/s)
```

## 9. Finite Slew planning

The finite trajectory is a **position-controlled** trapezoidal/triangular profile:

- **Trapezoidal** when the distance is long enough to reach the effective High ceiling: accelerate
  at `A`, cruise at `V_eff(High)`, then decelerate at `A`.
- **Triangular** when the distance does not permit reaching `V_eff(High)`: the velocity ramps up to
  an apex below the ceiling and immediately ramps down (no cruise).

Finite slew and rapid MoveAxis velocity transitions share the **same curve representation and STEP
generator** (`curve_plan_finite` / `curve_plan_velocity_transition` over `gen_axis_t`), but have
different planning objectives:

- finite slew → a **final position** (the Fine-representable destination, reached by a High principal
  trajectory plus a residual Fine correction);
- velocity transition → a **final velocity** (the transition curve's terminal velocity).

Acceleration/deceleration is the **derived symmetric `A`**; there is no jerk-limited S-curve.
These profile shapes and the derived values remain **experimental** until physically validated.
