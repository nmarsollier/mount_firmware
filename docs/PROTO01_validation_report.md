# PROTO01 — validation report (firmware + gateway)

Temporary report; consolidated into `PROTO01_SPECIFICATION.md` / `PROTO01_COMMON.md`
at stage close. Normative authority remains those documents.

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

## Remaining

- On-hardware CDC suite execution (firmware; owner commands below).
- End-to-end CDC run between the new firmware and the new Go client.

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

```sh
cd ~/Dev/mount_panel
go test ./...                 # full unit suite (7 packages)
go test -race ./internal/...  # race detector
go build ./...
```

Gateway ↔ firmware integration validation (real hardware, after the owner flashes
a profile above): start the gateway against the connected mount and confirm the
CSV handshake, a `STATE`/`CAPABILITIES`/`CONFIG_GET` read, an `AxisRates`
`[0, move_max]` response, and a `DestinationSideOfPier` round trip. The Alpaca
integration suite (`test/alpaca`, build tag `integration`) remains the
authoritative end-to-end check on real hardware.
