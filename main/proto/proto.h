#pragma once

/*
 * Mount protocol — public entry point.
 *
 * The protocol is a positional CSV line protocol (one message per LF-terminated
 * line) carried over the USB CDC-ACM transport.  It exposes the mount as a
 * fixed catalog of numeric commands so a desktop application can translate them
 * into ASCOM Alpaca and a UI.  See docs/specifications/PROTO01_SPECIFICATION.md for the wire
 * contract.
 *
 * proto_init() must be called after usb_cdc_init(): it wires the CDC receive
 * stream to the line parser.
 */
void proto_init(void);
