# PERF01 — Shared state cache (contract)

**Status:** canonical normative contract for the PERF01 initiative. Applies to the
combined product: all four firmware device types (MOUNT, EAF, FAN, AMB) and the Go
gateway (`mount_panel`). The gateway design and implementation are documented in
[`mount_panel/docs/audit/PERF01_DESIGN.md`](https://github.com/nmarsollier/mount_panel/blob/main/docs/audit/PERF01_DESIGN.md) and
`mount_panel/internal/statecache`; this document states only the shared
requirements, not the Go implementation.

**Derived from:** the historical roadmap PERF01 stage (§14 of the now-historical
`Plan_Global_Mount_Firmware.md`, preserved at
[`docs/audit/Plan_Global_Mount_Firmware.md`](../audit/Plan_Global_Mount_Firmware.md)).

## Scope and sequencing

A shared state snapshot cache for every connected device, in `mount_panel`,
scheduled **after the closure of PROTO01 and before MA06**. It reduces redundant
CDC reads so concurrent/high-frequency consumers share one round-trip per freshness
window. The firmware remains the authority over deterministic motion and physical
safety.

## Normative requirements

1. **Per-device, per-session shared snapshots.** One state snapshot per device,
   owned by the session.
2. **Default 800 ms freshness.** A default snapshot freshness TTL of **800 ms**.
3. **Consumer-specific freshness.** The maximum acceptable snapshot age is defined
   by each consumer.
4. **Explicit fresh acquisition.** A consumer may request an explicitly fresh
   acquisition when required.
5. **Monotonic acquisition timestamp.** The acquisition timestamp is **monotonic**.
6. **Concurrent refresh coalescing.** Concurrent refreshes coalesce into a single
   CDC request.
7. **Mutation invalidation.** Invalidate after a command that mutates state.
8. **Ambiguous-result invalidation.** Invalidate after an ambiguous command result.
9. **Session / disconnect / reboot invalidation.** Invalidate on session loss,
   disconnect, or firmware restart.
10. **Obsolete in-flight result rejection.** Prevent an obsolete in-flight response
    from repopulating an invalidated cache.
11. **AMB `STATE_VIBRATION` read-and-reset.** Preserve the read-and-reset semantics
    of AMB `STATE_VIBRATION`.
12. **Traffic and latency measurement.** Measure CDC traffic and latency before and
    after the implementation.
13. **External Alpaca and Web contracts.** Preserve the external Alpaca and Web
    contracts.

## Default-policy note

The 800 ms TTL is a **default policy, not a universal restriction**. Future
consumers of External Tracking (MA08) and satellite/ISS tracking (AST05) must be
able to request telemetry at the freshness appropriate to their control
requirements. The firmware remains responsible for deterministic motion execution
and physical safety.

## Status dimensions

- **Requirements:** normative (above).
- **Implemented behaviour:** PERF01 is implemented in the gateway
  (`mount_panel/internal/statecache`), satisfying the requirements above for the
  MOUNT/EAF/FAN/AMB device clients; see `mount_panel/docs/audit/PERF01_DESIGN.md` for the
  design, consumer audit, freshness matrix and invalidation matrix.
- **Validation evidence:** PERF01 cache/session regression harness (coalescing,
  freshness, selective invalidation, obsolete-session isolation, terminal closure);
  see the gateway test suite and the ASTRO01 audit K.3.65–K.3.66.
- **Deferred (not implemented; require justification and real measurements):**
  adaptive polling, position extrapolation, telemetry streaming, and transport
  prioritization.
