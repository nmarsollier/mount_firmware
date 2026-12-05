# PROTO01 — validation report (firmware + gateway)

Temporary report; consolidated into `PROTO01_SPECIFICATION.md` / `PROTO01_COMMON.md`
at stage close. Normative authority remains those documents.

## Stage status

- **PROTO01.4** — accepted by the owner. Hardware CDC validation passed for all
  three mount profiles (NRM-HA, BFT, Monturita). E220 resolved.
- **PROTO01.5** — end-to-end integration validation (this report). Objective is
  validating the existing implementation, not another protocol or motion refactor.
  No firmware, gateway motion, geometry, persistence or accessory changes; no
  commit; no flash.

## PROTO01.4 — owner acceptance (recorded)

Owner-confirmed. Hardware CDC validation passed for the three mount profiles:

- **NRM-HA** — passed.
- **BFT** — passed.
- **Monturita** — passed.

**E220 resolved** (residual JSON error-message assertions in the CDC suite, not
product defects): `test_got.py::test_goto_during_goto` and
`test_move_axis_continuous.py::test_goto_rejected_during_move_axis` were asserting
the old JSON error text `"Mount busy — try again"` against a mount that now returns
the numeric `BUSY` (20) code. Fixed by asserting `exc.value.code == RESULT_BUSY`.
The functional assertions are unchanged.

## Firmware (`~/Dev/mount_firmware`)

CSV protocol implementation, host protocol unit tests, CDC client migration.

- **Builds** (`idf.py -D MOUNT_PROFILE=<p> build`): `nrm_ha`, `bft`, `monturita`
  all `Project build complete`, no errors/warnings.
- **Protocol unit tests** (`make -C test test-proto`):
  - `test_proto` (C framing/parse/serialize/UTF-8/result-mapping/length): **153 checks, 0 failures**.
  - `test_dispatch` (C handshake/dispatch/idempotency/wire-contract/timeout/order): **66 checks, 0 failures**.
  - `client_checks.py` (Python client serialization/parsing/handshake, hardware-independent): **11 tests OK**.
- **CDC suite** (`test/proto/`): `python3 -m pytest --collect-only -q` → **222 tests collected**, no import/collection errors. Monturita hardware run: **202 passed, 2 failed, 18 skipped** (1824.64 s); build and flash successful.
- **Motion host harness** (`make -C test test-host`): 197 tests; passes 197/197 idle,
  intermittently 1–7 timing failures under CPU load (pre-existing real-time harness
  flakiness; motion sources untouched — observation, not addressed).
- **Domain error mapping**: verified complete (`test_proto.test_result_codes`).

### E220 — residual JSON error-message assertions (CDC)

The two Monturita failures were legacy human-readable error-message assertions in
the CDC suite, not product defects:

- `test_got.py::test_goto_during_goto`
- `test_move_axis_continuous.py::test_goto_rejected_during_move_axis`

Both asserted `exc.value.message == "Mount busy — try again"` (the old JSON error
text) against a mount that now returns the numeric `BUSY` (20) code. Fixed by
adding a numeric `code` to `DeviceError` and a `RESULT_BUSY = 20` constant in
`client.py`, and asserting `exc.value.code == RESULT_BUSY`. The subsequent
functional assertions (rejection without deferred execution, the original motion
is preserved) are unchanged. An audit of the remaining CDC suite found no other
human-readable error-message assertions.

Rerun only the two corrected tests:

```sh
cd ~/Dev/mount_firmware/test/proto
python3 -m pytest -q test_got.py::test_goto_during_goto \
  test_move_axis_continuous.py::test_goto_rejected_during_move_axis
```

No firmware, gateway, motion or tolerance changes.

## Gateway (`~/Dev/mount_panel`)

PROTO01.3 CSV migration: `internal/proto/csv.go` (CSV line framing + `(cmd,id)`
correlation), `internal/mountproto/` (command catalog, result codes, handshake,
typed requests/responses, config read-modify-write), `internal/mount/` (session
lifecycle, `meridianFlip` bool, dynamic `microsteps`), `internal/alpaca_mount/`
(AxisRates `[0, move_max]`, E163). E159 (non-blocking duplicate dispatch),
E160 (transport errors as Go errors), E161 (short-write detection), E162
(handshake-gated session) fixed in the transport.

- **Build**: `go build ./...` — OK.
- **Unit tests**: `go test ./internal/...` — all packages `ok`.
- **Race detector**: `go test -race ./internal/...` — all packages `ok`, no races.
- **Accessory regression**: `internal/eafproto` tests pass unchanged (EAF/FAN/AMB
  JSON protocols preserved).
- **New tests** (`internal/proto/csv_test.go`, `internal/mountproto/csv_test.go`):
  CSV line framing (fragment/CRLF/over-long/NUL), `(cmd,id)` correlation, duplicate
  response non-blocking (E159), short write (E161), transport-error separation
  (E160); handshake identity/incompatible/arity/device; the exact request line for
  every single-request command, the config read-modify-write sequences, and the
  capabilities/state/query_side response parsing; numeric result-code mapping.

### Review corrections (E192–E217)

Resolved in `~/Dev/mount_panel` (gateway) and the two normative documents:

- **E198** — strict response parsing (`internal/mountproto/parse.go`): numeric
  grammar (no `+`/exponent/`.5`/`1.`/NaN/Inf), the inclusive 24-byte numeric
  width bound, booleans `0`/`1`, enum values, and field-specific ranges:
  RA/LST ∈ [0,24), DEC ∈ [-90,90], coordinates ∈ [-90,90]/[-180,180], guide
  rates ∈ [0,1], microsteps ∈ {2,4,8,16,32,64,128} (the supported TMC2209
  resolutions), non-negative speeds/accel/decel and positive gear_ratio/
  full_step_deg. No profile-specific mechanical parameter is hardcoded.
  Elevation is a signed **int32** on parse and serialize; an int64-range
  elevation is rejected.
- **E199** — exact response arity for every command and result code, unknown
  result codes rejected, and configuration write **payloads** validated
  (CONFIG_SITE/GUIDE `config_rev` uint32, CONFIG_UTC a real UTC date/time in the
  exact `YYYY-MM-DDTHH:MM:SSZ` format). After `time.Parse`, the canonical form is
  re-serialised and compared byte-for-byte, so fractional seconds and any other
  non-canonical representation are rejected. QUERY_SIDE success permits only
  east/west, never `unknown`.
- **E200** — complete handshake validation and a strict inbound percent decoder
  (`decodeText`): reserved escapes `%2C`/`%25`, `%0A`/`%0D` decode to rejected
  control bytes, any other escape invalid; decoded bound, strict UTF-8, control
  bytes and non-emptiness enforced. Applied to handshake `device_id`/
  `firmware_version`, capabilities `name` and config `utc`.
- **E201** — session invalidation is consistent across disconnect,
  HANDSHAKE_REQUIRED and changed `boot_id` (no zero sentinel): all paths clear the
  same session-owned transient state (target, manual UTC, movement) and revoke
  the logical Alpaca link. A changed `boot_id` returns an error to the consumer
  (not a stale-successful snapshot). An obsolete client no longer clears the
  current session's state, and `fetchState` verifies the client still owns the
  session before touching boot identity, so a delayed STATE response cannot
  affect a newer session.
- **E202** — mount command/response audit events restored with typed details
  (`internal/mountproto/audit.go`), adapted to CSV without changing the external
  audit contract.
- **E203** — outgoing fields validated before transmission: 24-byte numeric,
  512-byte payload, control-byte/UTF-8 text and delimiter safety.
- **E204** — `goto`/`move` `speed` and `stop` `scope` are no longer defaulted
  into motion commands; only documented defaults are preserved.
- **E205** — the write itself is interruptible by timeout and context
  cancellation (not just the response wait), reusing the existing `Close`
  mechanism; an ambiguous motion outcome is never auto-retried.
- **E206** — repeated and stray CR framing sequences rejected.
- **E207** — every recoverably-correlated malformed response is surfaced as a
  protocol error, including missing result fields and framing-invalid
  (NUL/CR/over-long) prefixes; never misclassified as a timeout.
- **E208** — request id wraparound fails the session (ids never reused).
- **E212** — Alpaca error semantics distinguish four causes: local argument
  validation → `ErrInvalidValue`, malformed protocol responses
  (`*mountproto.ProtocolError`) → `ErrInvalidOperation`, domain results
  (state errors → `ErrInvalidOperation`, sync/flip → `ErrNotImplemented`,
  HANDSHAKE_REQUIRED → `ErrNotConnected`), and connection failures →
  `ErrNotConnected`. Request formatting/validation failures (`f64`, `i32s`,
  `numField`, `textField`) are classified as INVALID_REQUEST, never
  not-connected; `textField` reuses the inbound text validator and rejects empty
  mandatory fields.
- **E213** — `.DS_Store` removed from tracking and added to `.gitignore`.
- **E214** — request ids allocated inside the serialized lifecycle
  (`RoundTripAudited`), so concurrent callers transmit strictly increasing ids;
  audit correlation preserved without a new queue or mutex.
- **E215** — outgoing framing safety at the CSV transport boundary: raw
  delimiter, CR, LF or NUL inside an encoded field is rejected.
- **E218** — the common 24-byte numeric limit is applied to the CSV command,
  request id and result header fields, including over-long leading-zero fields.

Documentation consistency:

- **E216** — idempotency defined as replay of the complete response; the
  bounded cache bound and entry representation are device-specific, not
  prescribed by the common contract.
- **E217** — device_type is the common enumeration `0` mount, `1` accessory
  everywhere (the contradictory "1 reserved" text removed from both the mount
  spec §6.1 and the common spec §2).
- **E219** — the concurrent configuration test is stateful: concurrent updates
  to different site fields and different guide-rate fields are all preserved,
  and each successful write increments `config_rev`.

**New tests** (reusing `scriptedPort`/`fakePort`/`requestPort`, no new framework):

- `internal/proto/csv_test.go` — repeated/stray CR, cancellation-before-write,
  blocked-write timeout/cancellation (automatic interruption), id wraparound,
  wrong-command/wrong-id-before-valid correlation, correlated truncated and
  framing-invalid responses, simulated JSON+CSV client coexistence, 24-byte
  header-field boundaries (E218).
- `internal/mountproto/parse_test.go` — strict float/int/uint grammar, 24-byte
  bound, inbound text decoding, field ranges (RA/LST/DEC/microsteps/lat/lon/
  guide-rate/elevation/gear-ratio/speeds), UTC date/time semantics (E199),
  malformed telemetry.
- `internal/mountproto/csv_test.go` — handshake incompatible-payload arity/proto,
  `device_type`, `boot_id`, bounded `firmware_version`, both-version reporting,
  config-write payload validation, fresh-handshake recovery.
- `internal/mountproto/query_test.go` — QUERY_SIDE regression (east/west,
  unreachable, not-synced, malformed, unknown-side, request frame).
- `internal/mount/session_test.go` — HANDSHAKE_REQUIRED and boot_id-restart
  invalidation, logical-connectivity revocation, transient-state clearing, the
  obsolete-client no-op guard, `MoveAxisMax` from `move_max`.
- `internal/mountproto/concurrent_test.go` — concurrent site+guide
  read-modify-write serialisation, monotonic transmitted ids, and the stateful
  all-changes-preserved test (E219).
- `internal/alpaca_mount/errors_test.go` — numeric result → Alpaca error mapping
  (invalid value / invalid operation / not implemented / not connected), and the
  protocol-error mapping (E212).
- `internal/mountproto/audit_test.go` — audit typed details (E202).

**Verification** (exact commands, all green):

```
cd ~/Dev/mount_panel
go test ./...                       # all packages ok
go test -race ./internal/...        # all packages ok, no races
go build ./...                      # OK
```

Platform: macOS (darwin). No firmware motion/geometry/persistence changes; no
accessory migration; no commit; no flash.

## PROTO01.5 — integration suite audit (gateway)

Audit of `mount_panel/test/alpaca` against the approved PROTO01, REF02 and MA05
contracts. The suite is a faithful port of the firmware pytest suite and is gated
behind the `integration` build tag (104 test functions; several are `t.Skip`'d
because they need firmware debug REST endpoints or physical axis reads that the
Alpaca bridge does not expose).

### Review corrections (E221–E227)

- **E221 — `TestGotoDuringGoto` (`got_test.go`).** Updated to expect the approved
  BUSY rejection of a second GOTO during the first, mapped to Alpaca
  InvalidOperation (1035); verifies the original GOTO still completes at its
  destination and the rejected GOTO is never deferred.
- **E222 — `TestStopCancelsQueuedGoto` → `TestStopAfterRejectedGoto`
  (`stp_test.go`).** There is no pending-GOTO queue under the approved motion
  contract. The test now verifies the second GOTO is rejected (BUSY → 1035),
  AbortSlew stops the first, and no deferred movement reappears afterwards.
- **E223 — `TestAxisRatesAdvertiseMoveAxisMax` (`man_test.go`).** Asserts the exact
  approved range `[0, 2.0]` for both axes (not merely `Maximum > 1.1`), and checks
  that `Minimum`/`Maximum` are numeric fields.
- **E224 — `TestMoveAxisRejectsOutOfRangeRate` (`man_test.go`).** Asserts Alpaca
  InvalidValue (1025), not just a non-zero error, and adds
  `TestMoveAxisRejectsOutOfRangeDuringSession`: a rejected setpoint during an
  existing MoveAxis session does not cancel the accepted movement.
- **E225 — `setup_test.go` client.** Complete strict Alpaca envelope validation:
  the read error is surfaced; `ErrorNumber` must be a finite, integral int32-range
  number (range checked before integer conversion), `ErrorMessage` must be a
  string, `ClientTransactionID`/`ServerTransactionID` must be well-formed uint32,
  and an Alpaca business response must carry HTTP 200. The intentionally tested
  raw-socket HTTP error paths (e.g. `TestWrongMethodAndRoute`) bypass this client
  and are preserved.
- **E227 — `TestPulseGuideDuringGoto` (`got_guide_test.go`).** The response is no
  longer ignored: a PulseGuide during an in-flight slew is asserted to be rejected
  as InvalidOperation (1035, NOT_READY), and the existing checks are preserved —
  the goto still completes at its destination and no pulse-guiding remains active.

Also corrected for obsolete assumptions (queued motion / clamped rates / legacy):

- `TestChangeRateWithoutRelease` (`man_test.go`) used a MoveAxis rate of 3.0 deg/s
  (beyond `MOTORS_MOVE_AXIS_MAX_DPS` = 2.0, which must be rejected, never clamped);
  corrected to an in-range rate (1.5 deg/s).
- Stale "clamps" comment in `internal/mount/move_axis.go` corrected to "rejects";
  the "queues tracking commands" / "may be deferred" comments in the test helpers
  removed (no queue under the current contract).

### E228 — operational precondition (position_uncertain)

`TestMeridianCrossingGoto` failed on NRM-HA with `side = -1` (pierUnknown) instead
of east/west. Root cause traced and confirmed from the code: the mount's
`position_uncertain` flag was latched `true` (set only by `motors_update_power(false)`
on a TMC2209 power-probe failure; cleared only by `LIMITS set_home`), so the
gateway's correct SAFE-002 safeguard reported `pierUnknown`. This is an
**operational precondition failure**, not a CSV or `SideOfPier` translation defect.

Diagnostic improvements applied (gateway only — no firmware, protocol or motion
change):

- `mount.response` STATE audit details now record `position_uncertain`,
  `microsteps` and `guide_truncated` (events schema version 1 → 2). Reuses the
  already-decoded STATE fields; no additional CDC requests.
- A minimal integration-suite preflight (`test/alpaca/preflight_test.go`,
  `TestMain`) aborts validation with a clear diagnostic when a German equatorial
  mount reports `SideOfPier == pierUnknown`. The diagnostic describes this as an
  **inference** (the only thing that produces pierUnknown on a German mount is
  the position-uncertainty safeguard), not a direct read of `position_uncertain`.
  It never issues SetHome, and no new public endpoint was introduced. The
  preflight does not run when the gateway is unreachable, and it cannot verify
  the reference when the mount is not yet connected; BFT (fork) reports
  pierUnknown by definition, so its reference requires **manual** validation.

Audit database: the schema version bump (1 → 2) follows the existing destructive
audit policy — on restart, a database whose `user_version` differs has its event
tables dropped and rebuilt (the audit log is not migrated), and no migration
framework was introduced.

Operational prerequisites for functional validation:

- Motor power available (12 V rail).
- A valid mechanical HOME reference (`position_uncertain=false`).
- Establish HOME with SetHome (UI "Set home" / `limits set_home`) before running;
  FindHome does **not** clear position uncertainty.
- Tests never execute SetHome automatically; re-establishing HOME is an explicit
  operator action.

**Status: pending** — direct STATE confirmation of `position_uncertain` and a
successful hardware retest across the three profiles. The preflight already
detected `position_uncertain=true` on the connected NRM-HA mount during this
session, consistent with the diagnosis.

### E229 — inconsistent SideOfPier representations (fixed)

`internal/mount/device_state.go` duplicated the pier-side derivation and bypassed
the position-uncertainty safeguard (`pierUnknown` only when `MeridianFlip` was
false, else `pierSideState` directly), and `internal/mount/status.go` derived the
Web UI pier-side label straight from the raw `s.PierSide`. Both are now routed
through the single `sideOfPier(s, m.MeridianFlip())` helper, so the Alpaca
`SideOfPier`, the Alpaca `DeviceState` endpoint and the Web UI `Status` all report
pierUnknown when the reference is uncertain. The raw firmware `pier_side` remains
in the `mount.response` audit record (diagnostic), unchanged.

Regression coverage added (`internal/mount/state_test.go`):
`TestDeviceStateSideOfPierSafeguard` and `TestStatusPierSideSafeguard`, each
covering German-east, German-west, German-uncertain and fork.

### E230 — invalid guide rate in TestProlongedMixedSession (fixed)

The test set `GuideRateDeclination = 0.5`, treating it as a sidereal-rate
multiplier. Alpaca guide rates are **deg/s** (gateway validates `[0,1]` deg/s and
passes them to `CONFIG_GUIDE` unchanged), so `0.5` was ≈119.7× sidereal. Corrected
to `0.001` deg/s, matching `TestSetGuideRates`. All subsequent mixed-session
assertions (goto preserves tracking, second-client observation, park/unpark, home)
are unchanged.

### Documented findings (not changed — owner decision / out of scope)

- **E226 — reconnect behaviour discrepancy (reported to the owner).** The mount
  model (`internal/mount/mount.go`) does **not** reconnect automatically: `watch`
  tears the link down on drop and the user re-connects from the UI. This
  contradicts the CLAUDE.md description ("auto-reconnect and hot-unplug
  detection"). No automatic reconnection was introduced — it is flagged for the
  owner to decide whether auto-reconnect is wanted as a new feature.
- **Hardcoded device name.** The gateway's Alpaca `Name`/`Description` and the
  `configureddevices`/discovery entries are static strings (`"BFT - MOUNT"`,
  `"BFT - EAF"`, `"BFT - AMB"`, `"BFT - FAN"`) rather than the profile `name`
  reported in CAPABILITIES. `TestDiscoverFromNewClient` asserts the same hardcoded
  strings, so it passes regardless of the connected profile, but does not verify
  identity correctness for NRM-HA/Monturita.
- **Profile-specific DEC-limit tests.** `TestGotoToExactDecLimit` (DEC=+60°) and
  `TestNinaCorrectAtDecLimit` (DEC=+58/+55) assume the NRM-HA/Monturita DEC
  operational limit of +150°; on BFT the DEC operational limit is +50°, so those
  two cases would fail on a BFT. `TestGotoBeyondDecLimitRejected` (DEC=+80°)
  rejects on all three profiles. The Alpaca interface does not expose the
  operational limits, so these cases cannot be made profile-aware without an
  out-of-band oracle.

### Hardware-independent results (executed, macOS/darwin)

```sh
cd ~/Dev/mount_panel
go test ./...                                   # all 7 packages ok
go test -race ./internal/...                    # all ok, no races
go build ./...                                  # OK
go test -tags integration ./test/alpaca -c      # OK (integration test binary compiles)
```

These are the executed results. They do **not** cover physical hardware (USB
disconnect/reconnect, firmware RESET, gateway restart, real motion). The
integration preflight (`TestMain`) was additionally exercised against the
connected NRM-HA mount and reported `position_uncertain=true` (see E228).

## Remaining (pending — require hardware / owner interaction)

- On-hardware CDC suite execution per profile (firmware) — owner.
- End-to-end CDC run between the new firmware and the new Go client — owner.
- Alpaca integration suite (`test/alpaca`) against each mount profile — owner.
- Physical USB disconnect/reconnect, firmware RESET + fresh handshake, gateway
  restart, audit events and Web UI — owner (manual checklist above).
- **E226** — owner decision on whether automatic reconnection is wanted (the
  gateway currently requires a manual re-connect; no auto-reconnect introduced).
- **E228** — pending direct STATE confirmation of `position_uncertain` and a
  successful hardware retest across the three profiles, after re-establishing
  HOME with SetHome (the preflight already confirmed the flag is latched on the
  connected NRM-HA mount).

## Owner commands (firmware, on hardware)

```sh
cd ~/Dev/mount_firmware
make -C test flash PORT=/dev/cu.usbserial-XXXX        # UART0 bridge, not usbmodem
make -C test test-cdc NRM_TEST_PROFILE=nrm_ha        # NRM-HA
make -C test test-cdc NRM_TEST_PROFILE=bft           # BFT
make -C test test-cdc NRM_TEST_PROFILE=monturita     # Monturita
make -C test test-cdc-all \
  SERIAL_NRM_HA=/dev/cu.usbmodemXXXX SERIAL_BFT=/dev/cu.usbmodemYYYY \
  SERIAL_MONTURITA=/dev/cu.usbmodemZZZZ
```

## Owner commands (gateway)

### Start mount_panel (with a profile flashed and the mount connected)

```sh
cd ~/Dev/mount_panel
make build && ./mount_panel   # Alpaca on http://localhost:11111 by default
```

Optional overrides: `PORT`, `ALPACA_HOST` (default `127.0.0.1`; use `0.0.0.0` to
expose on the network), `SERIAL_PORT` (pin the mount CDC port; empty = auto-detect).

### Hardware-independent unit suite (already executed, listed for reference)

```sh
cd ~/Dev/mount_panel
go test ./...                  # full unit suite (7 packages)
go test -race ./internal/...   # race detector
go build ./...
```

### Alpaca integration suite against each mount profile

```sh
cd ~/Dev/mount_panel
go test -tags integration -count=1 ./test/alpaca/...                # default localhost:11111
ALPACA_BASE=http://192.168.1.10:11111 \
  go test -tags integration -count=1 ./test/alpaca/...              # remote host
```

Run once per profile (NRM-HA, BFT, Monturita flashed + connected). Note the two
profile-sensitive cases documented above (`TestGotoToExactDecLimit`,
`TestNinaCorrectAtDecLimit` are NRM-HA/Monturita-specific).

### Execute a single failed test

```sh
cd ~/Dev/mount_panel
go test -tags integration -count=1 -v -run 'TestGotoDuringGoto' ./test/alpaca/
go test -tags integration -count=1 -v -run 'TestStopAfterRejectedGoto' ./test/alpaca/
go test -tags integration -count=1 -v -run 'TestMoveAxisRejectsOutOfRangeRate|TestMoveAxisRejectsOutOfRangeDuringSession' ./test/alpaca/
go test -tags integration -count=1 -v -run 'TestAxisRatesAdvertiseMoveAxisMax' ./test/alpaca/
```

### Focused physical retest (E228 / E229)

After re-establishing HOME with SetHome, re-run the pier-side tests that failed
on NRM-HA while `position_uncertain` was latched (and the DeviceState
consistency case fixed by E229):

```sh
cd ~/Dev/mount_panel
go test -tags integration -count=1 -v -run 'TestSideOfPierReport|TestMeridianCrossing|TestMeridianCrossingGoto|TestNinaCorrectAcrossMeridian|TestDeviceStateMatchesIndividual|TestGotoNearMeridian' ./test/alpaca/
```

The preflight (`TestMain`) runs first and aborts with the SetHome diagnostic if
the reference is still uncertain.

### Manual validation checklist (physical hardware)

- **USB disconnect/reconnect.** With `mount_panel` running and Alpaca
  `connected=true`, unplug the mount USB cable → confirm `connected` goes false.
  Re-plug → the gateway does **not** reconnect automatically (E226); re-connect
  from the UI and confirm `connected=true` again with a fresh CSV handshake and an
  unchanged `boot_id`.
- **Firmware reset.** Trigger a firmware RESET (RESET action or board reset) →
  confirm the gateway observes a changed `boot_id`, invalidates stale state, and
  re-handshakes on the next connect.
- **Gateway restart.** Stop and restart `mount_panel` while the mount stays
  connected → confirm a clean re-handshake on startup and a fresh
  `CAPABILITIES`/`STATE`/`CONFIG_GET` read.
- **Audit events.** After a command (e.g. a GOTO), confirm the `AlpacaCommand` and
  `AlpacaResponse` events are recorded with a shared correlation id, the numeric
  `ErrorNumber`, and the echoed `ClientTransactionID`/`ServerTransactionID`.
- **Web UI.** Open the Wails window and confirm the mount status, joystick
  MoveAxis (within the advertised `[0, 2.0]` range), tracking toggle, park/unpark,
  and the vibration/history panel behave as expected.

Gateway ↔ firmware integration validation (real hardware): after the owner flashes
a profile above, start the gateway against the connected mount and confirm the CSV
handshake, a `STATE`/`CAPABILITIES`/`CONFIG_GET` read, an `AxisRates`
`[0, move_max]` response, and a `DestinationSideOfPier` round trip. The Alpaca
integration suite (`test/alpaca`, build tag `integration`) remains the
authoritative end-to-end check on real hardware.
