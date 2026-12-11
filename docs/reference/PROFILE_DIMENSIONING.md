# Mount Profile Dimensioning — fixed mechanical configuration reference

**Status:** normative firmware reference (permanent).
**Audience:** a developer adding a new mount profile.
**Companion:** `MA09_SPECIFICATION.md` (the fixed Fine/Dynamic/Slew configuration policy),
`PRODUCT_AND_ARCHITECTURE.md` (in `mount_panel`, product/architecture), the production source in
`main/profiles/`, `main/motors/motors_microsteps.c` and `main/motors/motors_fixed_config.c`.

This document is the single authoritative procedure for choosing the fixed mechanical configuration
values of a new mount profile. It is self-contained: no historical conversation or undocumented
engineering assumption is required.

---

## 1. Variables and units

| Symbol | Meaning | Unit |
|---|---|---|
| `R` | Total mechanical reduction (motor-shaft turns per axis turn) | dimensionless |
| `θ` | Motor full-step angle | degrees |
| `MRES` | Microsteps per full step (TMC2209 resolution, one of 1, 2, 4, 8, 16, 32, 64, 128, 256) | microsteps |
| `v` | Requested axis angular velocity | deg/s |
| `f_STEP` | Physical STEP pulse frequency | Hz (pulses/s) |
| `f_BUDGET` | Normal per-axis STEP frequency budget | Hz |
| `CANONICAL` | Canonical position unit (subdivisions per full step) | dimensionless |
| `Δcanonical` | Canonical-position increment per executed STEP | canonical steps |
| `res` | Theoretical angular resolution per microstep | deg |

Firmware-wide constants (the authoritative production values):

- `f_BUDGET = GEN_NORMAL_PULSE_HZ = 20 000 Hz` per axis (half of the 40 000 emission
  opportunities/s the GPTimer provides, leaving recovery headroom — `GEN_EMIT_US = 25 µs`).
- `CANONICAL = MOTORS_AXIS_CANONICAL_MICROSTEPS = 256`.
- Supported physical MRES range in the motors layer: `MOTORS_MIN_MICROSTEPS = 2` to
  `MOTORS_MAX_MICROSTEPS = 128` (the TMC2209 itself also supports 1 and 256, which the firmware does
  not select).

---

## 2. Mandatory formulas

All formulas are the exact production computations (see `motors_microsteps.c`).

### 2.1 Mechanical STEP frequency

```
f_STEP = |v| × (R / θ) × MRES          (Hz)
```

Derivation: `|v| × R / θ` is the motor full-step rate (full steps/s); multiplying by `MRES` gives the
microstep (STEP) rate. In the code this is `motors_microsteps_fits_for(v, steps_per_dps, mres)` with
`steps_per_dps = R / θ` (`motors_steps_per_dps`).

### 2.2 Maximum angular velocity for a given MRES

```
v_max(MRES) = f_BUDGET × θ / (R × MRES)     (deg/s)
```

The largest `|v|` whose STEP frequency fits the budget at that MRES (`motors_pulse_budget_dps`).

### 2.3 Maximum admissible MRES for a required velocity

For a **nonzero** required velocity `v` (deg/s) — a zero velocity has no finite MRES bound — the
largest resolution whose STEP rate fits the budget is

```
MRES_max(v) = f_BUDGET × θ / (|v| × R)
```

rounded **down** to the nearest supported power of two within `[MOTORS_MIN_MICROSTEPS,
MOTORS_MAX_MICROSTEPS]`. A zero result means even the minimum resolution is infeasible. This is the
inverse of the pulse-budget predicate `motors_microsteps_fits_for` (§2.1), which remains the
authoritative production admission check; it is evaluated here analytically for dimensioning, never
as a runtime resolution selection.

### 2.4 Theoretical angular resolution per microstep

```
res = θ / (R × MRES)                        (deg per microstep)
resolution_arcsec = 3600 × θ / (R × MRES)   (arcseconds per microstep)
```

This is the *commanded* angular quantum per emitted STEP. It is a theoretical resolution, **not** a
claim about physical pointing accuracy (mechanical backlash, periodic error, electrical phase and
loaded deformation are not captured by it).

### 2.5 Canonical position increment per executed STEP

```
Δcanonical = CANONICAL / MRES = 256 / MRES      (canonical steps per STEP)
```

The canonical executed-position counter advances by `Δcanonical` for every physically emitted STEP
(`motors_steps_per_pulse`). `MRES` must divide `CANONICAL` so the increment is an exact integer (all
powers of two in the supported range do).

### 2.6 STEP budget utilization

```
utilization = f_STEP / f_BUDGET × 100%
```

### 2.7 Manual velocity composition capacity

For the active configuration with ceiling `L` and admitted base tracking velocity `B`, the applied
manual component is

```
M_applied = clamp(M_requested, -L - B, L - B)
V         = B + M_applied
```

**Ordering (D-MA09-01):** a request whose magnitude exceeds the independent manual request ceiling
`max_manual_dps` is **rejected** (`OUT_OF_RANGE`) *before* any saturation is applied. Only an
otherwise-valid request (`|M_requested| ≤ max_manual_dps`) is saturated to the active
configuration's remaining capacity. See the MA09 saturation contract (D-MA09-01 / D-MA09-02).

Two distinct manual capabilities must not be conflated:

- **Static published capability** (`max_manual_dps` on the CAPS wire) — the firmware-computed
  manual-only ceiling `min(max_manual_dps, max_continuous_dps, pulse-budget ceiling at the Dynamic
  MRES)`. It is independent of the active session and is the value the gateway advertises
  (`motors_effective_manual_dps`, D-MA09-05).
- **Available composition capacity during a session** — `L - B` (or `-L - B`), which may be *smaller*
  than the static capability when the active configuration is Fine; a manual request is saturated to
  this capacity, not rejected (D-MA09-01).

### 2.8 Generator headroom policies

- The configured `f_BUDGET` (20 000 Hz) already reserves 50 % headroom below the 40 000
  opportunities/s the GPTimer provides; it is **not** the absolute emission maximum.
- The final fine-correction path sizes its velocity to **0.9 × f_BUDGET** (a 10 % headroom) and then
  caps it at `fine_max_dps`; this is separate from the general configuration admission budget.
- The continuous-motion dimensioning (`continuous_mres_dps`, legacy, removed in CP6) is superseded by
  the fixed `dynamic_mres`.

Distinguish `f_BUDGET` (the configured budget every profile must respect) from the additional
0.9× headroom the fine-correction path applies internally.

### 2.9 Supported resolutions and REF02 representability

- The canonical position unit is `CANONICAL = 256` subdivisions per motor full step, independent of
  `MRES`; the canonical executed-position counter advances by `Δcanonical = 256 / MRES` per emitted
  STEP (§2.5).
- The motors layer selects only `MRES ∈ {2, 4, 8, 16, 32, 64, 128}` (powers of two within
  `MOTORS_MIN_MICROSTEPS`..`MOTORS_MAX_MICROSTEPS`); each divides 256, so every pulse advances an
  exact integer number of canonical steps.
- **Fine MRES is pinned to 128** under the current policy (D-MA09-07): it is the finest supported
  resolution, guaranteeing REF02 destination representability and exact HOME (the finest grid,
  quantum 2 canonical steps). A finite move whose target is not on the Slew grid is completed by the
  final Fine correction at MRES 128, never by rounding the canonical target to the Slew grid.
- Canonical exactness is *commanded* exactness; it does not demonstrate physical pointing accuracy
  (see §2.4).

---

## 3. Configuration selection procedure (new mount profile)

1. **Establish the total reduction ratio `R`** from the harmonic-drive and pulley stages.
2. **Establish the motor full-step angle `θ`** (0.9° or 1.8° for the current NEMA 17 family).
3. **Establish the required velocities**:
   - ordinary tracking (sidereal ≈ 0.00418 deg/s) and the default guide correction (0.25 deg/s);
   - the desired continuous (Dynamic) tracking ceiling;
   - the desired finite-positioning (Slew) ceiling;
   - the independent manual ceiling (2.0 deg/s for all current profiles).
4. **Pin the Fine MRES to 128** (`fine_mres = MOTORS_MAX_MICROSTEPS`), the REF02 exact-position and
   exact-HOME representability constraint (D-MA09-07).
5. **Calculate the required Fine velocity capacity**: it must admit `sidereal base + default guide`
   inside Fine, i.e. `fine_max_dps ≥ 0.00418 + 0.25 ≈ 0.254` deg/s. The approved value is 0.26 deg/s.
6. **Verify default guide compatibility**: confirm `fine_max_dps − (default guide rate) ≥ sidereal
   base`, so ordinary sidereal tracking plus the default guide fits Fine without saturation.
7. **Calculate the maximum admissible Dynamic MRES**: `MRES_max(dynamic_max_dps)` from §2.3, rounded
   down to the nearest supported power of two. The Dynamic ceiling is `max_continuous_dps`.
8. **Calculate the maximum admissible Slew MRES**: `MRES_max(max_slew_dps)` from §2.3, rounded down.
9. **Select supported driver resolutions** without exceeding the calculated limits, and verify each
   is a TMC2209 MRES within `[2, 128]`.
10. **Verify STEP frequency utilization** for every configuration and axis (§2.6), and run
    `motors_fixed_config_validate` (the fixed-configuration validation) plus the profile-contract /
    fixed-config host tests.
11. **Verify the independent manual request limit**: `max_manual_dps ≤ max_continuous_dps` (the
    gateway's CAPS consistency bound) and `max_manual_dps` is a positive finite value.
12. **Update the independent expected-value fixtures**: adding a new profile requires adding its
    independent expected values to `test_profile_contract.py` (scale, DIR polarity, speed ceilings,
    the fixed Fine/Dynamic/Slew `mres`+`dps` literals, hard limits) and to any other profile-contract
    test with per-profile expected values (`test_fixed_config.py`, `test_effective_manual.py`), so the
    new profile's values are asserted against independent literals rather than the production code.
13. **Execute the existing fixed-configuration validation and profile regression tests** across all
    supported profiles (H300, BFT, Monturita, and any newly introduced profile).
14. **Perform appropriate physical experimental validation** (resonance, smoothness, positioning
    repeatability) — the largest mathematically admissible MRES is a candidate, not proof of optimal
    physical motor behavior.

> The largest mathematically admissible MRES is a *selection candidate*, not a demonstration of
> optimal physical motor behavior. Fine smoothness, resonance and loaded performance are established
> by experiment (MA09 §22/§23), not by the formulas alone.

---

## 4. Worked examples (approved profiles)

`steps_per_dps = R / θ`. All three profiles pass `motors_fixed_config_validate`. **Driver operating
mode:** Fine and Dynamic use StealthChop; Slew uses SpreadCycle (the mode follows the configuration,
not the velocity or distance).

### H300 — `R = 300`, `θ = 0.9°`, `steps_per_dps = 333.33`

| Configuration | MRES | max v (deg/s) | f_STEP (Hz) | utilization | res (deg/µstep) | Δcanonical |
|---|---:|---:|---:|---:|---:|---:|
| Fine | 128 | 0.26 | 11 093 | 55.5 % | 2.344e-05 | 2 |
| Dynamic | 16 | 2.5 | 13 333 | 66.7 % | 1.875e-04 | 16 |
| Slew | 8 | 6.0 | 16 000 | 80.0 % | 3.750e-04 | 32 |

### BFT — `R = 500`, `θ = 0.9°`, `steps_per_dps = 555.56`

| Configuration | MRES | max v (deg/s) | f_STEP (Hz) | utilization | res (deg/µstep) | Δcanonical |
|---|---:|---:|---:|---:|---:|---:|
| Fine | 128 | 0.26 | 18 489 | 92.4 % | 1.406e-05 | 2 |
| Dynamic | 8 | 2.5 | 11 111 | 55.6 % | 2.250e-04 | 32 |
| Slew | 8 | 4.0 | 17 778 | 88.9 % | 2.250e-04 | 32 |

BFT Fine is the tightest configuration at ≈ 92.4 % of `f_BUDGET` — a deliberate consequence of
preserving Fine MRES 128 at the 0.26 deg/s ceiling on a 500:1 reduction; it requires physical
validation, not an assumption of reliability.

### Monturita — `R = 4`, `θ = 1.8°`, `steps_per_dps = 2.22`

| Configuration | MRES | max v (deg/s) | f_STEP (Hz) | utilization | res (deg/µstep) | Δcanonical |
|---|---:|---:|---:|---:|---:|---:|
| Fine | 128 | 0.26 | 74 | 0.4 % | 3.516e-03 | 2 |
| Dynamic | 128 | 2.5 | 711 | 3.6 % | 3.516e-03 | 2 |
| Slew | 16 | 20.0 | 711 | 3.6 % | 2.813e-02 | 16 |

---

## 5. Why the Fine ceiling is 0.26 deg/s

`fine_mres = 128` is fixed by REF02 exact-position/exact-HOME representability. The Fine ceiling must
admit ordinary sidereal tracking **plus the default 0.25 deg/s guide correction** inside Fine without
saturating the timed correction:

```
0.00418 (sidereal) + 0.25 (default guide) = 0.25418 ≤ fine_max_dps
```

0.26 deg/s is the approved **Fine engineering choice**: it satisfies the required composition with a
small margin above the current minimum (`0.00418 + 0.25 = 0.25418` deg/s). It is not a mathematical
minimum, and it does not guarantee the full configurable guide-rate range (0–1 deg/s), which the
accepted trade-off does not guarantee inside Fine (D-MA09-04).

> **If a future mount cannot support Fine MRES 128 at the required tracking and guiding capacity**
> (its `R/θ` is large enough that even the required `base + guide` velocity would exceed the Fine
> pulse-budget ceiling at MRES 128), this is an explicit incompatibility that must be resolved by
> owner decision — it must **not** be worked around by silently reducing Fine MRES, exceeding the
> pulse budget, or violating REF02 exact-position/exact-HOME representability.

The required Fine ceiling is bounded below by the worst-case composition
`required_fine_ceiling ≥ |base_tracking| + |guide_correction|` and above by the Fine pulse-budget
ceiling `v_max(128)`.

---

## 6. Why Monturita keeps Fine/Dynamic fine but H300 and BFT do not

`f_STEP` scales with `R/θ`. Monturita's `R/θ = 4/1.8 ≈ 2.22` is ~150× smaller than H300's
`333.33`, so even its 20 deg/s Slew ceiling at MRES 16 produces only 711 Hz — far below `f_BUDGET`.
Monturita therefore keeps the finest resolution (128) in Fine and Dynamic, where the low velocities
stay well within budget; its Slew uses a coarser fixed resolution (16) rather than the finest.

H300 (300:1) and BFT (500:1) have much larger `R/θ`, so their faster Dynamic and Slew velocities
would exceed `f_BUDGET` at MRES 128; they use coarser fixed resolutions (H300 16/8, BFT 8/8) to stay
within budget. The **Fine** configuration stays at MRES 128 for all three profiles because its
velocity ceiling (0.26 deg/s) is low enough that even the largest reduction (BFT) fits.

---

## 7. New-mount configuration checklist

- [ ] **Mechanical parameters** — `R` (total reduction) and the harmonic/pulley stages recorded.
- [ ] **Motor parameters** — `θ` (full-step angle, 0.9° or 1.8°) recorded.
- [ ] **Required operating velocities** — tracking, guiding, Dynamic continuous and Slew finite
      velocities established.
- [ ] **Fine tracking and guide compatibility** — `fine_mres = 128`;
      `fine_max_dps ≥ |base_tracking| + |guide_correction|` and ≤ the Fine pulse-budget ceiling
      (`v_max(128)`); an unsupportable combination is an explicit incompatibility, not a silent
      resolution reduction.
- [ ] **Dynamic configuration calculation** — `dynamic_mres` = largest supported power of two
      ≤ `MRES_max(dynamic_max_dps)`, `dynamic_max_dps = max_continuous_dps` ≥ `fine_max_dps`.
- [ ] **Slew configuration calculation** — `slew_mres` = largest supported power of two
      ≤ `MRES_max(max_slew_dps)`.
- [ ] **Supported resolutions** — each MRES is a TMC2209 value within `[2, 128]` and divides the
      canonical unit 256.
- [ ] **REF02 representability** — Fine MRES 128 preserved for exact-position / exact-HOME; no target
      rounded to the Slew grid.
- [ ] **Pulse-budget verification** — every configuration's `f_STEP ≤ 20 000 Hz` on both axes;
      utilization recorded.
- [ ] **Manual capability verification** — `max_manual_dps` positive, finite and
      ≤ `max_continuous_dps` (static published capability) and bounded by the Dynamic pulse-budget
      ceiling.
- [ ] **Existing configuration validator** — `motors_fixed_config_validate()` passes.
- [ ] **Independent profile-contract fixtures** — the new profile's independent expected values
      added to `test_profile_contract.py` (and any other per-profile contract test, e.g.
      `test_fixed_config.py`, `test_effective_manual.py`) before running the regression.
- [ ] **Host regression** — profile-contract and fixed-config host tests pass on the new profile and
      on every other supported profile.
- [ ] **PROTO regression** — the MOUNT v5 protocol unit suite and CAPS/STATE tests pass (no wire
      change expected).
- [ ] **ESP-IDF build** — the firmware builds for the new profile.
- [ ] **Physical experimental validation** planned (resonance, smoothness, positioning repeatability)
      before adoption.
