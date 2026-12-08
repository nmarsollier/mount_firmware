# Mount serial protocol

The internal mount protocol is a positional CSV line protocol carried over USB
CDC-ACM — one message per LF-terminated line — replacing the earlier
length-prefixed JSON protocol.

The authoritative wire specification is
[`docs/specifications/PROTO01_SPECIFICATION.md`](../../docs/specifications/PROTO01_SPECIFICATION.md) (command
catalog, framing, parser, handshake, result codes, precision and line-size
budgets).  Do not duplicate it here; this file only points at it.
