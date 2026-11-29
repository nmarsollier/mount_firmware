"""MoveAxis continuo — validación cuantitativa del ejecutor de velocidad continua.

Complementa las pruebas funcionales de ``test_man.py`` (movimiento manual básico,
límites por eje, rechazo de consignas) con la validación *cuantitativa* del
ejecutor continuo de MoveAxis sobre hardware real, a través del protocolo
CDC-ACM:

  - velocidad constante (proporcionalidad velocidad × tiempo);
  - actualizaciones frecuentes (10/20 Hz) sin BUSY;
  - secuencias de velocidades variables (incremento, reducción, inversión);
  - acumulación fraccional sub-microstep;
  - velocidades extremadamente bajas y parada antes del siguiente pulso;
  - independencia entre ejes;
  - rendimiento a velocidad máxima (uno y dos ejes);
  - ciclo de vida (STOP, límites, reactivación, interrupción por GOTO/TRACK/PARK).

Todo parámetro mecánico se deriva de CAPABILITIES (resolución angular, techo de
velocidad MoveAxis); no hay constantes por montura.  Las posiciones se miden en
pasos canónicos (``ra_steps``/``dec_steps``), exactos, no en grados redondeados.

Modelo de tolerancia
--------------------
El ejecutor integra la velocidad en un acumulador fraccional y emite pasos en
lotes con doble buffer.  La posición informada avanza en pasos enteros y, en el
régimen rápido, el ejecutor puede llevar hasta ~2 horizontes de lote (~40 ms) de
trabajo ya comprometido por delante en el instante en que se aplica un cero o un
STOP; ese trabajo se drena y se contabiliza, de modo que el desplazamiento final
supera al ideal ``velocidad × tiempo`` en, como máximo, esa deuda (más la
latencia de ida y vuelta del cliente).  El presupuesto se expresa como
``_LOOKAHEAD_S`` segundos de movimiento equivalente más ``_QUANT_STEPS`` pasos
enteros de cuantización (el régimen lento emite un pulso por paso y puede arrastrar
hasta un paso de resto fraccional que no se emite al cerrar la sesión).
"""
import time

import pytest

from conftest import (
    axis_position,
    deg_per_step,
    setup_site_time,
    wait_not_moving,
    wait_slewing,
    wait_tracking,
    wait_until,
)

# ── modelo de tolerancia (segundos de movimiento equivalente + pasos enteros) ──

_LOOKAHEAD_S = 0.10      # deuda de 2 lotes (~40 ms) + round-trip + jitter
_QUANT_STEPS = 4         # cuantización a pasos canónicos enteros
_TRANSITION_S = 0.08     # latencia de aplicación de un cambio de consigna
_SLOW_PERIOD_S = 3.0     # período objetivo del escenario "extremadamente lento"
_FRAC_STEPS_TOTAL = 20   # pasos enteros a acumular en la prueba fraccional
_FRAC_TOL_STEPS = 5      # tolerancia (pasos) de la prueba fraccional

_RA = "ra"
_DEC = "dec"


def _field(axis):
    return "manual_ra_dps" if axis == _RA else "manual_dec_dps"


def _step_key(axis):
    return "ra_steps" if axis == _RA else "dec_steps"


def _max_dps(caps):
    return caps["move_axis_speeds_dps"][-1]


def _tol_deg(caps, rate_dps):
    return abs(rate_dps) * _LOOKAHEAD_S + _QUANT_STEPS * deg_per_step(caps)


def _seq_tol_deg(caps, seq):
    """Tolerancia de una secuencia de consignas: latencia por transición más la
    deuda final de lotes más cuantización."""
    tol = _QUANT_STEPS * deg_per_step(caps)
    prev_ra = prev_dec = 0.0
    max_ra = max_dec = 0.0
    for ra, dec, _hold in seq:
        tol += (abs(ra - prev_ra) + abs(dec - prev_dec)) * _TRANSITION_S
        prev_ra, prev_dec = ra, dec
        max_ra = max(max_ra, abs(ra))
        max_dec = max(max_dec, abs(dec))
    tol += (max_ra + max_dec) * _LOOKAHEAD_S
    return tol


def _diag(caps, **extra):
    out = {
        "profile": caps.get("device_id"),
        "resolution_deg_per_step": deg_per_step(caps),
        "max_move_axis_dps": _max_dps(caps),
    }
    out.update(extra)
    return out


def _sleep_until(deadline):
    """Espera hasta ``deadline`` usando un reloj monotónico, sin deriva."""
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0.0:
            return
        time.sleep(min(0.05, remaining))


# ── helpers de medición ─────────────────────────────────────────────────────

def _measure_axes(proto, caps, ra_rate, dec_rate, duration_s):
    """Conduce ambos ejes a velocidad constante durante ``duration_s`` y mide el
    desplazamiento por eje (en pasos exactos) al confirmar reposo."""
    proto.control(manual_ra_dps=ra_rate, manual_dec_dps=dec_rate)
    wait_slewing(proto)

    pre = axis_position(proto)

    def _started():
        p = axis_position(proto)
        return ((ra_rate == 0.0 or p["ra_steps"] != pre["ra_steps"])
                and (dec_rate == 0.0 or p["dec_steps"] != pre["dec_steps"]))

    wait_until(_started, lambda ok: ok, 15, "axes to emit a first step")
    start = axis_position(proto)
    t0 = time.monotonic()
    _sleep_until(t0 + duration_s)
    proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
    wait_not_moving(proto)
    t1 = time.monotonic()
    end = axis_position(proto)
    return {
        "ra_disp_steps": end["ra_steps"] - start["ra_steps"],
        "dec_disp_steps": end["dec_steps"] - start["dec_steps"],
        "ra_disp_deg": (end["ra_steps"] - start["ra_steps"]) * deg_per_step(caps),
        "dec_disp_deg": (end["dec_steps"] - start["dec_steps"]) * deg_per_step(caps),
        "duration": t1 - t0,
    }


def _measure_axis(proto, caps, axis, rate, duration_s):
    m = _measure_axes(proto, caps,
                      rate if axis == _RA else 0.0,
                      rate if axis == _DEC else 0.0,
                      duration_s)
    key = "ra" if axis == _RA else "dec"
    return {
        "disp_steps": m[f"{key}_disp_steps"],
        "disp_deg": m[f"{key}_disp_deg"],
        "duration": m["duration"],
    }


def _send_at_hz(proto, field, rate, hz, total_s):
    """Reenvía la misma consigna a ~``hz`` durante ``total_s``.  Devuelve
    (envíos, frecuencia_efectiva).  ``proto.control`` lanza DeviceError si el
    firmware responde BUSY a una actualización válida."""
    interval = 1.0 / hz
    t0 = time.monotonic()
    deadline = t0 + total_s
    next_t = t0 + interval
    count = 0
    while time.monotonic() < deadline:
        proto.control(**{field: rate})
        count += 1
        now = time.monotonic()
        if now < next_t:
            time.sleep(next_t - now)
        else:
            next_t = now   # el enlace fue más lento que la consigna: realinear
        next_t += interval
    return count, count / (time.monotonic() - t0)


def _run_sequence(proto, caps, seq):
    """Conduce ambos ejes por ``seq = [(ra_dps, dec_dps, hold_s), ...]`` en una
    misma sesión (cada paso actualiza ambos ejes atómicamente).  Devuelve el
    desplazamiento medido por eje y el desplazamiento esperado integrando las
    consignas sobre los tiempos reales de cada intervalo."""
    proto.control(manual_ra_dps=seq[0][0], manual_dec_dps=seq[0][1])
    wait_slewing(proto)
    pre = axis_position(proto)

    def _started():
        p = axis_position(proto)
        return ((seq[0][0] == 0.0 or p["ra_steps"] != pre["ra_steps"])
                and (seq[0][1] == 0.0 or p["dec_steps"] != pre["dec_steps"]))

    wait_until(_started, lambda ok: ok, 15, "axes to emit a first step")
    start = axis_position(proto)

    exp_ra = exp_dec = 0.0
    cur_ra, cur_dec = seq[0][0], seq[0][1]
    t_prev = time.monotonic()
    for i, (_nra, _ndec, hold) in enumerate(seq):
        _sleep_until(t_prev + hold)
        t_now = time.monotonic()
        exp_ra += cur_ra * (t_now - t_prev)
        exp_dec += cur_dec * (t_now - t_prev)
        if i + 1 < len(seq):
            proto.control(manual_ra_dps=seq[i + 1][0], manual_dec_dps=seq[i + 1][1])
        t_prev = t_now
        cur_ra = seq[i + 1][0] if i + 1 < len(seq) else 0.0
        cur_dec = seq[i + 1][1] if i + 1 < len(seq) else 0.0

    proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
    wait_not_moving(proto)
    end = axis_position(proto)
    return {
        "ra_disp_steps": end["ra_steps"] - start["ra_steps"],
        "dec_disp_steps": end["dec_steps"] - start["dec_steps"],
        "ra_disp_deg": (end["ra_steps"] - start["ra_steps"]) * deg_per_step(caps),
        "dec_disp_deg": (end["dec_steps"] - start["dec_steps"]) * deg_per_step(caps),
        "exp_ra_deg": exp_ra,
        "exp_dec_deg": exp_dec,
    }


# ── ciclo de vida: referencia conocida y segura antes de cada caso ───────────

@pytest.fixture(autouse=True)
def _known_reference(proto):
    """Parte de una referencia limpia: desempaqueta, va a HOME y re-referencia
    (despeja ``position_uncertain``) sin desplazar el origen, porque HOME ya deja
    los contadores en (0,0).  Al terminar detiene y restaura límites."""
    try:
        proto.action("unpark")
    except Exception:
        pass
    proto.action("home")
    wait_not_moving(proto, timeout=40)
    proto.action("limits", param="set_home")
    yield
    try:
        proto.action("stop")
        proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
        proto.control(tracking="none")
        proto.action("limits", param="clear_limits")
    except Exception:
        pass


# ── 3. velocidad constante ───────────────────────────────────────────────────

_CONST_FRACTIONS = [0.06, 0.35, 0.85]   # baja, intermedia, alta (arbitrarias)
_CONST_DURATION = 2.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
@pytest.mark.parametrize("fraction", _CONST_FRACTIONS)
def test_constant_speed_displacement(proto, caps, axis, fraction):
    """El desplazamiento es proporcional a velocidad × tiempo, en ambos sentidos.

    La velocidad es ``fraction × max_move_axis_dps`` (arbitraria, fuera de la
    tabla geométrica de ``move_axis_speeds_dps``).
    """
    rate = fraction * _max_dps(caps)
    for sign in (+1, -1):
        v = sign * rate
        m = _measure_axis(proto, caps, axis, v, _CONST_DURATION)
        expected_deg = v * _CONST_DURATION
        tol = _tol_deg(caps, v)
        assert abs(m["disp_deg"] - expected_deg) <= tol, (
            f"{axis} a {v}°/s durante {_CONST_DURATION}s: desplazamiento "
            f"{m['disp_deg']:.5f}° vs esperado {expected_deg:.5f}° "
            f"(tol {tol:.5f}°)\n"
            f"{_diag(caps, steps=m['disp_steps'], duration=m['duration'])}")


# ── 4. actualizaciones frecuentes ────────────────────────────────────────────

_FREQ_RATE_FRACTION = 0.30
_FREQ_TOTAL = 2.0


@pytest.mark.parametrize("hz", [10, 20])
def test_frequent_updates_equivalent(proto, caps, hz):
    """Una consigna única y la misma consigna reenviada a ``hz`` producen el
    mismo desplazamiento, sin respuestas BUSY."""
    field = _field(_RA)
    rate = _FREQ_RATE_FRACTION * _max_dps(caps)

    single = _measure_axis(proto, caps, _RA, rate, _FREQ_TOTAL)

    # Reenvía la misma consigna durante un intervalo equivalente.  La primera
    # llamada abre una sesión nueva; el resto son actualizaciones de la sesión
    # activa (no re-encolan), por lo que no debe aparecer ningún BUSY.
    proto.control(**{field: rate})
    wait_slewing(proto)
    pre = axis_position(proto)["ra_steps"]
    wait_until(lambda: axis_position(proto)["ra_steps"], lambda s: s != pre, 15,
               "RA to emit a first step")
    start = axis_position(proto)["ra_steps"]
    count, eff_hz = _send_at_hz(proto, field, rate, hz, _FREQ_TOTAL)
    proto.control(**{field: 0.0})
    wait_not_moving(proto)
    end = axis_position(proto)["ra_steps"]
    repeated_deg = (end - start) * deg_per_step(caps)

    # Equivalencia: dos ejecuciones del mismo régimen difieren solo en el
    # jitter entre corridas (~un lote) y la cuantización.
    equiv_tol = abs(rate) * 0.06 + _QUANT_STEPS * deg_per_step(caps)
    assert abs(repeated_deg - single["disp_deg"]) <= equiv_tol, (
        f"actualizaciones a {hz} Hz no equivalentes: una consigna "
        f"{single['disp_deg']:.5f}° vs reenviada {repeated_deg:.5f}° "
        f"(tol {equiv_tol:.5f}°)\n"
        f"{_diag(caps, count=count, effective_hz=eff_hz, target_hz=hz)}")


# ── 5. velocidades variables ─────────────────────────────────────────────────

_VAR_FRACTIONS = [0.60, 0.15, -0.40, 0.30]   # incremento, reducción, inversión, subida
_VAR_HOLD = 1.0


@pytest.mark.parametrize("axis", [_RA, _DEC])
def test_variable_speed_sequence(proto, caps, axis):
    """El desplazamiento integra las velocidades solicitadas en una misma sesión."""
    maxd = _max_dps(caps)
    seq = [(f * maxd if axis == _RA else 0.0,
            f * maxd if axis == _DEC else 0.0, _VAR_HOLD)
           for f in _VAR_FRACTIONS]
    r = _run_sequence(proto, caps, seq)
    key = "ra" if axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = _seq_tol_deg(caps, seq)
    assert abs(disp - expected) <= tol, (
        f"{axis}: desplazamiento {disp:.5f}° vs integral {expected:.5f}° "
        f"(tol {tol:.5f}°) para la secuencia {_VAR_FRACTIONS}\n"
        f"{_diag(caps, disp_steps=r[f'{key}_disp_steps'])}")


def test_both_axes_atomic_updates(proto, caps):
    """Una única consigna que actualiza ambos ejes a la vez aplica ambas
    velocidades: cada eje integra su propia secuencia."""
    maxd = _max_dps(caps)
    ra_fracs = [0.60, 0.15, -0.40, 0.30]
    dec_fracs = [-0.30, 0.50, 0.20, -0.10]
    seq = [(ra * maxd, dec * maxd, _VAR_HOLD)
           for ra, dec in zip(ra_fracs, dec_fracs)]
    r = _run_sequence(proto, caps, seq)
    tol = _seq_tol_deg(caps, seq)
    assert abs(r["ra_disp_deg"] - r["exp_ra_deg"]) <= tol, (
        f"RA: {r['ra_disp_deg']:.5f}° vs {r['exp_ra_deg']:.5f}° (tol {tol:.5f}°)")
    assert abs(r["dec_disp_deg"] - r["exp_dec_deg"]) <= tol, (
        f"DEC: {r['dec_disp_deg']:.5f}° vs {r['exp_dec_deg']:.5f}° (tol {tol:.5f}°) "
        f"para {ra_fracs} / {dec_fracs}")


# ── 6. acumulación fraccional ────────────────────────────────────────────────

def test_fractional_accumulation(proto, caps):
    """El desplazamiento inferior a un paso por actualización no se pierde.

    Se deriva una velocidad tal que cada intervalo de actualización (20 Hz)
    aporta menos de un paso canónico, y se envían actualizaciones repetidas
    hasta acumular ``_FRAC_STEPS_TOTAL`` pasos enteros.  Un ejecutor que
    truncara el resto fraccional en cada actualización emitiría ~0 pasos.
    """
    d_per_step = deg_per_step(caps)
    dt = 0.05          # 20 Hz
    frac = 0.3         # fracción de paso por intervalo
    rate = frac * d_per_step / dt
    total_s = _FRAC_STEPS_TOTAL * dt / frac

    field = _field(_RA)
    proto.control(**{field: rate})
    wait_slewing(proto)
    pre = axis_position(proto)["ra_steps"]
    wait_until(lambda: axis_position(proto)["ra_steps"], lambda s: s != pre, 15,
               "RA to emit a first step")
    start = axis_position(proto)["ra_steps"]
    count, eff_hz = _send_at_hz(proto, field, rate, 20, total_s)
    proto.control(**{field: 0.0})
    wait_not_moving(proto)
    end = axis_position(proto)["ra_steps"]
    disp_steps = end - start

    diag = _diag(caps, rate_dps=rate, per_update_steps=frac,
                 total_s=total_s, effective_hz=eff_hz, count=count)
    assert abs(disp_steps - _FRAC_STEPS_TOTAL) <= _FRAC_TOL_STEPS, (
        f"acumulación fraccional: {disp_steps} pasos vs {_FRAC_STEPS_TOTAL} "
        f"esperados (tol ±{_FRAC_TOL_STEPS}) — desplazamiento no debe perderse\n"
        f"{diag}")


# ── 7. velocidades extremadamente bajas ──────────────────────────────────────

def test_extremely_slow_stop_is_prompt(proto, caps):
    """A una velocidad cuyo período entre pulsos es grande, STOP no espera ese
    período, no deja fault ni posición incierta, y la velocidad se puede
    actualizar durante la marcha."""
    rate = deg_per_step(caps) / _SLOW_PERIOD_S   # período ≈ _SLOW_PERIOD_S
    field = _field(_RA)
    step_key = _step_key(_RA)

    proto.control(**{field: rate})
    wait_slewing(proto)

    # Aún no debe emitirse ningún pulso (el primer paso tarda ~_SLOW_PERIOD_S).
    p0 = axis_position(proto)[step_key]
    time.sleep(min(0.3, _SLOW_PERIOD_S * 0.25))
    p1 = axis_position(proto)[step_key]
    assert p1 == p0, f"se emitió un paso antes del período esperado ({p0} -> {p1})"

    # La consigna se puede actualizar sin bloquear ni BUSY.
    proto.control(**{field: 2.0 * rate})
    proto.control(**{field: rate})

    # STOP debe confirmar reposo mucho antes del próximo pulso.
    t0 = time.monotonic()
    proto.action("stop")
    elapsed = time.monotonic() - t0
    assert elapsed < _SLOW_PERIOD_S * 0.5, (
        f"STOP tardó {elapsed:.2f}s, se esperaba << período {_SLOW_PERIOD_S}s")
    st = proto.state()
    assert st["state"] == "ready", f"estado inesperado tras STOP: {st['state']}"
    assert st["position_uncertain"] is False, "STOP a baja velocidad dejó posición incierta"


# ── 8. independencia de ejes ─────────────────────────────────────────────────

_IND_CONST_FRACTION = 0.35
_IND_DISTURB_FRACTIONS = [0.60, 0.15, -0.50, 0.0]   # termina en cero localizado
_IND_HOLD = 0.7


@pytest.mark.parametrize("const_axis,disturb_axis",
                         [(_DEC, _RA), (_RA, _DEC)])
def test_axis_independence(proto, caps, const_axis, disturb_axis):
    """El eje no perturbado mantiene su desplazamiento mientras el otro cambia de
    velocidad, invierte, recibe actualizaciones y se pone a cero (localizado)."""
    maxd = _max_dps(caps)
    const_rate = _IND_CONST_FRACTION * maxd

    seq = []
    for frac in _IND_DISTURB_FRACTIONS:
        ra = const_rate if const_axis == _RA else \
            (frac * maxd if disturb_axis == _RA else 0.0)
        dec = const_rate if const_axis == _DEC else \
            (frac * maxd if disturb_axis == _DEC else 0.0)
        seq.append((ra, dec, _IND_HOLD))

    r = _run_sequence(proto, caps, seq)
    key = "ra" if const_axis == _RA else "dec"
    disp = r[f"{key}_disp_deg"]
    expected = r[f"exp_{key}_deg"]
    tol = _tol_deg(caps, const_rate)
    assert abs(disp - expected) <= tol, (
        f"eje {const_axis} desplazado {disp:.5f}° vs {expected:.5f}° "
        f"(tol {tol:.5f}°) mientras {disturb_axis} variaba\n"
        f"{_diag(caps, disp_steps=r[f'{key}_disp_steps'])}")


# ── 9. rendimiento a velocidad máxima ────────────────────────────────────────

_MAX_DURATION = 2.0


def _assert_no_fault(proto):
    st = proto.state()
    assert st["state"] == "ready", f"estado inesperado: {st['state']}"
    assert st["position_uncertain"] is False, "velocidad máxima dejó posición incierta"


def test_max_speed_single_axis(proto, caps):
    """Un eje a su velocidad máxima MoveAxis mantiene proporcionalidad y no
    dispara fault ni incertidumbre."""
    maxd = _max_dps(caps)
    for axis in (_RA, _DEC):
        m = _measure_axis(proto, caps, axis, maxd, _MAX_DURATION)
        expected = maxd * _MAX_DURATION
        tol = _tol_deg(caps, maxd)
        assert abs(m["disp_deg"] - expected) <= tol, (
            f"{axis} a {maxd}°/s: {m['disp_deg']:.4f}° vs {expected:.4f}° "
            f"(tol {tol:.4f}°)\n{_diag(caps, steps=m['disp_steps'])}")
    _assert_no_fault(proto)


def test_max_speed_both_axes(proto, caps):
    """Ambos ejes a velocidad máxima simultáneamente, sin fault ni pérdida."""
    maxd = _max_dps(caps)
    m = _measure_axes(proto, caps, maxd, maxd, _MAX_DURATION)
    expected = maxd * _MAX_DURATION
    tol = _tol_deg(caps, maxd)
    assert abs(m["ra_disp_deg"] - expected) <= tol, (
        f"RA a {maxd}°/s: {m['ra_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")
    assert abs(m["dec_disp_deg"] - expected) <= tol, (
        f"DEC a {maxd}°/s: {m['dec_disp_deg']:.4f}° vs {expected:.4f}° (tol {tol:.4f}°)")
    _assert_no_fault(proto)


# ── 10. seguridad y ciclo de vida ────────────────────────────────────────────

def test_stop_during_motion_keeps_position_exact(proto, caps):
    """Un STOP global durante un MoveAxis drena los lotes comprometidos y mantiene
    la posición exacta (``position_uncertain`` permanece falso)."""
    rate = 0.5 * _max_dps(caps)
    proto.control(manual_ra_dps=rate)
    wait_slewing(proto)
    pre = axis_position(proto)["ra_steps"]
    wait_until(lambda: axis_position(proto)["ra_steps"], lambda s: s != pre, 15,
               "RA to emit a first step")
    proto.action("stop")
    wait_not_moving(proto)
    st = proto.state()
    assert st["state"] == "ready", f"estado inesperado: {st['state']}"
    assert st["position_uncertain"] is False, \
        "un STOP global drena los lotes y mantiene la posición exacta"


def test_limit_stop_other_continues_and_reactivate(proto, caps):
    """Alcanzar el límite de un eje lo detiene (el otro sigue) y una consigna
    inversa lo reactiva sin enviar cero antes."""
    # Coloca un límite DEC derecho pequeño cerca de HOME, dentro del rango
    # mecánico, con reposo confirmado (se restaura en teardown).
    proto.action("move", axis="dec", degrees=3.0, speed=4)
    wait_not_moving(proto)
    proto.action("limits", param="set_dec_right")
    proto.action("move", axis="dec", degrees=-3.0, speed=4)
    wait_not_moving(proto)

    rate = 0.5 * _max_dps(caps)
    proto.control(manual_ra_dps=rate, manual_dec_dps=rate)
    wait_slewing(proto)

    # DEC alcanza ~3° y se detiene; RA debe seguir avanzando.
    wait_until(lambda: axis_position(proto)["dec_deg"],
               lambda v: v >= 3.0 - deg_per_step(caps), 30, "DEC to reach its limit")
    dec_at_limit = axis_position(proto)["dec_steps"]
    ra_before = axis_position(proto)["ra_steps"]
    time.sleep(0.5)
    st = proto.state()
    dec_stable = axis_position(proto)["dec_steps"] == dec_at_limit
    ra_advanced = axis_position(proto)["ra_steps"] > ra_before
    assert dec_stable, "DEC pasó su límite configurado"
    assert ra_advanced, "RA debe seguir avanzando mientras DEC está en el límite"
    assert st["state"] == "slewing", "el movimiento no debe completarse con RA activa"

    # Reactiva DEC en sentido contrario sin enviar cero antes.
    proto.control(manual_dec_dps=-rate)
    wait_until(lambda: axis_position(proto)["dec_steps"],
               lambda v: v < dec_at_limit, 15, "DEC to move away from its limit")

    proto.control(manual_ra_dps=0.0, manual_dec_dps=0.0)
    wait_not_moving(proto)


def test_goto_accepted_during_move_axis(proto, caps):
    """Un GOTO emitido durante un MoveAxis es aceptado y se completa al cerrar la
    sesión manual (no se pierde)."""
    setup_site_time(proto)
    proto.action("goto", ra=6.0, dec=-55.0, speed=4)
    wait_not_moving(proto)

    proto.control(manual_ra_dps=0.5 * _max_dps(caps))
    wait_slewing(proto)
    proto.action("goto", ra=6.0, dec=-60.0, speed=4)   # encolado tras el manual
    proto.control(manual_ra_dps=0.0)
    wait_not_moving(proto, timeout=40)

    st = proto.state()
    assert abs(st["dec"] + 60.0) < 1.0, f"el GOTO no llegó: dec={st['dec']}"


def test_track_accepted_during_move_axis(proto, caps):
    """Un TRACK emitido durante un MoveAxis es aceptado y el tracking queda activo
    al cerrar la sesión manual (no se pierde)."""
    proto.control(manual_ra_dps=0.5 * _max_dps(caps))
    wait_slewing(proto)
    proto.control(tracking="sidereal")
    proto.control(manual_ra_dps=0.0)
    wait_tracking(proto, "sidereal")


def test_park_preempts_move_axis(proto, caps):
    """PARK interrumpe un MoveAxis en curso y deja la montura estacionada."""
    proto.control(manual_ra_dps=0.5 * _max_dps(caps))
    wait_slewing(proto)
    proto.action("park")
    wait_not_moving(proto)
    st = proto.state()
    assert st["at_park"] is True, "PARK no estacionó la montura"
    assert st["state"] == "parked", f"estado inesperado: {st['state']}"
