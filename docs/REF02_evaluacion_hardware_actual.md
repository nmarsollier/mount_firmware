# REF02 — Evaluación frente al hardware actual

**Proyecto:** mount_firmware
**Tipo:** Opinión técnica / evaluación (no es una decisión de diseño ni un contrato).
**Documento evaluado:** `docs/REF02_motion_math_refactor.md`
**Fecha:** 29 de noviembre de 2026
**Estado:** Análisis estático sobre el perfil de hardware real y el código actual; no valida el experimento físicamente.

---

## 1. Alcance

Este documento evalúa si la arquitectura propuesta por REF02 (generador de movimiento
por curvas matemáticas temporales, sustituyendo RMT por un timer de hardware) tiene
sentido para esta montura con el hardware actualmente en producción.

Las conclusiones se derivan de:

- `docs/REF02_motion_math_refactor.md`
- `docs/REF01_motion_executor_refactor.md`
- `docs/satelital_tracking/Plan_Global_Mount_Firmware.md`
- Los perfiles reales: `profile_nrm_ha.c`, `profile_bft.c`, `profile_monturita.c`
- El código de motores vigente (`motors_motion_task.c`, `motors_rmt.c`,
  `motors_axis_exec.c`)

Los valores de configuración se referencian por su símbolo en el perfil
(`full_step_deg`, `gear_ratio`, `canonical_microsteps`, `slew_microsteps`,
`max_slew_dps`, `max_manual_dps`). Las frecuencias de STEP que aparecen más abajo son
resultados derivados, no configuraciones duplicadas.

---

## 2. Veredicto corto

**Sí, tiene sentido — y esta montura es un caso casi ideal para la arquitectura que
propone REF02.** Las tasas de STEP reales de este hardware son tan bajas que RMT está
sobredimensionado, y el generador por timer+curva elimina exactamente la complejidad
que hoy causa fricción (batches, drenajes, pulsos comprometidos).

La advertencia central: **es el refactor de mayor riesgo de los dos, y su valor solo
se materializa si REF01 ya dejó un ejecutor unificado donde enchufar el nuevo
generador físico.** Por eso el orden REF01 → REF02 del plan es correcto y no debe
invertirse.

---

## 3. Factibilidad técnica: los números mandan

Con el hardware actual (`full_step_deg` = 1.8° para las tres monturas):

| Caso | Microsteps | Velocidad | Frecuencia STEP |
|---|---:|---:|---:|
| Tracking sideral (NRM-HA) | 64 | 0.004178 °/s | ≈ 44.6 Hz |
| Slew máximo (NRM-HA) | 8 | 6 °/s | ≈ 8.0 kHz |
| MoveAxis manual (NRM-HA) | 64 | 1 °/s | ≈ 10.7 kHz |
| MoveAxis manual (BFT) | 64 | 1 °/s | **≈ 17.8 kHz** |
| Slew (BFT) | 8 | 4 °/s | ≈ 8.9 kHz |
| MoveAxis manual (Monturita) | 128 | 4 °/s | ≈ 1.14 kHz |
| Slew (Monturita) | 8 | 10 °/s | ≈ 178 Hz |

Dos conclusiones importantes:

1. **La tasa de STEP más alta no es el slew, es MoveAxis manual a resolución canónica.**
   REF02 §13 conserva el microstepping activo durante el joystick con tracking y limita
   a `max_manual_dps`. El techo de toda la flota lo pone **BFT**: `gear_ratio` 500 lo
   hace 1.67× más denso en pulsos que NRM-HA, de modo que 1 °/s a 64 microsteps ≈
   17.8 kHz (NRM-HA ≈ 10.7 kHz, Monturita ≈ 1.14 kHz). Calibrar el experimento solo
   contra el slew deja corto el caso más exigente.

2. **Esto define el reloj.** El generador emite máx. 1 pulso/tick, así que el tick **es**
   el techo de frecuencia de STEP del sistema. Con el techo real de 17.8 kHz: 10 kHz y
   20 kHz no alcanzan (sostenible con margen k=0.5 = 5 kHz y 10 kHz); 40 kHz da un
   sostenible de 20 kHz → cubre 17.8 kHz con margen de recuperación y sigue costando
   < 5 % de un núcleo. Se recomienda arrancar el experimento en 40 kHz y no tratar
   10/20/40 kHz como equivalentes.

### 3.1 Aritmética de punto fijo

La aritmética Q32.32 es más que suficiente para este hardware:

- En NRM-HA, 1 µstep a 64 microsteps ≈ 0.34″ de arco.
- El rango mecánico completo (±180° ≈ 3.84 M µsteps) entra holgado en la parte entera
  de 32 bits.
- El error de truncado de la velocidad de tracking por tick (≈ 0.00223 µstep/tick a
  20 kHz) acumulado durante una hora da ≈ 0.006″. Despreciable.

### 3.2 Jitter

El jitter es la objeción clásica a reemplazar RMT por timer ISR, pero para *este*
hardware es un no-problema:

- A 44.6 Hz el período es ≈ 22.4 ms: incluso 1 µs de jitter es ≈ 0.004 %.
- A 8 kHz el período es 125 µs y el slew no es para imagen.

El riesgo de jitter solo aparece al intentar tasas altas de STEP, que no es este caso —
siempre que se use un timer de hardware (GPTimer ISR) y no `esp_timer` (que corre en
una tarea, no en un ISR real).

---

## 4. Pros

- **Elimina la fuente real de complejidad.** Hoy `motors_motion_task.c` (≈ 67 KB) +
  `motors_rmt.c` (≈ 20 KB) administran batches, ping-pong, drenaje,
  "comprometido vs confirmado", invalidación de movimientos planificados y
  recuperación de fallos RMT. Todo eso existe *por el mecanismo de emisión*, no por
  requisitos funcionales (REF02 §2 lo expresa bien). REF02 lo hace desaparecer por
  diseño.
- **La contabilidad "exactamente una vez" se vuelve trivial y más fuerte.** En RMT
  existe la categoría "pulso emitido al hardware pero aún no confirmado"; con el
  generador matemático esa categoría no existe: `executed_position` solo avanza cuando
  se emite físicamente el pulso. Es una garantía *mejor*, no solo "más simple". Conviene
  declararlo como invariante explícito.
- **PulseGuide deja de ser un parche.** El overlay aditivo `v = v_tracking + v_guide`
  sin reiniciar el ejecutor es justo lo que PHD2 necesita, y la resolución de duración
  (1 tick = 25–50 µs) es mejor que la granularidad típica del enfoque actual. La
  precisión de guiado debería *mejorar*.
- **STOP trivial**: sin transmisiones futuras comprometidas no hay drenaje que hacer.
  El patrón "cancelar desplazamiento pendiente" (REF02 §18) es correcto.
- **Testeabilidad**: curvas de punto fijo y el comparador `error ≥ quantum` son
  funciones puras, host-testables, alineadas con la cultura de suite host del proyecto.
- **Futuro**: satélites/cometas/ISS pasan a ser "cambiar la pendiente de una curva",
  no una máquina nueva.

---

## 5. Contras / riesgos

- **Riesgo de regresión en la zona más sensible.** Se acaba de perseguir una deriva
  física (≈ 10° RA / 8° DEC) en MA04. Meter un generador nuevo justo ahí, antes de tener
  BASE01 cerrada, confundiría causa raíz. El plan ya lo evita (REF02 post-BASE01):
  respetar ese orden a rajatabla.
- **El techo de frecuencia = tick.** Se pierde el headroom de MHz de RMT
  deliberadamente. Hoy sobra, pero hay dos presiones futuras:
  1. Los motores 0.9° que el propio REF02 §20 da por "previstos" **duplican** la tasa
     de STEP (el slew a 6 °/s pasa de ≈ 8 kHz a ≈ 16 kHz).
  2. Pasadas rápidas de satélite.

  La salida correcta es bajar microsteps (ya en REF02 §15), pero hay que fijarlo como
  invariante impuesto por el planificador, no como nota.
- **La recuperación de demoras (REF02 §10) tiene una condición oculta.** "Recuperar lo
  más rápido posible" solo funciona si la tasa programada deja margen sobre el tick. Si
  un movimiento corre cerca de la tasa de tick, una demora de CPU se vuelve
  irrecuperable. Hay que clavar: `tasa_emisión_máxima ≤ k × tick_rate`, con `k`
  definido (ej. 0.5). Sin eso, §10 y §5 se contradicen silenciosamente.
- **Dos puntos de implementación que siempre muerden**, que el doc toca pero no nombra
  como invariantes:
  - **Inversión de dirección**: al cruzar cero (MoveAxis o PulseGuide negativo), el
    acumulador fraccional y la posición deben cambiar de signo juntos, sin pulso espurio
    ni paso perdido. Es el bug clásico de este generador.
  - **Diferencias finitas vs Horner**: el ISR no debe hacer multiplicaciones de 64 bits
    (Xtensa no tiene 64×64 nativo → llamadas a libgcc = jitter y presión de stack).
    Diferencias finitas = 1–2 sumas. Y para tracking lineal (delta2 = 0) son *exactas*,
    así que el caso crítico no tiene deriva.
- **Desajuste de motor en el doc**: REF02 §20 y la tabla de §17 hablan de motores 0.9°
  (400 pasos), pero el hardware físico y los perfiles son 1.8° (`full_step_deg` = 1.8).
  La arquitectura escala desde el perfil (correcto), pero la validación física de §23
  debe correr sobre el perfil 1.8° real, no dejar que el experimento quede afinado solo
  contra la tabla de 0.9°.

---

## 6. Mejoras propuestas (priorizadas)

1. **Declarar el invariante de velocidad máxima emitible** y que el planificador clave
   la velocidad a él: `max_step_rate ≤ k × tick_rate`, con `k` explícito y con margen
   para recuperación. Es el que hace que §5 y §10 sean coherentes.
2. **Fijar el mecanismo de timer** (GPTimer ISR vs `esp_timer`). El jitter es criterio
   de aceptación (REF02 §23) y ambos tienen perfiles distintos. Elegir GPTimer ISR y
   medir; no dejarlo abierto.
3. **Comprometer diferencias finitas en el ISR** y Horner como referencia de
   test/planificador. Además: caso especial "lineal" (tracking) con delta2 = 0, sin
   drift y sin multiplicaciones.
4. **Nombrar el invariante de cruce por cero** (signo del acumulador y de la posición
   cambian juntos; sin pulso en el cruce). Ya está implícito en "continuidad de
   MoveAxis", pero debería ser explícito.
5. **Recalcular el techo con MoveAxis a resolución canónica en toda la flota** — el
   máximo real es BFT ≈ 17.8 kHz (`gear_ratio` 500), no NRM-HA ≈ 10.7 kHz ni el slew.
   Es el número que define el tick mínimo y hoy el doc no lo menciona.
6. **Cuantificar el presupuesto de jitter en §23** con números objetivo (p. ej.
   tracking < 1 ms/pulso, slew < 5 µs), para que "pasa/no pasa" no sea a ojo.
7. **Declarar "contabilización exactamente una vez" como invariante del nuevo
   generador** y señalar que es *más fuerte* que la de RMT, no una simplificación que
   la pierde.
8. **Definir el destino del resto fraccional en STOP y en transición de MRES**
   (conservarlo: es < 1 quantum, pero hay que decidirlo para no tener creep
   sub-quantum).
9. **Validación física explícita sobre perfil 1.8°** antes de confiar en la tabla de
   0.9°, y anotar que el swap a 0.9° duplica la tasa de STEP (impacta el presupuesto
   del tick).

---

## 7. Opinión de fondo

REF02 es la mejor dirección de arquitectura para este firmware: convierte la fuente de
verdad del movimiento de "secuencia de pulsos" a "posición en función del tiempo", y
todo lo que hoy son parches (PulseGuide, acumulación fraccional, cambios de MRES, STOP,
recuperación) se vuelve un único modelo matemático.

La hipótesis del doc (REF02 §29) de que esto da un firmware *más sencillo y verificable*
es, a juicio de este análisis, correcta — con el matiz de que no es gratis: reemplaza
complejidad *procedural* (buffers) por complejidad *numérica* (punto fijo, diferencias
finitas, cruce por cero), que es más fácil de probar pero igual hay que hacerla bien.

Mantenerlo como **experimento en rama, dependiente de REF01 y con criterio de
aceptación explícito** (seguridad → precisión astronómica → suavidad → compatibilidad →
simplicidad → rendimiento, REF02 §24) es la postura correcta. No adoptarlo antes de que
REF01 deje un ejecutor unificado estable, ni mezclarlo con el cierre de MA04. Si el
experimento mostrara que el jitter del timer degrada el guiado en PHD2, la salida de
reversa ya está prevista (REF02 §27.5: conservar REF01) — no hay camino bloqueante.

## 8. Mantenibilidad y mantenimiento asistido por IA

Un criterio que suele quedar fuera de la lista de REF02 §24 y que aquí pesa mucho: qué
tan bien modela y corrige un agente de IA (o un humano nuevo en el código) cada
estrategia.

- **La nueva es mucho más fácil de modelar.** Su modelo mental es matemático y
  compacto: *la posición deseada avanza según una curva; se emite un pulso cuando el
  error llega a un quantum*. Es un core loop de ~10 líneas con 4–5 variables. La actual
  es una máquina de estados operativa (batches, doble buffer, callbacks `tx_done`,
  drenaje, DIR) que hay que reconstruir entera para corregir cualquier parte.
- **Los bugs quedan localizados y testeables.** En la nueva, un defecto se manifiesta
  como deriva, paso espurio en el cruce por cero u overflow de punto fijo: arreglos de
  pocas líneas, verificables con un test host contra referencia independiente. En la
  actual, un defecto se reparte entre canal RMT, doble buffer, drenaje y contabilidad,
  y exige semántica de hardware (símbolos RMT, DMA, ciclo de vida del canal).
- **Menos estado y menos concurrencia** (≈ 6 campos por eje y un solo punto de
  sincronización) reducen la superficie donde introducir una condición de carrera.

Concreto para este proyecto: la deriva de MA04 tiene cuatro hipótesis según el
Plan_Global (emisión RMT, contabilidad, transición MRES/chopper, pérdida mecánica). La
nueva estrategia **colapsa dos de las cuatro por diseño** (no hay comprometido-vs-
confirmado ni codificación de batches), reduciendo el espacio de búsqueda antes de
depurar.

Matices: la actual lleva contexto acumulado (probada y con invariantes comentadas) y
puede corregirse, pero cada corrección es cara en atención; la nueva concentra el riesgo
en un único ISR chico y puro, que es el caso ideal para un agente. Esto habla de
*modelabilidad*, no de corrección física: el backlash y el jitter son los mismos en
ambas. Se propone tomarlo como criterio de decisión junto a seguridad y precisión
(REF02 §24).

---

## 9. Pendiente

- REF02.1 (análisis matemático formal): desarrollado en
  `docs/REF02_analisis_numerico.md` — microsteps, carga de CPU, precisión,
  desbordamientos y tipos de datos por escenario.
- Medir el tiempo real del ISR en ESP32-S3 (objetivo < 1 µs) para confirmar el tick
  recomendado de 40 kHz.
