"""Diagnóstico de posición física — escenarios cortos y ejecutables en forma aislada.

Estas pruebas **no redefinen HOME** y **no limpian ``position_uncertain``**: usan
``home_to_origin`` (``action home``) exclusivamente para regresar al origen
existente.  Cada escenario es independiente para que el usuario compare la
posición física inicial/final contra marcas externas (la comparación física es del
usuario, no de estas pruebas).

Las aserciones verifican la contabilización de contadores: cada tramo alcanza el
desplazamiento cuantizado esperado (de CAPABILITIES), los escenarios simétricos
tienen desplazamiento neto cero ANTES de HOME, y ``home`` deja los contadores en el
origen.  Un contador que vuelve a cero NO demuestra que la física volvió.

El registro de diagnóstico se imprime al final de cada prueba; verlo requiere
``pytest -s``:

    python3 -m pytest -s -q "test_position_diagnostic.py::test_diag_slew_relative[ra]"
    python3 -m pytest -s -q "test_position_diagnostic.py::test_diag_slew_speed[1]"
    python3 -m pytest -s -q test_position_diagnostic.py::test_diag_microstepping
"""
import json
import time

import pytest

from conftest import axis_position, deg_per_step, home_to_origin, wait_not_moving, wait_until

_DELTA_DEG = 3.0          # desplazamiento corto (grados) para los round-trips
_REPEATS = 3              # repeticiones del escenario de slew relativo
_NET_ZERO_STEP_TOL = 2    # pasos canónicos: un round-trip simétrico debe netear ≤ esto
_HOME_STEP_TOL = 1        # pasos canónicos: `home` debe aterrizar en el origen


def _snapshot(proto):
    st = proto.state()
    return {
        "ra_steps": st["ra_steps"],
        "dec_steps": st["dec_steps"],
        "ra_deg": st["ra_axis_deg"],
        "dec_deg": st["dec_axis_deg"],
        "state": st["state"],
        "hardware_fault": st["state"] == "error",
        "position_uncertain": st["position_uncertain"],
    }


def _headroom(proto, axis):
    """Recorrido disponible (grados) en cada sentido desde la posición actual,
    según los límites operacionales efectivos."""
    st = proto.state()
    lim = st["limits"]
    if axis == "ra":
        pos, lo, hi = st["ra_axis_deg"], lim["ra_min"], lim["ra_max"]
    else:
        pos, lo, hi = st["dec_axis_deg"], lim["dec_min"], lim["dec_max"]
    return hi - pos, pos - lo   # (headroom positivo, headroom negativo)


def _round_trip_delta(proto, caps, axis, want):
    """Delta positivo para un round-trip +want/-want dentro de los límites
    efectivos.  Salta la prueba si no hay recorrido suficiente (nunca devuelve un
    desplazamiento negativo o nulo)."""
    pos_h, neg_h = _headroom(proto, axis)
    delta = min(want, pos_h - 0.5, neg_h - 0.5)
    if delta <= 0.0 or delta < 4 * deg_per_step(caps):
        pytest.skip(f"sin recorrido en {axis} para un round-trip de {want}° "
                    f"(disponible +{pos_h:.2f}/-{neg_h:.2f}°)")
    return delta


def _require_headroom(proto, axis, travel_deg, label):
    """Salta la prueba si ``travel_deg`` (deuda de transmisión incluida) excedería
    los límites efectivos en cualquiera de los dos sentidos."""
    pos_h, neg_h = _headroom(proto, axis)
    if travel_deg >= pos_h - 0.5 or travel_deg >= neg_h - 0.5:
        pytest.skip(f"sin recorrido en {axis} para {label} "
                    f"(necesita {travel_deg:.2f}°, disponible +{pos_h:.2f}/-{neg_h:.2f}°)")


def _move_axis_travel(rate, duration):
    """Recorrido (grados) de un tramo MoveAxis, incluida la deuda de ~2 lotes."""
    return abs(rate) * duration + abs(rate) * 0.2


def _round_to_multiple(v, m):
    """Redondeo a múltiplo (mitad hacia arriba), idéntico al firmware."""
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    return q * m if v >= 0 else -q * m


def _move_axis_and_confirm(proto, caps, axis, delta, speed):
    """Mueve ``axis`` ``delta`` grados y confirma que el desplazamiento alcanzó el
    valor cuantizado esperado (resolución de CAPABILITIES y quantum del slew)."""
    step_key = "ra_steps" if axis == "ra" else "dec_steps"
    start = axis_position(proto)[step_key]
    proto.action("move", axis=axis, degrees=delta, speed=speed)
    wait_not_moving(proto)
    got = axis_position(proto)[step_key] - start
    # El destino se cuantiza a la retícula de la resolución activa del slew.
    quantum = caps["canonical_microsteps"] // proto.state()["microsteps"]
    target = int(delta / deg_per_step(caps) + (0.5 if delta >= 0 else -0.5))
    expected = _round_to_multiple(target, quantum)
    assert got == expected, (
        f"move {axis} {delta}°: {got} pasos obtenidos, {expected} esperados "
        f"(resolución {deg_per_step(caps):.6f}°/paso, quantum {quantum})")
    return got


def _assert_net_zero(proto, caps, rec):
    """El escenario simétrico debe dejar desplazamiento neto cero ANTES de HOME."""
    start = rec["start"]
    st = proto.state()
    dra = st["ra_steps"] - start["ra_steps"]
    ddec = st["dec_steps"] - start["dec_steps"]
    assert abs(dra) <= _NET_ZERO_STEP_TOL and abs(ddec) <= _NET_ZERO_STEP_TOL, (
        f"{rec['scenario']}: desplazamiento neto distinto de cero ANTES de HOME "
        f"(Δra={dra}, Δdec={ddec} pasos, resolución {deg_per_step(caps):.6f}°/paso)\n"
        f"registro={rec}")


def _assert_at_origin(proto, caps, rec):
    """Tras ``home``, los contadores están en el origen y el montaje en reposo sano."""
    st = proto.state()
    assert abs(st["ra_steps"]) <= _HOME_STEP_TOL and abs(st["dec_steps"]) <= _HOME_STEP_TOL, (
        f"{rec['scenario']}: HOME no dejó el origen "
        f"(ra_steps={st['ra_steps']}, dec_steps={st['dec_steps']})\nregistro={rec}")
    assert st["state"] == "ready", f"{rec['scenario']}: estado {st['state']}\nregistro={rec}"
    assert st["position_uncertain"] is False, f"{rec['scenario']}: position_uncertain\nregistro={rec}"


def _report(rec):
    """Imprime el registro de diagnóstico (visible con ``pytest -s``)."""
    print(f"\n[diag] {rec['scenario']}")
    print(json.dumps(rec, indent=2))


# ── A. slew relativo (ida y vuelta) ─────────────────────────────────────────

@pytest.mark.parametrize("axis", ["ra", "dec"])
def test_diag_slew_relative(proto, caps, axis):
    """A. Movimientos relativos de ida y vuelta, repetidos, sin redefinir HOME."""
    home_to_origin(proto)
    delta = _round_trip_delta(proto, caps, axis, _DELTA_DEG)
    rec = {
        "scenario": f"slew relativo {axis}",
        "delta_deg": delta,
        "repeats": _REPEATS,
        "speed": 4,
        "resolution_deg_per_step": deg_per_step(caps),
        "start": _snapshot(proto),
        "legs": [],
    }
    for _ in range(_REPEATS):
        rec["legs"].append(_move_axis_and_confirm(proto, caps, axis, +delta, 4))
        rec["legs"].append(_move_axis_and_confirm(proto, caps, axis, -delta, 4))
    rec["after_scenario"] = _snapshot(proto)
    _assert_net_zero(proto, caps, rec)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, caps, rec)
    _report(rec)


# ── B. velocidades de slew ──────────────────────────────────────────────────

@pytest.mark.parametrize("speed", [1, 2, 3, 4])
def test_diag_slew_speed(proto, caps, speed):
    """B. Ida y vuelta a cada nivel de velocidad disponible (1 = más lento)."""
    home_to_origin(proto)
    delta = _round_trip_delta(proto, caps, "dec", _DELTA_DEG)
    rec = {
        "scenario": f"slew speed {speed}",
        "delta_deg": delta,
        "repeats": 1,
        "speed": speed,
        "slew_speed_dps": caps["slew_speeds_dps"][speed - 1],
        "resolution_deg_per_step": deg_per_step(caps),
        "start": _snapshot(proto),
        "legs": [],
    }
    rec["legs"].append(_move_axis_and_confirm(proto, caps, "dec", +delta, speed))
    rec["legs"].append(_move_axis_and_confirm(proto, caps, "dec", -delta, speed))
    rec["after_scenario"] = _snapshot(proto)
    _assert_net_zero(proto, caps, rec)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, caps, rec)
    _report(rec)


# ── C. MoveAxis continuo ────────────────────────────────────────────────────

def test_diag_move_axis_continuous(proto, caps):
    """C. MoveAxis continuo: positivo, negativo, actualizaciones frecuentes,
    retorno al HOME existente.  El neto no es exactamente cero (deuda de doble
    buffer + asimetría temporal): se registra, no se asume simetría."""
    home_to_origin(proto)
    v = 0.3 * caps["move_axis_speeds_dps"][-1]   # tasa manual pequeña arbitraria
    dur = 1.0
    _require_headroom(proto, "ra", _move_axis_travel(v, dur), "MoveAxis continuo")
    rec = {
        "scenario": "move axis continuo",
        "rate_dps": v,
        "duration_s": dur,
        "resolution_deg_per_step": deg_per_step(caps),
        "start": _snapshot(proto),
    }

    proto.control(manual_ra_dps=v)
    pre = axis_position(proto)["ra_steps"]
    wait_until(lambda: axis_position(proto)["ra_steps"], lambda s: s != pre, 15,
               "RA to start moving")
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur:
        proto.control(manual_ra_dps=v)   # actualización válida, sin BUSY
        time.sleep(0.05)
    proto.control(manual_ra_dps=-v)
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur:
        proto.control(manual_ra_dps=-v)
        time.sleep(0.05)
    proto.control(manual_ra_dps=0.0)
    wait_not_moving(proto)

    rec["after_scenario"] = _snapshot(proto)
    rec["net_dra_steps"] = rec["after_scenario"]["ra_steps"] - rec["start"]["ra_steps"]
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, caps, rec)
    _report(rec)


# ── D. cambios de microstepping ─────────────────────────────────────────────

def test_diag_microstepping(proto, caps):
    """D. Resolución física automática en slew y MoveAxis.

    La resolución se selecciona por velocidad (slew rápido → menor resolución,
    MoveAxis lento → mayor), sin que los contadores canónicos pierdan coherencia.
    El desplazamiento se deriva de los límites efectivos, sin modificar límites.
    """
    home_to_origin(proto)
    gentle = caps["slew"]["gentle_distance_deg"]
    delta = _round_trip_delta(proto, caps, "dec", gentle + 1.0)
    if delta <= gentle:
        pytest.skip(f"sin recorrido para un slew (delta={delta} <= gentle={gentle})")

    rec = {
        "scenario": "cambio de microstepping",
        "delta_deg": delta,
        "gentle_distance_deg": gentle,
        "canonical_microsteps": caps["canonical_microsteps"],
        "resolution_deg_per_step": deg_per_step(caps),
        "start": _snapshot(proto),
        "legs": [],
    }
    # Slew de ida y vuelta.
    rec["legs"].append(_move_axis_and_confirm(proto, caps, "dec", +delta, 4))
    rec["legs"].append(_move_axis_and_confirm(proto, caps, "dec", -delta, 4))
    _assert_net_zero(proto, caps, rec)

    # MoveAxis lento (mayor resolución) para ejercitar el regreso a fina.
    v = 0.5 * caps["move_axis_speeds_dps"][-1]
    _require_headroom(proto, "dec", _move_axis_travel(v, 0.5), "MoveAxis fino")
    proto.control(manual_dec_dps=v)
    pre = axis_position(proto)["dec_steps"]
    wait_until(lambda: axis_position(proto)["dec_steps"], lambda s: s != pre, 15,
               "DEC to move")
    time.sleep(0.5)
    proto.control(manual_dec_dps=0.0)
    wait_not_moving(proto)

    rec["after_scenario"] = _snapshot(proto)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, caps, rec)
    _report(rec)


# ── E. movimiento simultáneo ────────────────────────────────────────────────

def test_diag_simultaneous(proto, caps):
    """E. Movimiento simultáneo de ambos ejes (MoveAxis), retorno y contadores."""
    home_to_origin(proto)
    v = 0.4 * caps["move_axis_speeds_dps"][-1]
    _require_headroom(proto, "ra", _move_axis_travel(v, 1.0), "simultáneo RA")
    _require_headroom(proto, "dec", _move_axis_travel(v, 1.0), "simultáneo DEC")
    rec = {
        "scenario": "simultáneo RA+DEC",
        "rate_dps": v,
        "resolution_deg_per_step": deg_per_step(caps),
        "start": _snapshot(proto),
    }
    proto.control(manual_ra_dps=v, manual_dec_dps=v)
    time.sleep(1.0)
    proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
    wait_not_moving(proto)
    rec["after_scenario"] = _snapshot(proto)
    home_to_origin(proto)
    rec["final"] = _snapshot(proto)
    _assert_at_origin(proto, caps, rec)
    _report(rec)
