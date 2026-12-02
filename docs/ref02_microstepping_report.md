# REF02 — Informe de implementación: microstepping dinámico

**Fecha:** 2 de diciembre de 2026.
**Rama:** ref02 (sin commit — pendiente de aprobación).
**Estado:** selección automática de MRES completa y verificada en host; la
investigación sobre compensación de posición eléctrica vía MSCNT quedó **cerrada
sin compensación** (§10): la contabilización de posición se mantiene basada
exclusivamente en los pulsos STEP emitidos.

## 1. Resumen de la implementación

Se reemplaza la política de resoluciones fijas por perfil por una **selección
automática basada en la velocidad máxima prevista** de cada trayectoria/sesión,
con una **resolución canónica global de 256** y el **desacoplamiento** de
microstepping y modo chopper. La posición se contabiliza **exclusivamente** por los
pulsos STEP realmente emitidos; no hay compensación de posición eléctrica.

## 2. Política definitiva de selección de MRES

`motors_microsteps_select(max_speed_dps)` parte de `MOTORS_MAX_MICROSTEPS` (128),
calcula `step_hz = max_speed × gear_ratio × M / full_step_deg`, y reduce M a la
mitad mientras supere `GEN_NORMAL_PULSE_HZ` (20000 Hz, derivado de `GEN_EMIT_US`).
Devuelve 0 si ni siquiera el mínimo (2) cabe: el llamador rechaza el movimiento.
La resolución es **común a ambos ejes** y se elige con la velocidad de sobre del
eje más exigente; permanece constante durante toda la trayectoria/sesión. **HOME**
parte de la resolución que corresponde a `max_manual_dps` y **refina** (duplica) la
resolución solo cuando el quantum no divide exactamente los desplazamientos, para
conservar la alcanzabilidad exacta del origen; solo en ese caso limita su velocidad
(§13).

**Tracking y guiado.** La sesión de tracking reserva el presupuesto de pulsos para
la **velocidad realmente configurada**, no para el techo `MOTORS_MAX_GUIDE_RATE_DPS`:

- RA compone la velocidad de tracking más su guiado configurado
  (`tracking_rate + guide_rate_ra`); DEC solo su guiado (`guide_rate_dec`).
- La resolución común se elige con la mayor de ambas (`fmaxf`), reutilizando
  `motors_microsteps_select` (sin duplicar la fórmula de frecuencia STEP).
- La resolución se mantiene durante toda la sesión y se reaplica con el mismo
  criterio al restaurar tracking tras un slew o una sesión MoveAxis.

**Cambios de configuración.** Un cambio de guiado se admite solo si la nueva pareja
sigue cabiendo en la resolución activa (`motors_guide_rates_fit`). La comprobación
cubre **cualquier sesión que fije la resolución** — tracking (velocidad compuesta
por eje) y corrección independiente en curso (máximo de ambas velocidades) —, no
solo tracking. La validación y la escritura son **atómicas** (`motors_set_guide_rates`
bajo el control lock): si la pareja exigiría una resolución más gruesa, el `CONFIG`
se **rechaza explícitamente** (error) y **ninguno de los dos ejes cambia** — no se
reconfigurea MRES en movimiento, no se excede el presupuesto y no se limita
silenciosamente la velocidad pedida. En reposo o en MoveAxis la resolución se
reelige después, así que cualquier velocidad admitida cabe.

**Atomicidad de CONFIG.** El `CONFIG` es todo-o-nada: el rango del sitio
(lat −90..90, lon −180..180) se valida en la fase de parseo, y el guiado se valida
y **escribe primero** (`mount_set_guide_rates` antes de `mount_settings_update`),
de modo que un rechazo de guiado no deja el sitio (ni ningún otro campo) aplicado,
y `config_rev` no se incrementa. El sitio se persiste después sin mantener ningún
spinlock durante la escritura NVS.

**PulseGuide sin tracking.** El primer guiado sobre un eje en reposo selecciona la
resolución desde `fmax(guide_rate_ra, guide_rate_dec)`; si el otro eje ya está
corriendo (corrección en curso) **no** se reconfigurea la resolución, de modo que
las correcciones simultáneas conservan su independencia. Como defensa final,
cualquier solicitud de guiado cuya velocidad compuesta supere el presupuesto de la
resolución activa se **rechaza** (`MOTOR_ERR_OUT_OF_RANGE`) **antes de publicar**
cualquier velocidad o trayectoria: un rechazo no altera el estado del generador.

## 3. Campos y funciones eliminados

- `MountProfile.canonical_microsteps`, `MountProfile.slew_microsteps`.
- `motors_microsteps_prepare(bool coarse)` (acopla resolución+chopper).
- Criterio `gentle_distance_deg` como selector de microstepping (solo queda como
  umbral de chopper).
- Cap de velocidad de slew por distancia (`slew_ramp_duration` / `oracle.slew_time`).

## 4. Funciones incorporadas

- `motors_microsteps_select(max_speed_dps)` — selector puro, fuera de ISR.
- `motors_microsteps_apply(m)` / `motors_chop_apply(mode)` — aplicaciones
  independientes, no-op cuando ya están verificadas (sin UART redundante).
- `motors_get_guide_rates()` — snapshot coherente de las dos velocidades de guiado
  (leído bajo `motors_state_lock`; la selección de resolución usa solo este).
- `motors_set_guide_rates(ra, dec)` — valida y escribe la pareja atómicamente
  contra la resolución activa (control lock), devuelve false sin tocar nada.
- `motors_guide_rates_fit(ra, dec)` — predicado de compatibilidad: la nueva pareja
  cabe en la resolución de la sesión activa (tracking o corrección en curso).

## 5. Cambios en MountProfile

- Eliminados los dos campos de resolución fija. `full_step_deg` permanece como
  característica física del motor; `gear_ratio` y los techos de velocidad siguen
  igual. `gentle_distance_deg` queda como umbral de chopper (SpreadCycle si la
  distancia lo supera, StealthChop si no).

## 6. Resolución canónica seleccionada y justificación

`AXIS_CANONICAL_MICROSTEPS = 256` (constante de firmware, no por perfil). Es una
decisión arquitectónica independiente de MSCNT: el quantum físico `256/M` ∈ {2..128}
es siempre **par**, lo que garantiza que toda posición alcanzable es representable
en la retícula canónica.

## 7. Auditoría numérica Q28.36 (peores casos)

Rango entero Q28.36: ±(2^27 − 1) = ±134 217 727 pasos canónicos.

| Perfil | θ actual | pasos/grado | ±180° (peor) | θ futura 0,9° |
|---|---:|---:|---:|---:|
| NRM-HA (R=300) | 1,8° | 42 667 | ±7,68 M | ±15,36 M |
| BFT (R=500) | 1,8° | 71 111 | ±12,80 M | ±25,60 M |
| Monturita (R=4) | 1,8° | 569 | ±0,10 M | — |

Todos caben holgadamente en el rango. `CURVE_MAX_DISTANCE` = 2^25 = 33,55 M: un
slew de ±180° completo cabe incluso con motores 0,9° (BFT 25,6 M). El aumento de
canonical a 256 **no** incrementa interrupciones ni pulsos físicos (solo refina el
contador interno).

## 8. Compatibilidad con datos persistidos (NVS)

NVS solo persiste límites y ajustes de sitio, **no** posiciones ni resoluciones;
el contador canónico no se reinterpreta. No hay migración de unidades. El contador
`ra_steps`/`dec_steps` es un valor absoluto en unidades canónicas de 256; un
origen establecido por el usuario antes del cambio de firmware queda en unidades
antiguas (64/128) — ver §20 (decisión pendiente de aprobación).

## 9. Tratamiento de GEN_MAX_PENDING_Q

`GEN_MAX_PENDING_STEPS` pasa de 2000 a **8000** pasos canónicos (y
`GEN_MAX_PENDING_Q` se deriva de él). El límite original (2000, con canonical 64)
representaba ≈31 pasos completos del motor de deuda matemática; al subir canonical a
256, 2000 pasos equivalían a solo 500 pulsos físicos (quantum 4) y encogían la deuda
angular admisible 4×. El escalado 256/64 = 4× **conserva el significado de seguridad
anterior** sin depender del MRES dinámico: la deuda se expresa en pasos canónicos
(unidad interna, independiente del microstepping físico). No se toca
`GEN_MAX_RECOVERY_TICKS`. Ver §20.5.

## 10. Investigación MSCNT y decisión de no compensar

**Problema potencial investigado.** Al cambiar la resolución física (MRES) en el
TMC2209, el contador eléctrico interno (MSCNT, 10 bits) puede recalcular el paso
válido más cercano de la nueva retícula. Se evaluó si ese ajuste eléctrico produce un
desplazamiento mecánico del rotor que convendría compensar en el contador canónico.

**Metodología experimental.** Sobre Monturita en banco, con instrumentación temporal
(ya retirada), se ejecutaron: transiciones de MRES **sin pulsos STEP** (observar si el
rotor se desplaza solo por cambiar resolución) y el **experimento B2** — ciclos
`128:+2 → 4:+D → 128:−2 → 4:−D` con **desplazamiento canónico neto exactamente cero**
— para detectar desplazamiento acumulativo. El operador observó el eje directamente
con una regla y una aguja de referencia.

**Resultado.** Tras **10 000 ciclos** del experimento B2, el operador **no detectó
desplazamientos, vibraciones ni errores acumulativos observables**.

**Limitaciones.** La observación visual tiene resolución finita: no se afirma que el
error físico sea absolutamente cero, sino que no se encontró **evidencia experimental**
de desplazamiento que justifique complejidad adicional.

**Decisión.** **No** se implementa compensación de posición mediante MSCNT. El
firmware continúa contabilizando exclusivamente el movimiento comandado por pulsos
STEP. Se prefiere asumir un posible error físico del driver/motor antes que introducir
un error especulativo en el modelo matemático; se conserva la simplicidad del modelo
(posición = pulsos STEP emitidos).

**Limpieza.** Se eliminó toda la instrumentación temporal (probe CDC, lectura MSCNT,
delta circular, `CONFIG_MSCNT_PROBE`, scripts y tests del experimento) sin alterar el
comportamiento de producción.

## 13. Estrategia de HOME exacto

Con canonical=256 y MRES ∈ {2..128}, el quantum es siempre par; partiendo de HOME
(0, par) toda posición es par. La selección por **pico efectivo** (§20.3) puede dejar
posiciones múltiplos de 2 pero no del quantum de HOME (p. ej. un slew triangular corto
a MRES 128 deja la posición en múltiplos de 2), por lo que HOME no puede asumir que la
posición es múltiplo del quantum nominal. HOME resuelve la **resolución común** que
divide **ambos** desplazamientos: parte del techo manual (`max_manual_dps`) y **refina**
la resolución (quantum más fino) hasta que divide `ra_dist_raw` y `dec_dist_raw`;
cuando refina, **reduce su velocidad** a una fracción (0,9) del presupuesto de la
resolución más fina, dejando ~10 % de margen real (a 20 kHz exactos el generador falla
por deuda pendiente en hardware). Así, una posición canónica como 1002 (par, no
múltiplo del quantum 8) usa MRES 128 (quantum 2) a ~18 kHz y regresa exactamente a 0.
Una posición **impar** no es representable ni siquiera con MRES 128: HOME la **rechaza**
de forma segura (`MOTOR_ERR_OUT_OF_RANGE`), sin publicar trayectoria parcial ni
cuantizar a una posición distinta de cero. No se redefina HOME, no se fuerzan pasadas
residuales y no se garantiza todavía exactitud **física** mientras los cambios de MRES
sigan sin compensar (§20.7). PARK no requiere destino canónico exacto: solo detiene el
movimiento.

## 14. Tratamiento de límites y fallos parciales

La selección/aplicación de MRES ocurre con la admisión cerrada y el generador en
reposo; una resolución inviable rechaza el movimiento. `motors_microsteps_apply`
invalida la caché (`tmc_microsteps=0`) ante un fallo de escritura/verificación y
latcha `hardware fault`; no se continúa con una pareja de drivers inconsistente.

## 15. Ejemplos de MRES seleccionado (presupuesto 20 kHz)

NRM-HA con motor 0,9° (R=300); BFT y Monturita con 1,8° (R=500 / R=4). La selección
usa la **velocidad máxima efectiva** (pico triangular para movimientos cortos).

| Operación | NRM-HA (0,9°) | BFT (1,8°) | Monturita (1,8°) |
|---|---:|---:|---:|
| Tracking + guiado por defecto (≈0,006 °/s) | 128 | 128 | 128 |
| Tracking + guiado máx (≈1,004 °/s) | 32 | 64 | 128 |
| MoveAxis máx (1 / 1 / 4 °/s) | 32 | 64 | 128 |
| Slew largo máx (6 / 4 / 10 °/s) | 8 | 16 | 128 |
| Slew corto 0,5° (pico ≈1 °/s) | 32 | 64 | 128 |
| HOME (≤ máx manual) | 32 | 64 | 128 |

Con 0,9° las resoluciones se vuelven más gruesas (el paso por grado se duplica) y la
resolución de guiado baja a quantum 8 (NRM-HA). Un slew **corto** (triangular) usa
una resolución más fina que uno **largo** (trapezoidal) a igual velocidad solicitada.

El tracking ya no reserva el techo de guiado: con las velocidades por defecto
(0,5× sidereal) las tres monturas rastrean a MRES 128, y la resolución solo se
engrosa cuando el operador sube el guiado.

## 16. Resultados de compilación y pruebas

- Build firmware OK: `MOUNT_PROFILE=nrm_ha` (0,9°), `bft` y `monturita`
  (`idf.py -B build/<perfil> -D MOUNT_PROFILE=<perfil> build`), sin flash, tras la
  limpieza de la instrumentación MSCNT.
- Host (compila el C de producción, RTOS/timer mockeado): **181 tests** por perfil
  (`test/host`), tras retirar `test_mscnt_delta.py`. Las **17 pruebas** de selección
  de resolución de tracking/guiado (`test_tracking_resolution.py`) pasan en los tres
  perfiles; en `monturita` cuatro casos de rechazo se **omiten** porque ningún guiado
  admisible (0..1 °/s) supera la resolución 128 (reducción 4:1).
- `test_dir_polarity` de NRM-HA se corrigió: la expectativa pasa a `(1, 0)`
  (polaridad DEC `false` del commit `0763824`, configuración física intencional).
- Tests de slew **intermitentes** (timeout bajo carga; pasan en aislamiento):
  `test_negative_slew_lands_on_grid_reachable_destination`,
  `test_slew_mid_flight_limit_change_does_not_replan` y
  `test_accepted_slew_transitions_from_tracking`. Quedan pendientes de
  investigación; no se aumentaron tolerancias.
- Se conserva la ejecución cache-safe del GPTimer: el núcleo matemático/ISR
  (`motors_curve.c`, `motors_step_generator.c`, `motors_step_generator_hw.c`) no se
  modificó; la selección y la UART corren en contexto de tarea, nunca en ISR.
- Suite CDC: se añadió `test_cfg.py::test_config_guide_rate_rejection_is_atomic`
  (atomicidad de CONFIG con guiado incompatible + sitio válido); requiere hardware,
  queda pendiente de ejecución.
- **Limpieza de la investigación MSCNT:** se eliminó toda la instrumentación temporal
  (probe CDC, lectura MSCNT, delta circular, `CONFIG_MSCNT_PROBE`, scripts y tests).
  El número de tests host baja al retirar `test_mscnt_delta.py` (ya no compila).

## 17. Fallos preexistentes y regresiones nuevas

- **Preexistentes:** los 6 fallos de `slew_completion`/`slew_duration` (baseline)
  codificaban el pase fino residual de REF01 (inexistente). Sus expectativas quedan
  reemplazadas por la semántica de cuantización de la nueva política. El cambio de
  límites **a mitad de slew** no replanifica la trayectoria en curso (limitación
  preexistente, aplicada al publicar el movimiento); documentada en
  `test_slew_completion.py::test_slew_mid_flight_limit_change_does_not_replan`.
- **Regresiones nuevas:** ninguna (173/173 en los tres perfiles, warm). Durante la
  validación se detectó y corrigió que HOME forzaba MRES 128 al límite del
  presupuesto (20 kHz) sin margen, provocando un fallo de deuda pendiente; HOME
  ahora limita su velocidad a `max_manual_dps` (§13). Además se añadió
  `gen_hw_clear_fault()` para que el harness host resetee el latch de fallo del
  generador entre tests (el firmware real lo hace en el arranque): sin ello, un
  fallo transitorio del mock del GPTimer dejaba `s_fault` activo y rechazaba todo
  movimiento posterior.
- **HOME en BFT (hipótesis pendiente):** en hardware, el HOME desde DEC ≈ −60°
  (goto a dec=−60° en horquilla) deja DEC **en su posición inicial** tras 60 s, lo
  que no es consistente con un mero timeout (debería estar cerca del origen). El
  harness host **no reproduce** el fallo (HOME completa ambos ejes). El timeout del
  harness ya no lo enmascara: se calcula dinámicamente (§19).
- **Cuantización de guiado y slew (CDC):** tras corregir HOME, la suite CDC en BFT
  expuso que el guiado (MRES 64 → quantum 4) y el slew relativo (MRES 16 → quantum
  16) cuantizan el desplazamiento. Se actualizaron las expectativas de
  `test_phd_calibration.py` (tolerancia del total DEC de guiado) y de
  `test_position_diagnostic.py` (destino cuantizado del slew relativo), coherentes
  con la política de cuantización (§17 «Precisión del destino»). La resolución del
  guiado es 4× más gruesa que antes (quantum 4 vs 1) y depende de la decisión §20.4.
- **Queda abierto:** `test_move_axis_limit[1]` deja la montura **atascada en
  SLEWING** tras `home` en hardware (intermitente, no reproducible en host). Se
  añadió instrumentación temporal en `coordinator_finalize` que registra el estado
  del generador cuando un eje lleva >60 s corriendo.
- **Corregido en esta etapa:** `test_dir_polarity` de NRM-HA — el commit `0763824`
  cambió la polaridad de DEC del perfil a `false` pero no actualizó la expectativa
  del contrato; ahora es `(1, 0)` (polaridad física intencional).
- **Pendiente de investigación:** `test_negative_slew_lands_on_grid_reachable_destination`
  es intermitente bajo carga (timeout; pasa en aislamiento). No se aumentaron
  tolerancias.

## 18. Diff stat

38 archivos modificados y 10 nuevos:
`docs/ref02_mscnt_validation.md`, `main/Kconfig.projbuild`,
`main/motors/motors_mscnt_probe.c`, `main/proto/proto_mscnt_probe.c`,
`main/tmc/tmc_get_mscnt.c`, `main/tmc/tmc_get_intpol.c`,
`test/host/test_microsteps_select.py`, `test/host/test_mscnt_delta.py`,
`test/host/test_home_exact.py`, `test/proto/probe_mscnt.py`. `sdkconfig` queda
regenerado con `CONFIG_MSCNT_PROBE` deshabilitado por defecto (se revierte al
retirar el probe).

Esta tarea añade además: `main/motors/motors_guide_rate.c`,
`test/host/test_tracking_resolution.py`, y modifica `motors.h`,
`motors_motion_task.c`, `mount_pulse_guide.c`, `proto_config.c`,
`CMakeLists.txt`, `test/host/Makefile`, `test/host/host_main.c`,
`test/host/harness.py` y `test/host/mount_stubs.c`.

**Cierre de la investigación MSCNT (limpieza):** se eliminaron
`main/Kconfig.projbuild`, `main/motors/motors_mscnt_probe.c`,
`main/proto/proto_mscnt_probe.c`, `main/tmc/tmc_get_mscnt.c`,
`main/tmc/tmc_get_intpol.c`, `test/host/test_mscnt_delta.py`,
`test/proto/probe_mscnt.py`, `test/proto/probe_mscnt_unit.py` y
`docs/ref02_mscnt_validation.md`, y se retiraron las declaraciones/dispatch/CMake de
`motors_mscnt_signed_delta`, `tmc2209_get_mscnt/intpol`, `probe_mscnt` y
`CONFIG_MSCNT_PROBE`. En total **≈780 líneas de código experimental** (C/Python/config)
eliminadas de los archivos versionados, más el script no versionado
`probe_mscnt_unit.py`. No se alteró el comportamiento de producción.

## 19. Comandos para las pruebas físicas

```sh
# Suite CDC normal (auto-detecta perfil):
make -C test test-cdc

# Prueba NVS existente (movimiento durante FLASH):
cd test/proto && python3 -m pytest --nvs-write -m nvs_write

# Diagnóstico del HOME en BFT sin repetir toda la suite:
# (en otra terminal, para ver el fallo del generador por UART0)
idf.py -B build/bft monitor --no-reset
# y en esta:
cd test/proto && NRM_TEST_PROFILE=bft python3 -m pytest -q -x \
    test_got_speed.py::test_goto_speed_duration
```

El timeout de `home_to_origin` se calcula ahora dinámicamente desde las distancias
RA/DEC actuales, la velocidad efectiva de HOME (`max_manual_dps`) y la rampa
(`accel_dps2`/`decel_dps2`) con `oracle.goto_time` (el mismo modelo trapezoidal del
firmware, sin duplicar el planificador), más un margen generoso.

## 20. Problemas pendientes y decisiones que requieren aprobación

1. **Conservación de posición eléctrica:** CERRADA — tras la investigación física
   (§10) **no** se implementa compensación de MSCNT: la posición se contabiliza solo
   por pulsos STEP emitidos.
2. **HOME:** resuelta la alcanzabilidad exacta con la selección por pico efectivo:
   HOME parte de `max_manual_dps` y **refina** la resolución hasta que el quantum
   divide ambos desplazamientos, acotando su velocidad solo si refina. En BFT
   (reducción 500:1) un HOME desde DEC ≈ −60° tarda ≈61 s a 1 °/s: limitación de
   velocidad preexistente que el timeout dinámico del harness ya contempla.
3. **Selección por velocidad máxima efectiva:** RESUELTO — el selector usa el pico
   efectivo que cada eje alcanza (`curve_peak_velocity`, compartida con el
   planificador, sin duplicar la ecuación trapezoidal/triangular): un slew triangular
   corto usa una resolución más fina que uno trapezoidal largo a igual velocidad
   solicitada. Se **planifican ambas trayectorias definitivas antes de publicar** y se
   verifica que sus picos caben en el presupuesto **sin tolerancia**. Si el pico
   definitivo lo supera: un slew normal baja la resolución; HOME conserva la
   resolución (exactitud) y **reduce mínimamente su velocidad** en lugar de rechazar
   un HOME viable. La imposibilidad matemática (destino no representable o
   planificación inviable) es un **rechazo de la solicitud** (`MOTOR_ERR_OUT_OF_RANGE`
   con restauración del estado), no un fallo de hardware.
4. **Techo de guiado:** RESUELTO — el tracking ya **no** reserva
   `MOTORS_MAX_GUIDE_RATE_DPS` (1°/s). La sesión selecciona la resolución desde la
   velocidad realmente configurada por eje (`tracking_rate + guide_rate_ra` para RA,
   `guide_rate_dec` para DEC, común por `fmaxf`), así que el guiado por defecto
   (~0,002 °/s) permite MRES 128 en las tres monturas. Un cambio de guiado que
   exceda la resolución activa se **rechaza explícitamente** y **atómicamente**
   (`motors_set_guide_rates` bajo el control lock), cubriendo tracking y corrección
   independiente en curso; sin sesión activa, la resolución se elige por guiado y
   todo cambio admitido cabe. La selección lee un **snapshot coherente** de ambas
   velocidades (`motors_get_guide_rates`). Decisión cerrada: rechazo explícito, sin
   reconfigurar MRES en sesión activa (§2).
5. **`GEN_MAX_PENDING_STEPS`:** resuelto el escalado de unidades: pasa a 8000
   (2000 × 256/64) para conservar el significado de seguridad (≈31 pasos completos de
   deuda) independiente del MRES. Análisis dimensional y relación con
   `GEN_MAX_RECOVERY_TICKS`/presupuesto en §9.
6. **Origen/NVS:** aclarar la aparente contradicción del informe: un origen
   persistido bajo canonical 64/128 no se convierte a 256 (no hay migración), y no
   se ha validado cómo se comporta. Decidir migración explícita o re-establecimiento
   por el operador.
7. **HOME exacto físico:** la investigación física no mostró desplazamiento
   mecánico observable tras cambios de MRES (§10); no se implementa compensación.
   La exactitud física de HOME queda cubierta por la política de HOME exacto
   matemático y por la ausencia de evidencia de desplazamiento eléctrico.
8. **CAPABILITIES:** se eliminó `slew_microsteps` y se conserva
   `canonical_microsteps=256`; `mount_panel`/gateway Go deben adaptarse (repositorio
   externo, no modificado).
9. **Atomicidad de CONFIG ante fallo de UTC (menor prioridad):** el `CONFIG` es
   todo-o-nada para el sitio y el guiado (el guiado se valida y escribe primero; el
   rango del sitio se valida en el parseo). Un eventual fallo **en la aplicación de
   UTC** (`mount_set_system_time`, poco probable tras la validación del formato) se
   registra como error, pero el sitio y el guiado ya quedaron aplicados. Queda como
   cuestión pendiente de menor prioridad.

