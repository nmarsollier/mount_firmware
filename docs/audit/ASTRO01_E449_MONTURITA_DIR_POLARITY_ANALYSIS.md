# ASTRO01.7.1 — E449: Monturita DIR polarity contract mismatch

**Status:** root cause confirmed — stale test expectation (not a production defect); the
independent test oracle has been corrected and owner-validated (Monturita host suite
207 passed + 6 profile-specific skips, zero failures).
**Reference date:** 2026-12-06.
**Parent:** `ASTRO01_AUDIT.md` (revision 21), `docs/PRODUCT_AND_ARCHITECTURE.md`.

**Owner confirmation:** Monturita underwent a motor replacement whose resulting change in
motor rotation direction was **intentional**. The current production profile
(`main/profiles/profile_monturita.c`) therefore contains the intended polarity (RA `0`,
DEC `1`); the previous independent test oracle (`RA 1`, `DEC 0`) reflected the pre-
replacement motor and was stale. Production code remains frozen; only the test
expectation was corrected.

---

## 1. Observed failure

`test_profile_contract.ProfileContractTests.test_dir_polarity_matches_declared`
(`test/host/test_profile_contract.py`), the Monturita host run only:

```
AssertionError: 0 != 1
```

`actual == 0`, `expected == 1`. NRM-HA and BFT pass; Monturita is the only profile that
fails. The failing axis is **RA (axis 0)**: the loop checks axis 0 first and stops there.

---

## 2. Expected vs actual polarity per axis

`dir_positive_level` semantics (`main/profiles/mount_profile.h:27`): "DIR level that
yields positive rotation" — `true` means positive rotation is DIR HIGH, `false` means DIR
LOW.

| Profile | Production RA | Production DEC | Test oracle RA | Test oracle DEC | Match |
|---|---|---|---|---|---|
| nrm_ha | true (1) | false (0) | 1 | 0 | yes |
| bft | false (0) | false (0) | 0 | 0 | yes |
| monturita | **false (0)** | **true (1)** | **1** | **0** | **no (both axes swapped)** |

For Monturita the production polarity is the exact opposite of the test oracle on both
axes. The first assertion that fires is RA: `0 != 1`.

---

## 3. Origin and authority of each value

**Expected (test oracle)** — `test/host/test_profile_contract.py:13-26`, the `EXPECTED`
dict. Its docstring states it is an *independent* oracle, "NOT read from the firmware, so
a wrong reduction, polarity, speed or limit cannot silently shift the assertions". The
Monturita entry `"dir_positive": (1, 0)` has been present unchanged since the original
commit `f422538`.

**Actual (production)** — `main/profiles/profile_monturita.c:20,27`
(`.dir_positive_level = false` for RA, `= true` for DEC). The host wrapper
`host_dir_positive_level` (`test/host/host_main.c:248-253`) reads
`mount_profile.axes[axis].dir_positive_level` directly, so the harness faithfully reports
the compiled profile value; the harness is not the source of the mismatch.

**Historical change (confirmed):** commit `ce6238b` ("CSV protocol", 2026-12-04) swapped
the Monturita polarity:

```diff
[AXIS_RA] = {
-    .dir_positive_level = true,
+    .dir_positive_level = false,
[AXIS_DEC] = {
-    .dir_positive_level = false,
+    .dir_positive_level = true,
```

That commit touched **only** Monturita (not NRM-HA or BFT), and did **not** update the
independent test oracle nor any documentation. The test oracle was last modified at
`3cef132`, before the swap, and therefore still reflects the pre-swap `(1, 0)`.

**Documentation:** `test/README.md:9` documents Monturita as *"German equatorial (same
design and wiring as NRM-HA, coarse reduction for development on the bench)"*. NRM-HA's
polarity is `(1, 0)`, consistent with the test oracle, not with the post-swap production
`(0, 1)`.

---

## 4. Confirmed defects versus hypotheses

**CONFIRMED (source evidence):**

- The Monturita production polarity `(0, 1)` disagrees with the independent test oracle
  `(1, 0)` — a real contract mismatch, not a harness artefact.
- The mismatch was introduced by the undocumented polarity swap in `ce6238b`.
- The independent oracle and the "same wiring as NRM-HA" documentation were not updated
  in that commit.

**HYPOTHESIS (strong evidence, not conclusive):** the `ce6238b` swap was a defect — an
unexplained, profile-only polarity inversion in a "CSV protocol" commit, contradicting
both the independent oracle and the "same wiring as NRM-HA" note. There is no recorded
physical rewiring to justify it.

**Requires owner confirmation:** the actual physical DIR polarity of the Monturita board.
Only the owner can authoritatively say whether the swap reflects a real wiring change.
The production code and the test oracle must not be changed without that confirmation.

---

## 5. Profile selection and initialization

Profile selection is correct: `test/host/Makefile` uses `PROFILE ?= nrm_ha`, and
`make PROFILE=monturita test` builds `libhost_monturita.so` from `profile_monturita.c`
(`PROFILE ?= monturita` → `profile_$(PROFILE).c`). `host_dir_positive_level` reads the
compiled profile value directly, with no per-test mutable state. The polarity value is a
compile-time constant, so no initialization or residual state can affect it. The correct
Monturita profile is compiled and loaded; the defect is the profile's *content*.

---

## 6. Evaluation of the six skipped tests

The six skips (`grep skipTest test/host/*.py`) all follow directly from Monturita's
mechanical characteristic (`gear_ratio = 4.0`, so `motors_microsteps_select` always
returns MRES 128 for every admissible speed):

1. `test_fine_positioning.py:261` — `test_failed_fine_correction_latches_fault`: skips
   when `primary_q == 2` (Monturita's primary grid is already the finest; no fine
   correction can be exercised).
2. `test_slew_completion.py:222` — `test_definitive_uses_single_rounding_not_double`:
   skips when `primary_q == 2` (no double-rounding divergence is possible).
3-6. `test_tracking_resolution.py:165,176,193,232` — skip when
   `_incompatible_ra_rate(m)` returns `None`, i.e. no admissible guide rate needs a
   coarser resolution than the active one. For Monturita the active tracking resolution
   is always the finest (128), so no rate is incompatible.

All six skip conditions are supported by the profile's mechanics. No unsupported skip was
found; none should be removed or weakened.

---

## 7. Implemented correction

The owner confirmed the motor replacement and the intentional rotation-direction change,
so the production profile is correct and the independent oracle was stale. The correction
is the second branch of the prior proposal, now implemented:

- `test/host/test_profile_contract.py` — Monturita `dir_positive` corrected `(1, 0)` →
  `(0, 1)`. The independent oracle remains independent (it is not derived from the
  production profile); NRM-HA and BFT expectations are preserved.
- The improved diagnostic assertion (profile/axis/expected/actual) is preserved.
- No production code, GPIO direction, motor control, or mechanical constant was changed.

## 8. Remaining validation

The authoritative physical polarity is now confirmed. Remaining owner-side validation:

```sh
# Isolated Monturita profile contract test.
cd test/host && make build
NRM_TEST_PROFILE=monturita python3 -m unittest -v \
  test_profile_contract.ProfileContractTests.test_dir_polarity_matches_declared

# Full Monturita host suite.
make -C test/host PROFILE=monturita test

# Full three-profile host regression suite.
make -C test/host test-all
```

No production change was made. E449 is recorded as root-cause-confirmed and
test-correction-implemented, pending owner validation; ASTRO01.7.1 remains open.
