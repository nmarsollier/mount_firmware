# REF02 — Análisis numérico: microsteps, carga de CPU y tipos de datos

**Proyecto:** mount_firmware
**Tipo:** Análisis técnico (soporte de `REF02_motion_math_refactor.md` y de
`REF02_evaluacion_hardware_actual.md`). Equivale al paso REF02.1 del plan.
**Fecha:** 29 de noviembre de 2026
**Estado:** Análisis estático derivado del perfil y del código vigente. No valida el
comportamiento físico.

---

## 1. Definiciones y convención de unidades

Todo el análisis usa la misma convención que el firmware actual:

- **Unidad canónica** = 1 microstep en la resolución de tracking
  (`canonical_microsteps`). Es la unidad en la que ya viven los contadores
  `ra_steps`/`dec_steps` (`int64_t`).
- **Quantum** (`spp` en el código actual, `motors_steps_per_pulse()`) =
  unidades canónicas que avanza un único pulso físico a la resolución activa:

  ```text
  quantum = canonical_microsteps / active_microsteps
  ```

  Con `canonical_microsteps` = 64: quantum = 64/64 = 1 (tracking), 64/8 = 8 (slew),
  64/16 = 4, 64/32 = 2, 64/4 = 16, etc.
- **Grados por unidad canónica** (`axis_deg_per_step()`):

  ```text
  deg/canonical = full_step_deg / (canonical_microsteps × gear_ratio)
  ```

  NRM-HA: 1.8 / (64 × 300) = 9.375e-5 ° = **0.3375″** por unidad canónica.
- **Unidades canónicas por grado** = 1 / (deg/canonical) = 10 666.67 en NRM-HA.
- **Unidades canónicas por vuelta de eje** = 360 × 10 666.67 = **3 840 000** en NRM-HA.

La diferencia de fondo con la implementación actual: hoy la posición es **entera**
(unidades canónicas) y la fracción de velocidad la resuelve RMT variando el período
del pulso; REF02 propone que la posición sea de **punto fijo** y que la fracción la
resuelva el acumulador del generador por timer.

---

## 2. Tasas de STEP por escenario

La frecuencia de pulsos físicos es:

```text
step_rate = unidades_canónicas_por_grado × velocidad(°/s) / quantum
          = (unidades_por_grado / quantum) × velocidad
```

`unidades_por_grado / quantum` es la cantidad de pulsos por grado a la resolución
activa. En NRM-HA (`full_step_deg` 1.8, `gear_ratio` 300):

| Microsteps | Pulsos/grado | Quantum (canónico) |
|---:|---:|---:|
| 64 (canónico) | 10 666.67 | 1 |
| 32 | 5 333.33 | 2 |
| 16 | 2 666.67 | 4 |
| 8 (slew) | 1 333.33 | 8 |
| 4 | 666.67 | 16 |
| 2 | 333.33 | 32 |
| 1 | 166.67 | 64 |

### 2.1 Matriz por escenario (NRM-HA)

| Escenario | Resolución | Velocidad | Frecuencia STEP |
|---|---:|---:|---:|
| Tracking sideral | 64 | 0.004178 °/s | ≈ 44.6 Hz |
| Tracking + guiado (típico PHD2) | 64 | +0.1×–1× sideral | ≈ 49–89 Hz |
| Tracking + guiado (peor caso = `max_manual_dps`) | 64 | 1 °/s | ≈ 10.7 kHz |
| MoveAxis manual (joystick c/ tracking) | 64 | `max_manual_dps` 1 °/s | **≈ 10.7 kHz** |
| MoveAxis independiente (coarse) | 8 | 1 °/s | ≈ 1.33 kHz |
| Slew / GoTo (máximo) | 8 | `max_slew_dps` 6 °/s | ≈ 8.0 kHz |
| Slew (resolución más fina posible) | 16 | 6 °/s | ≈ 16.0 kHz |
| HOME | 8 | ≈ 6 °/s | ≈ 8.0 kHz |

### 2.2 BFT (`gear_ratio` 500, canónico 64, slew 8, `max_slew_dps` 4, `max_manual_dps` 1)

Pulsos por grado = `unidades_por_grado / quantum`:

| Microsteps | Pulsos/grado | Quantum (canónico) |
|---:|---:|---:|
| 64 (canónico) | 17 777.78 | 1 |
| 32 | 8 888.89 | 2 |
| 16 | 4 444.44 | 4 |
| 8 (slew) | 2 222.22 | 8 |
| 4 | 1 111.11 | 16 |

| Escenario | Resolución | Velocidad | Frecuencia STEP |
|---|---:|---:|---:|
| Tracking sideral | 64 | 0.004178 °/s | ≈ 74.3 Hz |
| Tracking + guiado (peor = `max_manual_dps`) | 64 | 1 °/s | ≈ 17.8 kHz |
| MoveAxis manual (c/ tracking) | 64 | 1 °/s | **≈ 17.8 kHz** |
| MoveAxis coarse | 8 | 1 °/s | ≈ 2.2 kHz |
| Slew / HOME | 8 | 4 °/s | ≈ 8.9 kHz |
| Slew fino | 16 | 4 °/s | ≈ 17.8 kHz |

### 2.3 Monturita (`gear_ratio` 4, canónico 128, slew 8, `max_slew_dps` 10, `max_manual_dps` 4)

| Microsteps | Pulsos/grado | Quantum (canónico) |
|---:|---:|---:|
| 128 (canónico) | 284.44 | 1 |
| 64 | 142.22 | 2 |
| 32 | 71.11 | 4 |
| 16 | 35.56 | 8 |
| 8 (slew) | 17.78 | 16 |

| Escenario | Resolución | Velocidad | Frecuencia STEP |
|---|---:|---:|---:|
| Tracking sideral | 128 | 0.004178 °/s | ≈ 1.2 Hz |
| MoveAxis manual (c/ tracking) | 128 | 4 °/s | ≈ 1.14 kHz |
| Slew / HOME | 8 | 10 °/s | ≈ 178 Hz |
| Slew fino | 16 | 10 °/s | ≈ 356 Hz |

Monturita (`gear_ratio` 4) tiene resolución canónica gruesa — 1 unidad canónica
≈ 12.66″ — y tasas de STEP despreciables para este análisis.

### 2.4 Motores 0.9° (futuros, REF02 §20)

Con `full_step_deg` 0.9 (400 pasos/vuelta), las tasas **se duplican** respecto de 1.8°:

| Montura | Escenario | Resolución | Velocidad | Frecuencia STEP |
|---|---|---|---:|---:|
| NRM-HA (`gear_ratio` 300) | Tracking sideral | 64 | 0.004178 °/s | ≈ 89.1 Hz |
| NRM-HA | Slew máximo | 8 | 6 °/s | ≈ 16.0 kHz |
| NRM-HA | MoveAxis manual | 64 | 1 °/s | ≈ 21.3 kHz |
| BFT (`gear_ratio` 500) | MoveAxis manual | 64 | 1 °/s | **≈ 35.6 kHz** |
| BFT | Slew máximo | 8 | 4 °/s | ≈ 17.8 kHz |

---

## 3. Techo de frecuencia y elección del tick

El generador emite **como máximo un pulso por tick**. Por lo tanto:

```text
frecuencia_máxima_sostenible = k × frecuencia_tick
```

donde `k` es el margen de seguridad que deja espacio para la recuperación de demoras
(REF02 §10). Con `k = 0.5` (conservador):

| Tick | Sostenible (k=0.5) | step_rate/tick (BFT 17.8 kHz) |
|---:|---:|---:|
| 10 kHz | 5 kHz | 1.78 (excede) |
| 20 kHz | 10 kHz | 0.89 (excede) |
| 40 kHz | 20 kHz | 0.445 (ok) |
| 80 kHz | 40 kHz | 0.2225 (holgado) |

**Conclusión:** 40 kHz es el punto óptimo para el hardware actual. El techo real de toda
la flota lo pone **BFT** con MoveAxis a resolución canónica (`max_manual_dps` 1 °/s)
≈ **17.8 kHz**; 40 kHz lo cubre con margen de recuperación (utilización 0.445 del tick).
20 kHz no alcanza para BFT (17.8 > 10 kHz sostenible). NRM-HA (10.7 kHz) y Monturita
(1.14 kHz) quedan holgados.

Con los futuros motores 0.9° el techo sube a ≈ 35.6 kHz (BFT MoveAxis @64), lo que
exige seleccionar 32 microsteps (≈ 17.8 kHz) o capar la velocidad, **no** subir el tick
— decisión de REF02 §15.

El tick **es** el techo de frecuencia del sistema: es la contrapartida deliberada de
renunciar al headroom de MHz de RMT.

---

## 4. Costo de CPU por tick

El ISR del generador no hace multiplicaciones ni divisiones de 64 bits (ver §5). Con
diferencias finitas, por eje y por tick:

- **Lineal (tracking):** `pos += delta1` → 1 suma de 64 bits.
- **Cuadrática (rampa):** `delta1 += delta2; pos += delta1` → 2 sumas.
- Comparación y, ocasionalmente, emisión de pulso.

Costo estimado por tick (ambos ejes, incluida la entrada/salida del ISR y un margen de
cache-miss):

| Magnitud | Estimación |
|---|---|
| Cuerpo ISR (2 ejes, lineal) | ≈ 30–60 instrucciones |
| Total con prólogo/epílogo | ≈ 100–150 instrucciones |
| Tiempo a 240 MHz | ≈ 0.5–1.0 µs |

Utilización de un núcleo:

| Tick | Período | CPU (peor caso 1 µs) |
|---:|---:|---:|
| 20 kHz | 50 µs | ≈ 2 % |
| 40 kHz | 25 µs | ≈ 4 % |
| 80 kHz | 12.5 µs | ≈ 8 % |

A 40 kHz el generador consume **≈ 4 % de un núcleo**, y la carga es **independiente de
la frecuencia de STEP** (el ISR corre siempre; solo cambia si ese tick concreto emite
pulso). Es decir: no hay forma de "sobrecargar" el procesador a estas tasas. La única
restricción real es que la tasa de STEP no supere el techo de la §3.

---

## 5. Tipos de datos por escenario

Todos los escenarios se resuelven con **una única representación uniforme**: punto fijo
`Q32.32` sobre `int64_t`. La tabla siguiente da la magnitud que cada escenario impone a
cada variable, para justificar que un solo formato basta.

### 5.1 Variables del generador (ISR) — `int64_t` Q32.32

| Variable | Rango en NRM-HA | Notas |
|---|---|---|
| `desired` (posición deseada) | ±3.84 M canónicos (±180°) | parte entera 32 bits: hasta ±2.15e9 → ±559 vueltas. Sin desborde |
| `executed` (posición ejecutada) | igual | avanza `quantum` por pulso, siempre múltiplo de `quantum` |
| `delta1` (velocidad por tick) | 0.0011 (tracking) … 1.6 (slew) canónicos/tick | cabe en la parte fraccionaria de Q32.32 con holgura |
| `delta2` (aceleración por tick²) | ≪ `delta1` | solo en rampas |
| `quantum_q32` (= `quantum << 32`) | 2³² … 64·2³² | constante por resolución activa, precomputada |
| contador de tick (monótono) | — | ver §5.4 |

### 5.2 Magnitudes por escenario (en NRM-HA, a 40 kHz)

| Escenario | quantum | step_rate | delta1 (canónico/tick) |
|---|---:|---:|---:|
| Tracking | 1 | 44.6 Hz | ≈ 0.00111 |
| Tracking + guiado | 1 | ≤ 10.7 kHz | ≤ 0.267 |
| MoveAxis manual | 1 | 10.7 kHz | ≈ 0.267 |
| MoveAxis coarse | 8 | 1.33 kHz | ≈ 0.267 (en 8·quantum) |
| Slew / HOME | 8 | 8 kHz | ≈ 1.60 |
| Slew fino | 16 | 16 kHz | ≈ 0.80 (en 16·quantum) |

Observaciones:

- `delta1` nunca pasa de ≈ 1.8 en el hardware actual (BFT slew @8): la parte entera de
  Q32.32 tiene margen de sobra, y la fraccionaria de 32 bits representa `0.00111` con
  ≈ 10 bits de sobra. Máximo `delta1` por montura: NRM-HA ≈ 1.6 (slew), BFT ≈ 1.78
  (slew), Monturita ≈ 0.071 (slew).
- La **dirección** va en el signo de `delta1`; `executed` y `desired` son posiciones
  absolutas firmadas.

### 5.3 Variables del planificador (tarea, no ISR)

El planificador puede usar `float`/`double` sin restricción (corre a baja frecuencia,
por comando o por trayectoria):

| Variable | Tipo | Notas |
|---|---|---|
| Selección de microsteps | `uint32_t` | RESOLUCIÓN anticipada (§15 de REF02) |
| Velocidades y aceleraciones | `double` | perfil, límites |
| Puntos de corte de segmentos | `double` | accel/cruise/decel |
| Valores iniciales `delta1`/`delta2` | `int64_t` Q32.32 | convertidos **una vez** al publicar la curva |
| `quantum`, `quantum_q32` | `int32_t`/`int64_t` | precomputados al cambiar resolución |

La conversión `double → Q32.32` se hace una sola vez por curva, con `round()`; el
`double` (mantisa 52 bits) representa el valor Q32.32 sin error apreciable.

### 5.4 Tiempo monótono y lectura sin tearing

- El ISR incrementa un contador de tick. A 40 kHz, un `uint32_t` envuelve en
  ≈ 29.8 h; un `uint64_t` no envuelve jamás (≈ 460 000 años).
- El ESP32-S3 es de 32 bits: **leer un `uint64_t` compartido con el ISR puede rasgarse
  (tearing)** — lo señala REF02 §19. Opciones, de más simple a más compleja:
  1. El planificador usa `esp_timer_get_time()` (µs, 64 bits, seguro) para duraciones y
     plazos; el ISR usa su propio tick sin compartirlo.
  2. Lectura del tick dentro de `portENTER_CRITICAL` (corto, sin latencia apreciable
     para el ISR si la sección es mínima).
  3. Un seqlock si se quiere evitar del todo el bloqueo.

  Para duraciones de PulseGuide (ms), cualquiera de las dos primeras es suficiente.

---

## 6. Precisión y desbordamiento

### 6.1 Error acumulado del tracking (la métrica que importa)

Con `delta1` en Q32.32, el error de redondeo por tick es ≤ 0.5 LSB = 2⁻³³ unidades
canónicas. Acumulado linealmente:

| Ventana | Ticks (40 kHz) | Error máx. (canónico) | En arco |
|---|---:|---:|---:|
| 1 hora | 144 M | ≈ 0.0168 | ≈ 0.006″ |
| 24 horas | 3.46 G | ≈ 0.403 | ≈ 0.136″ |

Son errores **matemáticos**, muy por debajo del error mecánico (backlash, error
periódico, alineación polar) y corregidos por PHD2. Q32.32 es suficiente.

Los valores "en arco" usan la unidad canónica de NRM-HA (0.3375″). El error en unidades
canónicas es idéntico en las tres monturas (≈ 0.0168/hora) y queda siempre muy por
debajo de un quantum (NRM-HA 0.3375″, BFT 0.2025″, Monturita 12.66″).

El "diente de sierra" instantáneo (retardo entre `desired` y `executed`) es < `quantum`
= 0.3375″ en tracking (igual que hoy).

### 6.2 Desbordamiento

- `desired`/`executed` Q32.32: parte entera 32 bits = ±2.15e9 canónicos = ±559 vueltas
  en NRM-HA. Los límites mecánicos (±180°) dejan holgura de 3 órdenes de magnitud. **No
  hay desborde**, y el firmware no deja crecer la posición indefinidamente (está
  acotada por límites).
- `delta1`/`delta2`: magnitudes < 16. Sin riesgo.
- `quantum_q32` máximo (64·2³² = 2³⁸) cabe en `int64_t`. Sin riesgo.
- Contador de tick `uint64_t`: no envuelve.

### 6.3 Por qué no Horner en el ISR

La evaluación directa (`a + t·(b + t·(c + t·d))`) necesita multiplicación de 64 bits.
El Xtensa LX7 no tiene 64×64 en hardware: se resuelve por `libgcc` (decenas de ciclos,
más presión de stack y jitter). Las **diferencias finitas** lo reducen a sumas de 64
bits (2 instrucciones en Xtensa, `ADDN`+`ADDC`), que sí son nativas y baratas. Por eso:

- **ISR:** diferencias finitas, solo sumas/restas y comparaciones.
- **Planificador / tests:** Horner como referencia independiente para validar.

El caso **lineal** (tracking) con `delta2 = 0` es exacto en diferencias finitas: no hay
deriva.

---

## 7. Forma concreta del generador (pseudo-código ISR)

```c
/* Por eje, una vez por tick. Todo en int64_t Q32.32. Sin multiplicar ni dividir. */
if (curva_activa) {
    if (es_cuadratica) {
        delta1 += delta2;          /* aceleración                          */
    }
    desired += delta1;             /* avance matemático                    */

    err = desired - executed;      /* ambos Q32.32                         */

    if (err >= +quantum_q32) {
        dir_forward();             /* fija DIR antes del flanco de STEP    */
        step_pulse();              /* flanco HIGH, luego LOW               */
        executed += quantum_q32;
    } else if (err <= -quantum_q32) {
        dir_reverse();
        step_pulse();
        executed -= quantum_q32;
    }
}
```

Invariantes que el ISR debe respetar:

- **Sin multiplicación/división de 64 bits** (solo sumas/restas/comparaciones).
- **Sin UART, sin asignación, sin bloqueo** (REF02 §4.2).
- **DIR se fija antes del flanco ascendente de STEP**, dentro del mismo tick, y se
  mantiene durante el pulso.
- **Cruce por cero:** al invertir dirección, `desired` y `executed` deben cruzar cero
  juntos y el acumulador no debe emitir un paso espurio. El signo del pulso emitido
  sigue al signo de `err`/`delta1`, no a un estado de dirección persistente.
- **Un solo pulso por tick y por eje.**

---

## 8. Resumen de decisiones recomendadas

| Decisión | Valor | Justificación |
|---|---|---|
| Frecuencia de tick | **40 kHz** | cubre el techo real 17.8 kHz (BFT MoveAxis) con margen de recuperación, ≈ 4 % CPU |
| Formato de posición | **Q32.32 (`int64_t`)** | uniforme para todos los escenarios; precisión 0.006″/hora; sin desborde |
| Evaluación en ISR | **Diferencias finitas** | solo sumas de 64 bits; sin `libgcc`; lineal exacto |
| `quantum` | `int32_t` precomputado, `quantum_q32` `int64_t` | constante por resolución, cero costo en ISR |
| Microsteps en el tiempo | **anticipados, constantes por trayectoria** | evita reconfigurar MRES por UART en movimiento (REF02 §15) |
| Tiempo monótono | `uint64_t` tick en ISR; `esp_timer_get_time()` en planificador | evita tearing sin mecanismo extra |
| Margen de emisión | `k = 0.5` (máx sostenible = 0.5 × tick) | garantiza la recuperación de demoras de §10 |

---

## 9. Pendiente

- Medir el tiempo real del ISR en ESP32-S3 (objetivo < 1 µs) antes de comprometer el
  valor de tick; es el único dato que hoy es estimación y no medición.
- Repetir la matriz de §2 para el perfil BFT y Monturita en su propia validación, y
  para los motores 0.9° cuando se incorporen.
- Confirmar la tasa de guiado real (PHD2) para fijar el peor caso "tracking + guiado"
  con un número medido en lugar de acotarlo por `max_manual_dps`.
