# D01, D07, D08, D31, D32, D34 — Ownership and wire surface

- **Decision:** Accepted (all).
- **Implementation:** Partially implemented across the product. Implemented:
  D01/D31/D32 in the MOUNT v3 firmware; D08/D34 gateway astronomy in the Go gateway
  (`mount_panel`); D07 across both. **D08 is not fully implemented across the
  product:** the gateway astronomical implementation is complete, but the
  coordinated operational activation (ASTRO01.7.6) and the removal of the obsolete
  firmware C astronomy (ASTRO01.7.7) remain pending; the C astronomy is preserved
  (AST-000) until the Go replacement is validated.
- **Validation:** Host + PROTO01 validated; D08/D34 Go geometry host-validated.
  Integrated/physical validation pending (ASTRO01.7.5.5–7.6). Per
  `../audit/ASTRO01_AUDIT.md` K.3.x and §G.

## Context

The product splits authority between the firmware (mechanical execution) and the
gateway (astronomical intent and configuration). The wire exposes only the
mechanical control surface; everything astronomical is gateway-owned. These six
decisions fix that boundary and the resulting minimal CAPS/STATE surface.

## Approved decisions

<a id="d01"></a>
### D01 — `ra_reference_offset_deg` exposed; firmware owns physical characteristics

The RA angle from HOME to the meridian (the mechanical scale the Go geometry
consumes) is exposed as `ra_reference_offset_deg` in CAPS. The firmware owns all
physical characteristics; the gateway must not duplicate them.

<a id="d07"></a>
### D07 — gateway owns intent; firmware owns deterministic execution

The gateway decides *what* motion is wanted; the firmware executes it
deterministically. Refined by D17 (SlewAndTrack composite), which keeps the
transition local to the firmware.

<a id="d08"></a>
### D08 — firmware astronomical UTC/site removed after migration

Site, UTC and guide-rate configuration leave the firmware and become gateway-owned
(D34). The gateway supplies time (SNTP/`CONFIG_UTC`) and site; the firmware keeps
no astronomical configuration. The obsolete firmware C astronomy is preserved
(AST-000) until its validated Go replacement is operational.

<a id="d31"></a>
### D31 — CAPS minimal

CAPS excludes gear ratio, full-step angle, canonical microsteps, MRES, chopper,
pulse frequency/budget, quantization rules and speed tables — internal firmware
detail. Identity is carried by the handshake, not CAPS.

<a id="d32"></a>
### D32 — STATE minimal

STATE excludes `tracking`, astronomical RA/DEC, LST, SideOfPier, `time_valid`,
canonical `ra_steps`/`dec_steps`, `microsteps`, `at_park`, `uptime_ms`. Operational
limits come from CONFIG_GET.

<a id="d34"></a>
### D34 — configuration ownership

Guide rates migrate to the gateway; the wire guide command is
`PULSE_GUIDE {axis, velocity_dps, duration_ms}` (a signed timed correction). The
gateway computes rates/directions; the firmware owns deterministic timing.

## Established rationale

A single authority per concern: the firmware owns physical/mechanical truth and
execution; the gateway owns astronomy and configuration. Keeping gear/MRES/canonical/
chopper off the wire prevents the gateway from duplicating (and drifting from) the
firmware's internal quantization model.

## Consequences

- The gateway is the sole time source; site is gateway-persisted JSON (nullable
  coordinates distinguish a missing site from a valid zero).
- The wire is mechanical-only; every astronomical command removed from the wire is
  re-implemented over validated Go geometry before any operational deployment.

## Related normative contracts

- `../specifications/PROTO01_SPECIFICATION.md` §5.2 (CAPS), §5.3 (STATE), §5.11 (PULSE_GUIDE).
- `../PRODUCT_AND_ARCHITECTURE.md`.

## Historical source references

- `../audit/ASTRO01_AUDIT.md` Part B (B.0 register, B.1), Part I §5/§6, Part J.

## Subsequent refinements

- D07 refined by D17 (SlewAndTrack transition local to firmware).
- E373 (exact `at_home`), E375/E382 (`positioning_completed` / completed-result
  preservation) refine the STATE surface under D32.

## Implementation and validation references

- Firmware `main/proto/proto_capabilities.c`, `proto_state.c`; `main/motion/axis_units.c`.
- Gateway `internal/mount/{astronomy,geometry,site,time,config_file}.go`.
