# PROTO01_COMMON — shared wire protocol rules (normative)

**Status:** finalized common contract. This document is the single normative
source for the rules shared by every PROTO01 device (MOUNT, EAF, FAN, AMB). The
device specifications (`PROTO01_SPECIFICATION.md` in each firmware repo)
reference it and define only their device-specific command catalog, enums,
domain result codes, domain semantics, flashing and tests. Discrepancies between
this contract and the actual firmware/gateway implementation are reported in the
device specs and the audit trail, never folded back into these rules to match a
defect.

**Scope.** Framing and grammar, handshake, device identity, request identity and
idempotency, maximum line size, parser, numeric precision, session lifecycle,
gateway transport, and the common result codes `0–4`. Everything else is
device-specific.

---

## 1. Unified message grammar

Every message is a single line of comma-separated fields terminated by LF. There
is **no success boolean**; `result` is the only status field.

Request:

```
<cmd>,<id>[,<field>...]\n
```

Response:

```
<cmd>,<id>,<result>[,<field>...]\n
```

- `cmd` — numeric command id (first field).
- `id` — `u32` request id echoed back (`0` is allowed and disables idempotency;
  the gateway assigns ids `1..n` monotonically).
- `result` — the only status field. `0` = success; any nonzero value is a stable
  numeric error code.
- On success the command's fixed success fields follow in order; on failure the
  fixed failure fields follow (usually none). No human-readable error text is
  transmitted.

Every command has an exact, fixed request and response arity (defined by the
device catalog).

---

## 2. Handshake

Command `0`. **Mandatory** before any other command, and repeated after every
connection, reconnection, or detected firmware reset.

Request:

```
0,<id>,<client_proto>\n
```

Compatible (`result=0`):

```
0,<id>,0,<proto>,<device_type>,<device_id>,<firmware_version>,<boot_id>\n
```

Incompatible (`result=3`):

```
0,<id>,3,<proto>\n
```

- `proto` — uint wire protocol version, defined by each device contract (the
  mount is `2`), compared for exact equality only (no ranges, no negotiation).
- `device_type` — uint from the common enumeration (§3): `0` mount, `1` accessory.
- `device_id` — string identity (§3).
- `firmware_version` — string; a **build value**, not a protocol constant (only
  `proto` is the fixed wire-protocol version).
- `boot_id` — **decimal uint32**, same representation everywhere (§3).

The gateway must not announce `Connected` until it has seen `result=0`, `proto`
equal to its own, and the expected `device_type`/`device_id`.

### 2.1 Handshake authorization

Authorization (`handshake_done`) is **revoked — without clearing the idempotency
cache — on every failed or identifiable malformed handshake**:

- a bad-arity/bad-parse handshake;
- an incompatible version;
- a handshake whose id is unrecoverable;
- a cached-id collision on HANDSHAKE;
- a framing-failed line whose `cmd` is recoverable as HANDSHAKE (§6.1);
- **an incomplete line abandoned by the idle timeout whose buffered prefix is
  identifiable as a malformed HANDSHAKE** (§6.1).

The incomplete-line timeout **response policy** (no response is emitted for an
abandoned line) is separate from the **authorization policy** (revoke when the
abandoned prefix is an identifiable HANDSHAKE): the timeout always sends nothing,
but it still revokes when the prefix identifies a HANDSHAKE.

The cache is cleared only on actual session teardown (disconnect/reconnect) or
reboot — never on a failed/malformed handshake and never on a timeout.

---

## 3. Device identity

| Field | Type | Bound / value |
|---|---|---|
| `device_type` | uint | `0` MOUNT, `1` ACCESSORY |
| `device_id` | text | ≤ 16 decoded bytes |
| `firmware_version` | text | ≤ 32 decoded bytes |
| `name` | text | ≤ 16 decoded bytes |

- `device_type` discriminates the device family; `device_id` discriminates the
  specific device within the family (`nrm-ha`/`bft`/`monturita` for the mount,
  `eaf`/`fan`/`amb` for accessories).
- **`boot_id` lifetime:** a per-boot random `u32`, drawn once at boot, stable for
  the duration of that boot, and regenerated on every reset. It is decimal on the
  wire, the same representation in HANDSHAKE and STATE. A changed `boot_id` means
  a restart.

---

## 4. Request identity and idempotency

- The gateway uses nonzero increasing uint32 IDs, including HANDSHAKE. One
  request in flight. Reconnect before wrap.
- Each device keeps a **bounded idempotency cache** keyed by id within a session.
  For every admitted write command it records the command id, the exact argument
  tuple and the **complete response** (result and any success fields). The cache
  bound is device-specific; it is an implementation detail, not a wire contract.
- ID `0` bypasses the cache entirely.

**Lookup and collision precedence (every incoming command):**

1. **Global cross-command collision** — for *all* commands, including uncached
   reads: if `id` is cached under a **different** command, answer
   `INVALID_REQUEST` (1), no execution.
2. **Cached write commands** (the device's side-effecting commands; the set is
   defined by the device catalog), after arity/grammar parsing and **before
   range validation and the domain call**:
   - `id` cached with the **same** `(cmd, args)` → **replay the recorded complete
     response** (result and any success fields) without re-executing and without
     re-running range/domain validation.
   - `id` cached with the same `cmd` but **different** `args` → `INVALID_REQUEST`
     (1), no execution — **this collision takes precedence over static argument
     range validation**, so a cached id re-sent with different arguments answers
     `INVALID_REQUEST` even if the new arguments are also out of range.
   - otherwise → execute the domain call, then record the complete response.
3. **Rejected actions are cached:** a domain rejection (after admission) is
   recorded, so a retry replays it instead of re-attempting. Parse/grammar/range
   rejections happen before admission and are **not** cached (no side effect).

**Argument equality is exact and typed, never hash-only:** arguments are compared
field-by-field in their native type (int64/u32/…; floats bitwise), so two
argument tuples are equal only when every field is exactly equal.

**Handshake authorization is a precondition for every non-handshake command,**
including cached replays: the `handshake_done` gate is checked before the cache
is consulted, so a non-handshake command that arrives without a valid session
answers `HANDSHAKE_REQUIRED` (2), never a cached replay.

**Never automatically retry a side-effect operation after an ambiguous outcome**
(timeout, reconnect, reboot): the outcome may be unknown, so the gateway
re-establishes communication and queries state; it does not re-issue the
operation — with the same id or a new one. Idempotency replay is a firmware-side
guard for a request that is genuinely replayed on the wire, not a gateway retry
strategy.

The cache is cleared only on actual session teardown (disconnect/reconnect) or
reboot — not on a repeated successful handshake, not on a failed handshake, and
not on a timeout.

---

## 5. Maximum line size

`PROTO_MAX_LINE = 512` payload bytes, excluding the terminating LF, an optional
CR, and the terminating NUL. The same cap applies to both directions. The writer
refuses to emit a truncated line (overflow → refuse to send); a partial response
is never emitted.

Text fields are bounded by their **decoded** length (§3) and enforced by the
encoder and the decoder; the decoder must accept **up to** the bound.

---

## 6. Parser

### 6.1 Framing

- A line ends with LF; `\r` immediately before `\n` (CRLF) is discarded; any
  other `\r` is a framing error.
- An embedded NUL byte is a framing error.
- A line longer than `PROTO_MAX_LINE` is rejected: the buffered prefix is
  delivered marked-invalid (for correlation) and the remainder is discarded up to
  the next LF.
- Lines are assembled **incrementally across CDC reads** (a read is never a
  message boundary); multiple lines in one read are drained in order.
- **Incomplete-line timeout.** A partial line idle past `PROTO_RX_STUCK_US` (1 s)
  is **abandoned** — its continuation bytes are discarded until the next LF or an
  actual session reset — and emits **no response**. Separately, if the abandoned
  prefix is identifiable as a malformed HANDSHAKE, authorization is revoked
  (§2.1). The abandonment is inspected lazily (only when new bytes arrive), which
  satisfies the discard contract without a dedicated timer.

**Error correlation.** A field is *complete and delimited* when terminated by LF
(a valid line) or by a comma. For a framing-failed line (NUL/bad CR/over-long)
the buffered prefix is truncated with no LF, so `cmd` is recoverable only when a
comma follows it (≥ 2 fields) and `id` only when a comma follows `id` (≥ 3
fields); otherwise the uncorrelated sentinel `0,0,1` is emitted. A framing-failed
line whose `cmd` is recoverable as HANDSHAKE revokes handshake authorization
(§2.1).

```
# valid line — LF terminates id (complete and delimited):
2,7\n                       →  2,7,0,…
# truncated prefix (framing-failed) — cmd delimited, id NOT delimited:
"13,7<NUL>"                 →  0,0,1      (id not followed by a comma → uncorrelated)
# truncated prefix — cmd and id both delimited:
"13,7,<NUL>"                →  13,7,1
```

### 6.2 Numeric grammar

| Kind | Fields (examples) | Grammar |
|---|---|---|
| uint32 | `id`, `boot_id`, `proto`, `device_type`, `flags`, `microsteps`, `max_speed_hz`, `max_travel_steps`, `duration_ms`, `config_rev` | `[0-9]+`; no sign/decimal/exponent; leading zeros permitted; `strtoul`, full consumption, `ERANGE`, width check |
| uint64 | `uptime_ms` | `strtoull`, same rules |
| int32 | `elevation` | `strtol`, full consumption, `ERANGE`, width check |
| int64 | steps/counters (`counter_steps`, `delta_steps`, `expected_counter`, `ra_steps`, `dec_steps`, `reference_position`, `min_counter`, `max_counter`) | `-?[0-9]+`; `strtoll`, full consumption, `ERANGE`, width check; `INT64_MIN` is valid (not a parse error) |
| float | mount angles/speeds/rates/gear/full-step/limits | `-?[0-9]+(\.[0-9]+)?`; no `+`, no exponent; `strtof`, full consumption, `ERANGE`, `isfinite` |

- **Float full consumption:** the entire field must be consumed by the parse (no
  trailing garbage); the grammar rejects `+`, exponent, `.5`, `1.`, whitespace and
  `nan`/`inf`.
- **Locale independence:** the decimal separator is always `.`; parsing and
  serialization do not depend on the C locale.
- **Allocation-free C parsing:** parsing uses fixed static buffers (bounded by
  `PROTO_CSV_MAX_NUM`), never the heap.
- **Enum** is an integer within the enum's range; out of range is
  `INVALID_REQUEST`, **except** device-specific enum error exceptions (e.g. the
  mount's invalid-axis → `INVALID_AXIS`), which each device spec declares.
- **Boolean** is exactly `0` or `1`; any other value is `INVALID_REQUEST`.
- **Empty field** (leading/trailing/doubled comma → zero-length) is preserved by
  the splitter and its legality is decided by the command schema; the mount
  rejects empty mandatory fields.
- **Maximum numeric field length:** a field is rejected only when it is longer
  than 24 bytes (`PROTO_CSV_MAX_NUM = 24` inclusive).

Validation order per command: field count, then each field's grammar, then the
cache admission (for cached commands), then its range, then the domain call. A
failure stops parsing with no partial side effect.

### 6.3 Percent-encoding (text fields only)

Symmetric reserved set:

- Reserved escapes are `%2C` (`,`) and `%25` (`%`) — the only characters that
  require escaping in a text field. `%0A` (LF) and `%0D` (CR) are grammatically
  recognized but decode to control bytes and are rejected by the control-byte
  restriction below (no current text field permits CR/LF), so they never
  round-trip. Any **other** escape, including `%00`, is `INVALID_REQUEST`.
- Text is percent-decoded once into a buffer sized to the field's decoded bound;
  the decoded length must not exceed that bound (a decoder that rejects the
  bound-th byte — accepting only `bound−1` — is a defect).
- **Strict UTF-8** (RFC 3629): overlong encodings, surrogates and code points
  above U+10FFFF are rejected.
- **Control characters:** raw and percent-decoded C0 bytes (`0x00–0x1F`) and DEL
  (`0x7F`) are rejected; NUL is rejected at framing.

The encoder escapes exactly `,` and `%` (and rejects control bytes before
escaping), so encoding and decoding are symmetric over the reserved set.

**Identical wire validation:** the C firmware parser and the Go gateway client
enforce the same grammar, bounds and escape set, so a value accepted by one is
accepted by the other.

### 6.4 Serialization and transmission (checked)

- The response writer sets an `overflow` flag on truncation; an over-long
  response is **refused whole**, never partially emitted.
- A line longer than `PROTO_MAX_LINE` is refused before send. TX appends only LF
  (never CR).
- **USB transmission failure:** a failed queue is logged, and a partially-queued
  frame desynchronizes the stream; further sends are refused until a host
  reconnect clears the FIFO and the partial bytes. **This is not a promise of
  physical transmission atomicity** — a full line may still be lost in transit —
  only that a detected partial/refused write never emits a corrupt half-line and
  always requires a reconnect to recover.
- A `Write` that returns `n < len` with `err == nil` is a transport failure, never
  silently accepted.

---

## 7. Numeric precision

Int64 counters/steps are transmitted exactly (`"%lld"`). Device-specific angles
and rates, where present, are floats with a fixed decimal count declared by the
device spec. `boot_id` is a decimal uint32; `uptime_ms` (where present) a decimal
uint64. Serialization is a wire-formatting choice, distinct from internal float
precision and physical accuracy.

---

## 8. Session lifecycle and recovery

The firmware keeps a per-session `handshake_done` flag, cleared when the USB link
drops (DTR deassert). The gateway opens the port and sends `HANDSHAKE` first.

- **Disconnect (DTR deassert)** — full teardown: clear the idempotency ring, drop
  any partial line, set `handshake_done=false`, discard a queued unsent response.
  The gateway drops pending correlation and releases the port.
- **Reconnect (DTR assert)** — reset the line parser and clear the TX FIFO before
  the new session's first byte; `handshake_done` stays false until a fresh
  handshake succeeds.
- **Failed/incompatible/malformed handshake** — revoke authorization only; the
  cache survives (§2.1).
- **Reconnect without handshake** — a non-handshake command before a successful
  handshake answers `HANDSHAKE_REQUIRED` (2).
- **Firmware reset** — all RAM state cleared; the gateway detects the new
  `boot_id` and invalidates stale state.
- **Stale responses** — a response whose id is unknown or already satisfied is
  dropped; correlation is keyed on both `cmd` and `id`.
- **Gateway invalidation** — the gateway invalidates its session on
  `HANDSHAKE_REQUIRED`, on disconnect, or on a changed `boot_id`, and requires a
  fresh handshake before restoring operational connectivity.

### 8.1 Teardown during an in-flight handler

Session teardown must not let an old-session response or cache entry contaminate
a new session:

- A response produced by a handler that is still executing when the link drops is
  dropped (the transport is down; on reconnect the TX FIFO is cleared).
- A cache entry recorded after teardown must not survive: the record path and the
  teardown path must be serialized by the **existing** cache lock (or an
  equivalent session-generation check), so an entry is either recorded before
  teardown (and cleared) or not recorded at all.

The implementation must reuse the existing synchronization (the cache spinlock
and the single RX task); no new task or lock is introduced.

---

## 9. Gateway transport requirements

The gateway transport is device-agnostic and must satisfy:

- **One request in flight** — a single outstanding request at a time; concurrent
  callers are serialised with correct id allocation.
- **Correlation keyed on both `cmd` and `id`** — a response whose `id` matches but
  whose `cmd` differs is never delivered to that request.
- **Nonblocking duplicate-response discard** — a second response for an
  already-satisfied request is dropped without blocking the reader; a response
  for an unknown or completed id is discarded.
- **Distinct transport errors** — timeout, context cancellation, disconnect, and
  blocked-write interruption surface as separate transport errors, never as a
  fabricated device response.
- **Checked short writes** — a `Write` returning `n < len` with `err == nil` is a
  transport failure.
- **Cancellation** — a request honours context cancellation and unblocks its
  waiter.
- **Valid-session connectivity** — physical port open ≠ a valid protocol session ≠
  Alpaca `Connected`; `Connected` requires a successful handshake (valid version,
  `device_type`, `device_id`) and is revoked on `HANDSHAKE_REQUIRED`, disconnect,
  or a changed `boot_id`.

---

## 10. Common result codes

`0` = success. All nonzero values are stable and are mapped to Alpaca errors and
human-readable messages **in the gateway**; no human-readable text is transmitted.

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | success |
| 1 | INVALID_REQUEST | malformed line, wrong arity, non-numeric field, overflow, non-finite, unknown command, unknown enum value, embedded NUL, malformed percent-escape |
| 2 | HANDSHAKE_REQUIRED | a non-handshake command arrived before a successful handshake |
| 3 | INCOMPATIBLE_PROTOCOL | handshake version mismatch |
| 4 | INTERNAL | internal failure (e.g. reboot/bootloader timer create/start failed) |

Codes `5–9` and `24–29` are unassigned. Codes `10–23` and `30+` are device-domain
codes defined by each device specification (§11).

**Unrecoverable `cmd`/`id`.** When both are complete and delimited, a bad line
answers `<cmd>,<id>,1`. When either cannot be recovered, answer the uncorrelated
sentinel `0,0,1`; the gateway discards `id=0` responses as protocol errors.

---

## 11. Global allocation registry

Authoritative numbering for the whole PROTO01 family. Existing assignments are
preserved; new ids/codes are allocated here first.

### 11.1 Command ids

| ID | Command | Devices |
|---|---|---|
| 0 | HANDSHAKE | all |
| 1 | CAPABILITIES | all |
| 2 | STATE | all |
| 3 | CONFIG_GET | mount |
| 4 | CONFIG_SITE | mount |
| 5 | CONFIG_GUIDE | mount |
| 6 | CONFIG_UTC | mount |
| 7 | TRACKING | mount |
| 8 | MOVE_AXIS | mount |
| 9 | MOVE_AXIS_BOTH | mount |
| 10 | STOP | mount, eaf |
| 11 | GOTO | mount |
| 12 | GUIDE | mount |
| 13 | HOME | mount |
| 14 | PARK | mount |
| 15 | UNPARK | mount |
| 16 | SYNC | mount |
| 17 | RESET | mount, eaf |
| 18 | MOVE | mount, eaf |
| 19 | LIMITS | mount |
| 20 | QUERY_SIDE | mount |
| 21 | ENABLE | eaf |
| 22 | BOOTLOADER | eaf |

### 11.2 Result codes

| Code | Name | Scope |
|---|---|---|
| 0 | OK | common |
| 1 | INVALID_REQUEST | common |
| 2 | HANDSHAKE_REQUIRED | common |
| 3 | INCOMPATIBLE_PROTOCOL | common |
| 4 | INTERNAL | common |
| 5–9 | — | unassigned |
| 10 | TIME_NOT_SYNCED | mount |
| 11 | TARGET_UNREACHABLE | mount |
| 12 | MERIDIAN_FLIP_UNSUPPORTED | mount |
| 13 | ERROR_STATE | mount, eaf |
| 14 | NOT_READY | mount |
| 15 | GUIDE_RATE_ZERO | mount |
| 16 | DURATION_OUT_OF_RANGE | mount |
| 17 | DEGREES_ZERO | mount |
| 18 | OUT_OF_RANGE | mount, eaf |
| 19 | PARKED | mount |
| 20 | BUSY | mount, eaf |
| 21 | INVALID_AXIS | mount |
| 22 | SYNC_UNSUPPORTED | mount |
| 23 | GUIDE_RATE_TOO_HIGH | mount |
| 24–29 | — | unassigned |
| 30 | DISABLED | eaf |
| 31 | COUNTER_CHANGED | eaf |

---

## 12. Common conformance tests (mandatory)

Every PROTO01 device must pass these common conformance cases (the shared parser
and the gateway transport); device specs retain their own functional tests.

- **Framing** — LF/CRLF/CR, embedded NUL, over-long line, incremental assembly, a
  read that is not a message boundary, several lines per read, recovery after an
  invalid line, incomplete-line timeout abandon (no response), truncated-prefix
  correlation (`0,0,1` and the delimited cases in §6.1).
- **Parsing** — every numeric width (u32/u64/i32/i64/float), full consumption,
  overflow, `INT64_MIN`, boolean `0`/`1`, empty-field rejection, the 24-byte
  inclusive bound, the decoded-text bound, percent-encoding (the four escapes,
  `%00`, over-long, non-UTF-8, control bytes), locale independence.
- **Handshake** — success, `INCOMPATIBLE_PROTOCOL` (+ reported `proto`), wrong
  `device_type`/`device_id`, bad arity, unrecoverable id, malformed-handshake
  authorization revocation with the cache surviving, timeout-abandoned
  HANDSHAKE authorization revocation.
- **Cache** — identical replay (incl. a cached rejection), cross-command
  collision, same-command different-args collision (precedence over range
  validation), exact typed-arg equality (no hash), id `0` bypass, cache survives
  a failed handshake, cleared on teardown.
- **Session recovery** — `HANDSHAKE_REQUIRED` before handshake, disconnect,
  reconnect (fresh handshake), `boot_id` restart detection, stale-response
  discard, teardown during an in-flight handler (no cross-session contamination).
- **Transport** — one outstanding request, concurrent-caller serialization,
  nonblocking duplicate discard, distinct transport errors, checked short write,
  cancellation, valid-session connectivity.
