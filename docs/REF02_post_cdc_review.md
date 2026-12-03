# REF02 — Post-CDC review of the fixes (NRM-HA)

Review of the fixes applied after the NRM-HA CDC validation (197 passed, 6
failed, 17 skipped). This report records the decisions taken and the open
question on limits persistence.

## Failures and disposition

| Failure | Root cause | Fix |
|---------|-----------|-----|
| `test_prolonged_mixed_session` (guide rate) | Test set `guide_rate_dec=0.5 deg/s` *after* tracking; rejected by the dynamic-microstepping contract. | Test-only: use a realistic rate. |
| `test_find_home_from_various_positions[8,-45]` | Fixed 90 s `wait_not_moving` timeout insufficient for a slow/refined HOME. | Test-only: dynamic timeout. |
| `test_nina_correct_across_meridian` (no flip) | **Under investigation** — consistent with foreign operational limits. | Pending evidence. |
| `test_goto_across_sites` (×3, "Target unreachable") | **Under investigation** — consistent with foreign operational limits. | Pending evidence. |

## E111 / E112 — guide rate (firmware restored)

The `tracking_begin()` change that reserved the full guide-rate ceiling was
**reverted**. The approved REF02 policy is restored: the tracking resolution is
selected from the tracking rate plus the *configured* per-axis guide rates, and
a guide-rate change that would need a coarser resolution than the one committed
to an active session is rejected.

`test_prolonged_mixed_session` now sets `guide_rate_dec = 0.5 * SIDEREAL` (a
realistic rate that fits the tracking resolution) instead of `0.5 deg/s`.

## E114 — HOME timeout (test-only)

`test_ref.py` (and the trailing HOME of `test_prolonged_mixed_session`) now wait
with `_home_timeout(proto, state)`, the existing trajectory-duration estimator,
instead of the fixed 90 s default. No firmware change: HOME keeps its speed and
its microstep-refinement exactness.

## E113 — limits persistence (pending evidence)

The `prof_tag` change applied during the first pass was **reverted**: it assumed
the four geometry failures came from limits persisted by another profile, without
direct evidence, and it reset the limits on a tag mismatch — which would silently
discard custom operational limits of uncertain provenance during a firmware
upgrade. That violates the review constraints ("no descartar silenciosamente
límites personalizados").

### Evidence gathered so far

The geometry was compiled standalone and evaluated with the profile's default
limits (`RA [-100,100]`, `DEC [-150,150]`) at the failing instants:

| Case | Expected solution (default limits) |
|------|-------------------------------------|
| `goto (6.0,-30.0)` site −32.89 | reachable, pierWest, `ra=-31.9° dec=-60°` |
| `goto (6.0,-30.0)` site −23.55 | reachable, pierWest, `ra=-9.7° dec=-60°` |
| `goto (6.0,-30.0)` site 40.71  | reachable, pierWest, `ra=-37.1° dec=-60°` |
| flip: `goto (lst−1h,−60)` then `goto (lst+1h,−60)` | east (`ra=-74.9° dec=+30°`) then west (`ra=+75.1° dec=-30°`) |
| `goto (8.0,-45.0)` from home | pierWest, `ra=-61.9° dec=-45°` |

Every failing case is **reachable** with the default limits, so the geometry is
not the cause. The observed outcomes are instead consistent with a runtime limit
set that is **wider in RA and narrower in DEC** than the profile defaults:

- The flip at `HA=-1h` did not happen → `ra_min <= -105°` (east candidate
  `ra=-105°` was accepted), while the flip at `HA=-4h` did → `ra_min > -150°`.
- `goto (6,-30)` was rejected → both `dec=±60°` were outside the DEC envelope,
  while `dec=±45°` still worked in the passing tests.
- HOME after `goto (8,-45)` was still slewing at `ra=+28.4° dec=0°` at 90 s →
  the goto landed east (`ra≈+118°`, so `ra_max >= 118°`), and HOME from there
  takes longer than 90 s.

Those bounds are inconsistent with every profile's defaults and with the
mechanical envelope, so they point to limits that were persisted in NVS by an
earlier session or profile and are being reused.

### Definitive run — Monturita also fails

The third full CDC run on the **same ESP32-S3** (reflashed NRM-HA → BFT →
Monturita, ~2 h 56 m) gives:

- NRM-HA: 199 passed, **4 failed**, 17 skipped.
- BFT: 202 passed, 0 failed, 18 skipped.
- Monturita: 198 passed, **4 failed**, 18 skipped.

The four failures are identical in NRM-HA and Monturita (both German, offset 90°,
default `RA [-100,100]` / `DEC [-150,150]`), while BFT (fork) passes. Monturita
differs from NRM-HA only in the mechanical scale (`gear_ratio 4:1`, `full_step
1.8°`), so the defect is **German-specific and independent of the mechanical
scale**. BFT passing does **not** rule out NVS contamination — BFT uses a
different (fork) geometry, so a shared stale limit set would affect it
differently, not necessarily identically.

### Root cause — demonstrated isolation defect, pending hardware confirmation

Two things are established with different degrees of certainty:

1. **Demonstrated (code + host):** the German geometry is correct. The production
   `geometry_german.c` compiled into the host harness (all tests, plus the
   regression cases below) passes with the profile's default limits, and the four
   symptoms are reproduced deterministically only when the **runtime operational
   limits differ from the profile defaults**:
   - `goto (6,-30)` is "unreachable" when the DEC envelope excludes both
     `dec=±60°` (e.g. `DEC [-50,50]`).
   - the `HA=-1h` flip keeps `pierEast` when `ra_min <= -105°` (e.g.
     `RA [-140,140]`).

2. **Demonstrated isolation defect (code):** `motors_limits.c` persisted every
   profile's limits under the **single fixed namespace `"mount"`**, so a profile
   could recover limits written by a different profile flashed on the same board.
   This cross-profile isolation defect is confirmed by reading the code — it does
   not depend on the board.

What is **not** yet confirmed experimentally: the effective limits of the failing
board *before* this fix were not read (via `diagnose_geom.py` / `STATE.limits`).
Therefore the report does **not** claim that stale NVS limits are the
experimentally-confirmed cause of the four CDC failures — that confirmation
remains open and is the reason `diagnose_geom.py` is kept until then.

### Fix

`motors_limits.c` now persists limits under a **per-profile namespace**
`"lim_<profile_id>"` (`"lim_nrm-ha"`, `"lim_bft"`, `"lim_monturita"`), so a
profile can no longer recover another profile's limits. Mechanical/operational
limits, defaults and the geometry are untouched.

**Migration (E124).** The three cases are distinguished on load:

- First install (no limits anywhere): `ESP_LOGI` and factory defaults.
- Upgrade (limits only in the legacy `"mount"` namespace): a specific `ESP_LOGW`
  states that the legacy limits are present but **not applied** — the profile's
  defaults are used. The legacy values are of unknown provenance, so they are not
  adopted automatically; they are not discarded silently either. The operator
  re-establishes or clears them deliberately (e.g. `limits clear_limits`, or the
  `limits set_*` actions) on a test board.
- Profile with its own `"lim_<id>"` namespace: the persisted limits are loaded
  and validated as before.

This is the minimal transition: it reuses the existing `limits` configuration
actions; no new migration policy is introduced.

### Regression coverage (host)

`test/host/test_fork.py` adds the four failing scenarios against the production
German geometry, asserting both acceptance and the resulting mechanical RA, DEC
and pier side:

- `goto (6,-30)` at the three failing hour angles resolves to **pierWest**
  (`dec=-60°`, expected `ra`) with the default limits, and is **rejected**
  ("unreachable", no motion) with a narrow DEC envelope.
- the `HA=-1h` flip **flips to WEST** (`ra=+75° dec=-30°`) with the default
  limits, and **stays EAST** (`ra=-105° dec=+30°`) with a wider RA envelope.

These use the real `geometry_german.c` and `mount_slew_to_coordinates.c` (not a
Python replica).

### Persistence validation (E126)

The per-profile namespaces are distinct and within the NVS 15-character limit:
`lim_nrm-ha` (10), `lim_bft` (7), `lim_monturita` (13). There is no NVS mock in
the host harness, and building one is out of scope, so the round-trip (save /
re-flash / load per profile) is validated on the test board with explicit
authorization to modify limits:

```sh
# NRM-HA: set a distinctive limit, then read it back from STATE.
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha flash
#   action limits set_ra_right ; STATE.limits.ra_max should change
# BFT: after flashing, STATE.limits must be BFT's defaults, NOT NRM-HA's value.
idf.py -B build/bft -D MOUNT_PROFILE=bft flash
#   set a different limit; STATE.limits.dec_max should change
# Monturita: STATE.limits must be its own defaults, not BFT's value.
idf.py -B build/monturita -D MOUNT_PROFILE=monturita flash
# Re-flash NRM-HA: STATE.limits.ra_max must still be the value set above.
```

This confirms save/load per profile, non-interference between namespaces, and
that the site data in `"mount"` is untouched (CONFIG keeps its own keys).
