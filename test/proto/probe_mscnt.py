"""MSCNT validation probe driver — TEMPORARY (see docs/ref02_mscnt_validation.md).

Runs against Monturita flashed with CONFIG_MSCNT_PROBE=y.  It characterises the
TMC2209 electrical counter (MSCNT) across MRES transitions so the firmware's
electrical-position conservation strategy can be decided from logs, not guesses.

Determines:
  1. the sign of MSCNT vs the canonical direction of each axis (positive/negative),
  2. whether MSCNT changes immediately on an MRES write or only on the next STEP,
  3. the delta on coarsening (128→4, 128→64) and refining (4→128, 64→128),
  4. whether odd canonical-256 displacements ever appear,
  5. the wrap of the electrical counter across 0/1023.

Every probe response that is not ok=true raises and aborts the experiment, so a
failed UART read can never be logged as a bogus zero MSCNT.

Usage:
  python3 probe_mscnt.py [--port /dev/cu.usbmodemXXXX] [--axis ra|dec]
"""
import argparse
import sys
import time

from client import ProtoClient, DeviceError, TransportError, detect_serial_port

TRANSITIONS = [(128, 4), (4, 128), (128, 64), (64, 128)]
OFFSETS = (0, 1, 2, 3, 4)
SETTLE_S = 0.05   # no-STEP settle window to observe a delayed adjustment


def signed_delta(before, after):
    """Shortest signed path on a 10-bit (0..1023) counter, in [-512, 512]."""
    diff = (after - before) & 0x3FF
    return diff - 1024 if diff > 512 else diff


class Probe:
    def __init__(self, proto, axis):
        self.proto = proto
        self.axis = axis
        self.mkey = "mscnt_ra" if axis == "ra" else "mscnt_dec"
        self.skey = "ra_steps" if axis == "ra" else "dec_steps"

    def set_mres(self, mres):
        """Apply `mres` through the production path and return the verified value."""
        return self.proto.action("probe_mscnt", op="set_mres", mres=mres)

    def read(self):
        return self.proto.action("probe_mscnt", op="read")

    def step(self, direction):
        """One physical pulse; raises on any non-ok response (limits/busy/error)."""
        return self.proto.action("probe_mscnt", op="step", axis=self.axis, dir=direction)

    def mscnt(self, r):
        return r[self.mkey]

    def steps(self, r):
        return r[self.skey]


def sign_probe(proto, axis):
    """Part 1 — sign of MSCNT vs canonical direction, at MRES 128.

    Returns axis_sign (+1 / -1): the sign of the MSCNT delta caused by one +1
    canonical step.  Aborts if the positive and negative deltas are not coherent.
    """
    print("\n== sign of MSCNT vs canonical direction (MRES 128) ==")
    p = Probe(proto, axis)
    r = p.set_mres(128)
    assert r["mres"] == 128, f"MRES 128 not verified: {r['mres']}"

    m0 = p.mscnt(p.read())
    m1 = p.mscnt(p.step(+1)); d_plus1 = signed_delta(m0, m1)
    m2 = p.mscnt(p.step(+1)); d_plus2 = signed_delta(m1, m2)
    m3 = p.mscnt(p.step(-1)); d_minus1 = signed_delta(m2, m3)
    m4 = p.mscnt(p.step(-1)); d_minus2 = signed_delta(m3, m4)

    coherent = (d_plus1 == d_plus2 == -d_minus1 == -d_minus2) and d_plus1 != 0
    if not coherent:
        raise RuntimeError(
            f"cannot determine axis sign unambiguously: "
            f"+1 deltas [{d_plus1},{d_plus2}], -1 deltas [{d_minus1},{d_minus2}]")

    axis_sign = 1 if d_plus1 > 0 else -1
    print(f"axis_sign={axis_sign:+d}  (+1 delta={d_plus1}, -1 delta={d_minus1})")
    return axis_sign


def transition_probe(proto, axis, axis_sign):
    """Part 2 — MSCNT across each MRES transition, ±1 steps, varied positions."""
    print("\n== MRES transitions (before / after-MRES / settled / after-STEP / settled) ==")
    p = Probe(proto, axis)

    for a, b in TRANSITIONS:
        for offset in OFFSETS:
            for direction in (+1, -1):
                # Configure and verify the ORIGIN resolution before the transition.
                r = p.set_mres(a)
                assert r["mres"] == a, f"MRES {a} not verified: {r['mres']}"

                # Reach a varied electrical starting position at MRES A.
                for _ in range(offset):
                    p.step(+1)
                time.sleep(SETTLE_S)   # let the electrical position settle

                before = p.read()
                m_before = p.mscnt(before)
                pos_before = p.steps(before)

                # The A→B transition, with verified destination resolution.
                tr = p.set_mres(b)
                assert tr["mres"] == b, f"MRES {b} not verified: {tr['mres']}"

                # The set_mres handler read MSCNT just before its own write; it
                # must agree with the script's initial read (no motion in between).
                m_before_from_set = tr[self.mkey + "_before"]
                assert m_before_from_set == m_before, \
                    f"MSCNT before differs: script={m_before} set_mres={m_before_from_set}"

                m_after_mres = tr[self.mkey + "_after"]
                intpol = tr.get("intpol_ra" if axis == "ra" else "intpol_dec")

                time.sleep(SETTLE_S)
                m_settled = p.mscnt(p.read())

                # One STEP at MRES B, in the chosen direction.
                after_step = p.step(direction)
                m_after_step = p.mscnt(after_step)
                pos_after = p.steps(after_step)
                time.sleep(SETTLE_S)
                m_settled_after = p.mscnt(p.read())

                quantum = 256 // b
                expected_delta = axis_sign * direction * quantum
                exec_delta = pos_after - pos_before
                mres_delta = signed_delta(m_before, m_after_mres)
                step_delta = signed_delta(m_settled, m_after_step)
                step_residual = step_delta - expected_delta
                step_delta_settled = signed_delta(m_settled, m_settled_after)
                step_residual_settled = step_delta_settled - expected_delta

                print(f"{a}->{b} off={offset} dir={direction:+d} intpol={intpol} "
                      f"m_before={m_before} pos={pos_before} "
                      f"m_afterMRES={m_after_mres} (d={mres_delta}) "
                      f"m_settled={m_settled} "
                      f"m_afterSTEP={m_after_step} (d={step_delta}, res={step_residual}) "
                      f"m_settledAfter={m_settled_after} "
                      f"(d={step_delta_settled}, res={step_residual_settled}) "
                      f"pos_after={pos_after} exec_delta={exec_delta} "
                      f"quantum={quantum}")


def wrap_probe(proto, axis):
    """Part 3 — electrical counter wraps across 0/1023 (coarse steps at MRES 4)."""
    print("\n== electrical wrap across 0/1023 (MRES 4) ==")
    p = Probe(proto, axis)
    r = p.set_mres(4)
    assert r["mres"] == 4, f"MRES 4 not verified: {r['mres']}"
    samples = []
    for _ in range(20):
        p.step(+1)
        samples.append(p.mscnt(p.read()))
    print("mscnt after 20 steps at MRES 4:", samples)
    print("=> a circular 0..1023 counter wraps (value drops); "
          "signed_delta() assumes this wrap.")


def run(port, axis):
    proto = ProtoClient(port)
    caps = proto.capabilities()
    print(f"device={caps.get('device_id')} geometry={caps.get('geometry')} "
          f"canonical_microsteps={caps.get('canonical_microsteps')}")
    axis_sign = sign_probe(proto, axis)
    transition_probe(proto, axis, axis_sign)
    wrap_probe(proto, axis)
    print("\nDone. Interpret with docs/ref02_mscnt_validation.md.", flush=True)
    print("\nWARNING: MRES transitions are not yet compensated. The mechanical "
          "reference position may have changed. Do NOT run HOME automatically; "
          "re-establish the reference only with explicit operator authorisation.",
          flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default=None)
    parser.add_argument("--axis", default="ra", choices=("ra", "dec"))
    args = parser.parse_args()

    port = args.port or detect_serial_port()
    if not port:
        print("No CDC-ACM port found — is Monturita connected?", file=sys.stderr)
        return 2
    try:
        run(port, args.axis)
    except Exception as e:   # any failure aborts the experiment
        print(f"experiment aborted: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
