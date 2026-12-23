# H300 — Investigación de deriva de tracking y diagnóstico PCNT01

**Fecha:** 23 de diciembre de 2026  
**Estado:** validación electrónica y matemática de tracking sideral constante completada en la placa de pruebas; diagnóstico físico de H300 pendiente.

## 1. Resumen ejecutivo

Se investigó una deriva de tracking en ascensión recta (RA) de la montura armónica H300. El objetivo fue determinar si la desviación se originaba en el firmware, la comunicación con el gateway, la generación electrónica de pulsos STEP o en el sistema electromecánico.

Se realizaron tres líneas complementarias de trabajo:

1. Auditoría del código, de los tests existentes y de la cadena numérica completa desde `mount_panel` hasta el generador STEP del ESP32.
2. Implementación y revisión independiente de PCNT01, un mecanismo que compara pulsos matemáticamente esperados, emisiones contabilizadas por software y flancos eléctricos detectados mediante PCNT.
3. Validación CDC sobre una placa de pruebas con el perfil equivalente a H300, incluyendo sesiones de tracking a velocidad constante y una medición final con la velocidad sideral exactamente igual a la solicitada por el gateway.

El resultado más representativo, con la velocidad sideral de producción durante 30 minutos, fue:

- Pulsos esperados: **162.031,716893**.
- Pulsos emitidos: **162.032**.
- Pulsos detectados físicamente por PCNT: **162.032**.
- Error de generación respecto al reloj del ESP32: **+0,000174723 %**.
- Diferencia neta entre los pulsos emitidos y detectados: **0**.
- Duración medida por el ESP32: **1.799,881 s**.
- Duración medida por el Host: **1.800,008049 s**.
- Error de frecuencia aparente respecto al Host: **−0,006883528 %**.

La diferencia de +0,283107 pulsos es compatible con la cuantización natural de un pulso entero. La prueba prolongada aporta evidencia sólida contra un error matemático, de emisión o de temporización del orden de magnitud de la deriva investigada.

La precisión numérica de la cadena Go → CDC → C → generador fue estimada analíticamente en aproximadamente **−7,66 × 10⁻⁶ %**, equivalente a −0,0041 segundos de arco por hora. Esta contribución es despreciable frente a la deriva observada.

El contraste con el reloj del Host refuerza esta conclusión, aunque la precisión absoluta del reloj del ESP32 no queda calibrada: existe incertidumbre en la sincronización de las muestras. Tampoco se ha medido el procesamiento interno de cada pulso por el TMC2209 ni la rotación física del motor y de la reducción.

## 2. Contexto técnico del problema

| Componente | Configuración relevante |
|---|---|
| Montura | H300, ecuatorial alemana con reducción armónica |
| MCU | ESP32-S3 |
| Drivers | TMC2209 |
| Motor | NEMA17, 0,9° por paso (400 pasos/revolución) |
| Transmisión | Armónico nominal 100:1 y poleas 20:60 (3:1) |
| Reducción nominal total | 300:1 |
| Reducción configurada en el snapshot analizado | 303:1 |
| Resolución Fine | 64 micropasos por paso completo |
| Resolución High | 4 micropasos por paso completo |
| Representación canónica interna | 256 micropasos por paso completo |
| Generador | GPTimer, representación fija Q28.36 |
| Gateway | `mount_panel`, Go |
| Firmware | `mount_firmware`, C |
| Protocolo | CDC-ACM, MOUNT v6 |
| Medición astronómica | PHD2 |

Las pruebas astronómicas previas habían mostrado error periódico de RA y deriva sostenida de alrededor de 8,8 arcsec/min en determinadas condiciones. Esta cifra equivale aproximadamente al 0,975 % de la velocidad sideral (unos 902,46 arcsec/min).

En otras pruebas, configurar aproximadamente 302,35:1 en lugar de 300:1 pareció compensar la deriva. Si 302,35:1 fuese la reducción física real y el firmware utilizase 300:1, la velocidad resultante sería 300/302,35 veces la esperada, es decir, una desviación de aproximadamente −0,777 %. En sentido inverso, aumentar el parámetro de 300 a 302,35 representa +0,7833 %.

Estos valores corresponden a observaciones y comparaciones distintas; no deben tratarse como si fueran una única medición exacta de la relación física del armónico. La diferencia entre 8,8 arcsec/min y la corrección de 302,35:1 tampoco demuestra por sí sola un error del firmware.

Se habían considerado factores como tensión de correas, contrapesos, poleas, armónicos de bajo costo, error periódico y precisión de la alineación. No había una explicación mecánica concluyente para la reducción efectiva fraccional.

## 3. Metodología de trabajo

Se siguió un enfoque de diagnóstico basado en evidencia, evitando cambiar parámetros para que los resultados coincidan artificialmente con una hipótesis.

### 3.1. Roles y gobernanza

- **Propietario del proyecto (Nestor):** define y aprueba contratos, decide cambios arquitectónicos, ejecuta las pruebas físicas y la regresión completa, y acepta los checkpoints.
- **Claude:** analiza e implementa las modificaciones en los repositorios reales, mantiene la documentación y ejecuta la validación incremental autorizada.
- **ChatGPT:** discusión técnica, análisis matemático, elaboración de instrucciones para Claude y revisión independiente de archivos ZIP, patches e informes de ejecución.

Se revisaron `docs/WORKFLOW.md`, `docs/DEVELOPMENT.md`, `docs/VALIDATION.md`, `docs/README.md` y las reglas de `CLAUDE.md` del firmware. El documento de workflow canónico del gateway, `mount_panel/docs/WORKFLOW.md`, es la referencia compartida adoptada por el firmware, pero no estaba incluido en el ZIP y no fue leído directamente en este chat.

Se respetaron como criterios de trabajo:

- KISS, YAGNI y DRY.
- Código actual como evidencia del comportamiento implementado; contratos aprobados como referencia del comportamiento esperado.
- No cambiar contratos, límites, parámetros mecánicos ni tolerancias sin justificación y autorización.
- Separar análisis, implementación, revisión independiente, validación enfocada y aceptación.
- Preservar HOME, certeza de posición y políticas de seguridad.
- No agregar tareas, control automático, alarmas ni diagnósticos TMC sin necesidad demostrada.

ChatGPT no modificó el código del proyecto. En la revisión inicial, antes de leer íntegramente las reglas de trabajo, ejecutó cuatro tests Host específicos sobre una copia extraída del ZIP; se reportó expresamente esta excepción. Las revisiones posteriores fueron exclusivamente estáticas. Las ejecuciones reportadas por Claude no constituyen reejecuciones independientes de ChatGPT.

### 3.2. Estrategia experimental

Se eligió comenzar con el caso más simple: tracking Fine a velocidad constante, sin autoguiado, MoveAxis, slews, aceleraciones ni cambios de resolución.

La idea consiste en verificar sucesivamente:

1. Cuántos pulsos exige la matemática.
2. Cuántas emisiones STEP contabiliza el código de producción.
3. Cuántos flancos STEP se observan en una entrada GPIO conectada físicamente.
4. Qué tiempo transcurrió según el reloj del firmware y según un reloj externo.

Cada comparación permite delimitar una clase de problema diferente. Los tests físicos no deben limitarse a comparar el contador de software con PCNT: eso comprueba principalmente la correspondencia de ambos contadores, pero no garantiza que la frecuencia generada sea la correcta.

## 4. Revisión del firmware y de los tests preexistentes

Se extrajo y examinó el archivo `mount_firmware(20261223-042144).zip`, commit base `bc632da`.

Se identificaron estos antecedentes:

| Archivo y función | Cobertura | Limitación |
|---|---|---|
| `test/host/test_step_generator.py` — `test_pulse_count_quantized` | Cantidad de pulsos del generador simulado para desplazamiento conocido | No observa hardware |
| `test/host/test_step_generator.py` — `test_velocity_continuous` | 8.000 pasos/s durante 0,1 s virtuales; 800 pasos esperados, tolerancia ±2 | Comprueba posición ejecutada en pasos, no toda la cadena grados/s → STEP físico |
| `test/host/test_curve_math.py` — `test_tracking_linear_no_drift` | Acumulación matemática durante una hora de tracking | Compara contra el mismo incremento previamente cuantizado |
| `test/host/test_curve_math.py` — `test_pulse_count_emission_rule` | Regla de emisión según desplazamiento y quantum | No mide señal eléctrica |
| `test/host/test_stop_barrier.py` — `test_stop_waits_for_motion_task_to_finish` | Posición interna frente a emisiones GPIO simuladas | No verifica frecuencia contra tiempo |
| `test/proto/test_trk.py` — `test_tracking_low_velocity_displacement` | Desplazamiento durante tracking sobre el dispositivo real | Tolerancia original de ±3 %; usa posición reportada, no PCNT |
| `test/proto/test_move_axis_continuous.py` — `test_constant_speed_displacement` | Desplazamiento y tiempo monotónico del Host | No cuenta pulsos físicos |

El mock GPIO de Host ya registraba las emisiones STEP, eje, timestamp y DIR. La infraestructura existente podía reutilizarse sin rediseñar la suite.

Los cuatro tests ejecutados en la revisión inicial fueron `test_velocity_continuous`, `test_pulse_count_quantized`, `test_tracking_linear_no_drift` y `test_pulse_count_emission_rule`; los cuatro pasaron.

Conclusión: antes de PCNT01 existían pruebas matemáticas y de ejecución simulada, pero ninguna verificaba integralmente los pulsos teóricos frente a los flancos físicos durante tracking real.

## 5. PCNT01 — Diseño e implementación

### 5.1. Hardware

Se definió una placa de pruebas con realimentación física de las señales:

- GPIO41 conectado a STEP RA.
- GPIO42 conectado a STEP DEC.
- GPIO de realimentación configurados como entradas.
- Detección por flanco ascendente, sin DIR y sin loopback interno.

El perfil `test` utilizado en la validación física fue declarado por el propietario equivalente a H300, salvo que la placa dispone del puente físico para medir STEP. Los resultados caracterizan esa placa y su configuración de firmware; no constituyen por sí mismos una medida eléctrica directa de la placa instalada en la montura H300.

### 5.2. Tres referencias independientes

Para evitar ambigüedad, este informe emplea los nombres de los campos en lugar de las letras A/B/C, cuyo orden cambió durante el desarrollo.

| Referencia | Significado |
|---|---|
| Expected | Cantidad fraccional de pulsos matemáticamente esperados |
| Emitted | Cantidad de emisiones STEP contabilizadas por software |
| Detected | Cantidad de flancos STEP observados por PCNT |

Las comparaciones útiles son:

- **Emitted − Expected:** diferencia entre la generación de pulsos y el modelo matemático.
- **Detected − Emitted:** discrepancia eléctrica entre emisiones contabilizadas y flancos detectados.
- **Detected − Expected:** diferencia total observada respecto de la referencia matemática.

Para velocidad constante:

```
K = gear_ratio × microsteps / full_step_deg
f_expected = |velocity_dps| × K
N_expected = f_expected × elapsed_seconds
error_abs = N_measured − N_expected
error_rel_pct = 100 × error_abs / N_expected
```

No debe usarse el mismo resultado del generador como referencia esperada del test. Los parámetros de referencia del test CDC proceden de `expected_profile`, independientes de las conversiones internas del firmware.

### 5.3. Arquitectura

Se implementó un módulo `main/stepcheck/` con API pública, estado interno, configuración PCNT, matemática pura, acumulación periódica y snapshot para protocolo.

- `motors_step_generator_hw.c`, función `gen_emit_pulse()`: incremento de un contador `uint32_t` por cada emisión STEP.
- Extensión de los contadores a 64 bits fuera de la ISR.
- Uso de `main_loop_task` en CPU0, con actualización aproximadamente a 1 Hz, sin incorporar una tarea dedicada.
- Independencia de los contadores absolutos respecto de DIR, modo, aceleración y microstepping.
- Cálculo esperado limitado a períodos de tracking Fine, velocidad no nula y estable, sin correcciones.
- `measurement_epoch` global para invalidar ventanas cuando se modifican condiciones de movimiento, incluso si un PulseGuide corto empieza y termina entre muestras.
- Diagnóstico exclusivamente informativo: no modifica movimiento, no corrige automáticamente ni detiene la montura.

### 5.4. Disponibilidad por perfil

Se modificó el diseño inicial para que el diagnóstico matemático permanezca activo en **todos los perfiles**, incluso cuando `stepcheck_enabled = false`.

El parámetro controla únicamente la disponibilidad de detección física PCNT. Sin puente:

- Expected y Emitted continúan disponibles.
- Las condiciones de validez matemática se mantienen.
- PCNT no se inicializa ni se consulta.
- Detected se informa como no disponible, con sentinel `-1`, no como cero ni como copia de Emitted.

La placa con PCNT sirve para validar la correspondencia física del generador. Las monturas sin puente pueden seguir comparando Expected con Emitted, aunque esa comparación no mide físicamente la señal eléctrica de cada placa.

### 5.5. Protocolo

Se acordó mantener MOUNT `PROTO_VERSION = 6` porque `19 STEP_CHECK` es un comando nuevo y aditivo, sin alterar intencionadamente los comandos anteriores.

El formato revisado en el patch de las 05:10:56 contiene 15 campos de datos: disponibilidad PCNT y siete campos por eje:

```
available,
RA:  valid, elapsed_us, expected, emitted_valid, detected_valid, emitted_total, detected_total,
DEC: valid, elapsed_us, expected, emitted_valid, detected_valid, emitted_total, detected_total
```

Los acumuladores válidos permiten comparaciones referidas a los mismos intervalos. Los absolutos conservan información de todos los modos. Se eliminaron frecuencias, errores relativos y deltas redundantes del wire: el consumidor puede calcularlos a partir de los contadores crudos.

## 6. Revisiones independientes y correcciones

### 6.1. Primera revisión: patch 20261223-043222

Hallazgos:

1. El código suponía un wrap binario PCNT módulo 65.536; el periférico realmente se reinicia a cero al alcanzar el límite configurado.
2. El mock reproducía la suposición incorrecta, por lo que podía dar tests verdes con una semántica de hardware equivocada.
3. El test CDC inicial usaba 5 s y ±2 %, insuficiente para detectar una deriva cercana al 1 %.
4. El polling de guía a 1 Hz podía omitir un PulseGuide completo entre muestras.
5. Los acumuladores esperados de períodos válidos se comparaban con contadores de todos los modos.
6. Los errores de lectura PCNT se ignoraban y podían producir incrementos ficticios.
7. La referencia acumulada `double` se serializaba como `float`, limitación de precisión a vigilar en sesiones largas.

La corrección del desbordamiento se verificó contra la documentación oficial de Espressif.

### 6.2. Segunda revisión: patch 20261223-045500

Claude corrigió el desbordamiento mediante `accum_count` y watch points en los límites, adaptó el mock y extendió el contador acumulado a 64 bits. Añadió el epoch de movimiento, distinguió contadores válidos de los totales y trató errores de lectura.

Se identificaron detalles pendientes:

- Faltaba `pcnt_unit_clear_count()` después de registrar los watch points, requisito documentado en ESP-IDF v6.0.1.
- La comprobación más estricta utilizaba todavía el error acumulado calculado por el firmware, en lugar de recalcular el error del intervalo en el Host.
- La tolerancia temporal externa de 600 s era inicialmente 0,833 %, de modo que podía aceptar una desviación de 0,777 %.
- Se solicitó restaurar la exposición de ambos contadores absolutos, no solo su diferencia.

Referencia oficial consultada: [ESP-IDF v6.0.1 — Pulse Counter, ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32s3/api-reference/peripherals/pcnt.html).

### 6.3. Tercera revisión: patch 20261223-051056

Se constató la llamada a `pcnt_unit_clear_count()`, el cálculo independiente de pulsos esperados durante el intervalo, la exposición de los contadores crudos y la disponibilidad matemática universal sin PCNT.

Se conservaron como observaciones para Claude:

- El test CDC cuantitativo aún omitía los perfiles sin PCNT; debería comprobar Expected vs. Emitted siempre y agregar las comparaciones físicas cuando corresponda.
- Si PCNT está habilitado pero una lectura falla temporalmente, la recuperación debe evitar mezclar pulsos de períodos inválidos con válidos. No es equivalente a tener PCNT deshabilitado permanentemente.
- Las lecturas de software y PCNT no son estrictamente simultáneas. Una diferencia transitoria de un pulso puede ser consecuencia del desfase de captura, no de un pulso perdido.
- La referencia esperada se transmite con precisión float, aceptada para la caracterización inicial; en acumulaciones largas puede ser necesario revisar su resolución si se usan diferencias de valores grandes.

No se hizo una nueva revisión estática independiente de un patch posterior a las 05:10:56. Los resultados de ejecución posteriores sí fueron aportados por el propietario, incluido el cambio de velocidad de 0,004 a 0,004178074 deg/s. No se declara cerrado formalmente cada hallazgo sin evidencia de su resolución en código.

## 7. Auditoría numérica del gateway al generador

Claude realizó una auditoría de ambos repositorios, cuyo informe fue compartido en este chat. Los siguientes valores son los reportados por esa auditoría; ChatGPT evaluó su coherencia y significado, sin volver a auditar el código actual de ambos repositorios.

| Etapa | Identificador reportado | Tipo | Valor |
|---|---|---|---|
| Constante | `mount_panel/internal/mount/geometry.go`, `siderealDps` | Constante Go sin tipo | 0,004178074 deg/s |
| Velocidad solicitada | `trackingRaRateDps(0)` | float64 | 0,004178074 |
| Cliente CDC | `mountproto.Tracking()` | float64 | 0,004178074 |
| Serialización | `strconv.FormatFloat(v,'f',-1,64)` | Texto | `0.004178074` |
| Parseo en firmware | `proto_csv.c`, `strtof` | float32 | 0,004178074188530445 |
| Admisión motors | `motors_tracking_start(float,…)` | float → double | 0,004178074188530445 |
| Conversión | `motors_dps_to_steps_per_s` | double | 360,0942969347185 pasos canónicos/s |
| Incremento | Q28.36 | entero fijo | d1 = 618637292 |
| STEP resultante | d1 / (2³⁶ × 25 µs × 4) | Hz | 90,023574302904 |

La velocidad sideral teórica usada en la auditoría fue `360 / 86164.09053083288` deg/s.

| Fuente de error | Error relativo reportado |
|---|---:|
| Truncamiento de la constante sideral | −1,489 × 10⁻⁵ % |
| Conversión a float32 al parsear | +4,512 × 10⁻⁶ % |
| Representación float32 de 0,9° | +2,649 × 10⁻⁶ % |
| Cuantización Q28.36 | Despreciable en esta escala |
| **Error total** | **−7,66 × 10⁻⁶ %** |

Resultados finales de la auditoría, con la reducción 303:1:

- Frecuencia ideal: 90,023581195049 Hz.
- Frecuencia tras la cadena: 90,023574302904 Hz.
- Diferencia: −6,89 × 10⁻⁶ pulsos/s.
- Deriva equivalente: −0,000069 arcsec/min, o aproximadamente −0,0041 arcsec/hora.
- Diferencia acumulada ideal: −0,0004 pulsos en 60 s; −0,0041 en 600 s; −0,0248 en una hora.

La deriva observada de 8,8 arcsec/min equivale a 528 arcsec/hora, aproximadamente 129.000 veces mayor en magnitud que el error numérico calculado.

**Conclusión:** las representaciones float32/float64, el texto CDC, la constante sideral y la cuantización Q28.36 no explican una deriva sostenida cercana al 1 %.

Nota: el test CDC final utiliza una referencia de resolución independiente de `profiles.py`, redondeada. Por eso su frecuencia esperada (90,023572054451 Hz) difiere ligeramente de la frecuencia analítica de la auditoría. Las diferencias son del orden de 10⁻⁶ Hz y no alteran la conclusión.

## 8. Validación del firmware y resultados físicos

### 8.1. Validación incremental reportada por Claude

Durante las iteraciones se reportaron builds correctos de los perfiles H300, BFT y Monturita, tests de matemática, desbordamiento, generador, tracking, invalidación por guía, protocolo y disponibilidad por perfil.

Entre los resultados reportados figuran:

- Primera implementación: 30 tests Host enfocados en H300; 246 checks Proto y 19 checks de cliente.
- Primera corrección: 29 tests StepCheck en H300 y 162 pruebas de regresión enfocada.
- Segunda corrección: 73 tests Host StepCheck/generador/tracking en H300; diagnóstico matemático correcto en BFT con seis omisiones por ausencia de PCNT; 57 pruebas enfocadas de generador/tracking/guía; 246 checks Proto y 19 checks de cliente.

Estos conteos pertenecen a distintas iteraciones y pueden superponerse; no deben sumarse como si fueran casos independientes. La regresión completa Host no se considera confirmada por estos informes.

### 8.2. Regresión CDC ejecutada por el propietario

Comando:

```bash
make -C test test-cdc
```

Resultado: **144 aprobados, 0 fallidos, 7 omitidos**, sobre 151 casos recolectados. Duración: 432,43 s (7 min 12 s).

Las siete omisiones correspondieron a pruebas que modifican límites operacionales y requieren habilitación expresa.

Los tres casos StepCheck pasaron:

- `test_step_check_availability`
- `test_step_check_structure`
- `test_step_check_sidereal_reconciles`

También pasaron los casos ejecutados de tracking, PulseGuide, Fine/High, slew, comandos, parada y preservación de sesión. No se observaron regresiones en la suite CDC ejecutada.

### 8.3. Primera medición de 600 segundos

```bash
NRM_STEPCHECK_WINDOW_S=600 NRM_TEST_PROFILE=test \
python3 -m pytest -v -s \
test/proto/test_stepcheck.py::test_step_check_sidereal_reconciles
```

Resultado: **PASS**, 602,30 s de ejecución.

El test todavía no imprimía sus resultados cuantitativos; por tanto no es posible reconstruir el error exacto, los contadores ni los dos tiempos a partir de esa salida. En esa versión se solicitaba una velocidad de 0,004 deg/s, próxima a la sideral.

La duración a aproximadamente 86,19 Hz excede la capacidad nativa positiva de PCNT de 32.767 pulsos. El PASS constituye evidencia favorable de la compensación de desbordamiento en la placa de pruebas.

### 8.4. Mediciones con reporte cuantitativo

Se solicitó agregar un reporte antes de las aserciones, sin alterar la lógica del test ni sus tolerancias. Después se cambió exclusivamente la velocidad utilizada por el test para reproducir la constante sideral de producción.

| Magnitud | Test 10 s | Test 120 s | Test sideral 120 s |
|---|---:|---:|---:|
| Velocidad solicitada (deg/s) | 0,004000000000 | 0,004000000000 | 0,004178074000 |
| Frecuencia esperada (Hz) | 86,186670752553 | 86,186670752553 | 90,023572054451 |
| Frecuencia emitida (Hz) | 86,176296588444 | 86,181111930068 | 90,022375072512 |
| Frecuencia detectada (Hz) | 86,176296588444 | 86,181111930068 | 90,022375072512 |
| Frecuencia detectada respecto al Host (Hz) | 87,368008744581 | 85,927901735455 | 90,521453224606 |
| Tiempo ESP32 (s) | 10,142000 | 119,654989 | 120,670000 |
| Tiempo Host (s) | 10,003662 | 120,007585 | 120,004702 |
| Pulsos esperados | 874,105215 | 10.312,665141 | 10.863,144440 |
| Pulsos emitidos | 874 | 10.312 | 10.863 |
| Pulsos detectados | 874 | 10.312 | 10.863 |
| Error esperado → emitido (pulsos) | −0,105215 | −0,665141 | −0,144440 |
| Error esperado → detectado (%) | −0,012036854 | −0,006449747 | −0,001329632 |
| Diferencia emitidos → detectados | 0 | 0 | 0 |
| Error respecto al Host (%) | +1,370673657 | −0,300242503 | +0,553056448 |
| Resultado | PASS | PASS | PASS |

Estas tres mediciones presentan una discrepancia inferior a un pulso entre la expectativa matemática y el conteo físico. No se observa ninguna pérdida neta ni exceso de pulsos en la comparación Emitted vs. Detected.

En el último caso, el error observado es unas 586 veces menor que una deriva del 0,78 %. Esta comparación expresa la magnitud del error observado en esa ventana, no un límite universal de error sistemático: la resolución de una muestra de aproximadamente 10.863 pulsos es cercana a 0,0092 % por pulso.

Si hubiera un error sistemático del 0,78 % en la generación respecto al reloj del ESP32, se esperaría una diferencia de unos 85 pulsos en esa última medición, no 0,1444.

### 8.5. Validación prolongada: tracking sideral exacto durante 30 minutos

El propietario ejecutó el test en la rama `analisis_tracking`, perfil `test` (equivalente a H300 con puente de realimentación STEP):

```bash
NRM_STEPCHECK_WINDOW_S=1800 NRM_TEST_PROFILE=test \
python3 -m pytest -v -s \
test/proto/test_stepcheck.py::test_step_check_sidereal_reconciles
```

**Resultado: PASS**, 1 prueba aprobada en 1.802,30 s (30 min 2 s).

| Magnitud | Medición |
|---|---:|
| Velocidad solicitada (deg/s) | 0,004178074000 |
| Frecuencia STEP esperada (Hz) | 90,023572054451 |
| Frecuencia STEP emitida (Hz) | 90,023729346551 |
| Frecuencia STEP detectada (Hz) | 90,023729346551 |
| Frecuencia detectada respecto al Host (Hz) | 90,017375256331 |
| Tiempo ESP32 (s) | 1.799,881000 |
| Tiempo Host (s) | 1.800,008049 |
| Pulsos esperados | 162.031,716893 |
| Pulsos emitidos | 162.032 |
| Pulsos detectados | 162.032 |
| Error esperado → emitido (pulsos) | +0,283107 |
| Error esperado → detectado (%) | +0,000174723 |
| Diferencia emitidos → detectados (pulsos) | 0 |
| Error respecto al Host (%) | −0,006883528 |

La medición de 30 minutos atraviesa como mínimo cuatro reinicios del contador nativo PCNT de límite 32.767. La correspondencia entre emitted y detected aporta evidencia de la compensación correcta de esos desbordamientos.

El error de generación cambia de signo respecto a las pruebas más cortas y sigue siendo inferior a un pulso. No se observa una pérdida sistemática de pulsos.

Esta medición representa el caso de tracking sideral real del gateway en cuanto a velocidad solicitada. No implica que se haya ejecutado el propio gateway durante la prueba: el comando lo envía directamente el cliente CDC de tests.

## 9. Interpretación de las referencias temporales y tolerancias

El test principal utiliza una frecuencia de referencia independiente y el tiempo de la misma ventana válida reportada por el ESP32. La tolerancia de 0,5 % permite detectar un error de generación cercano al 0,78–0,98 %, por lo que es apropiada como criterio inicial de diagnóstico, aunque demasiado amplia como especificación final de precisión.

La incertidumbre de un pulso para 90,02357 Hz es aproximadamente:

| Duración | Pulsos esperados | 1 pulso / total |
|---:|---:|---:|
| 10 s | 900,24 | 0,1111 % |
| 120 s | 10.802,83 | 0,00926 % |
| 600 s | 54.014,14 | 0,00185 % |
| 1.800 s | 162.042,43 | 0,000617 % |

El error relativo observado en el test sideral de 120 s, 0,00133 %, y en el test de 30 minutos, 0,000174723 %, es menor que la resolución de un pulso de cada ventana. Esto es posible por la referencia fraccional, pero no significa que la incertidumbre de medición sea igual al error observado. En la prueba prolongada, un pulso equivale aproximadamente a 0,000617 %.

La comparación con el reloj monotónico del Host es esencial para detectar un sesgo común de temporización del MCU. Sin embargo, los snapshots PCNT01 se actualizan aproximadamente cada segundo, mientras que el Host mide tiempos alrededor de las solicitudes CDC.

En los cuatro experimentos, las diferencias ESP32 menos Host fueron +138,338 ms; −352,596 ms; +665,298 ms y −127,049 ms, respectivamente. Estas diferencias son compatibles con el desfase de captura; por sí solas no separan una eventual diferencia real entre relojes de la incertidumbre de muestreo.

La validación de 600 s anterior pasó, pero no imprimió los valores necesarios para cuantificarla. La medición de 30 minutos reduce el impacto relativo de un segundo de incertidumbre de muestreo a aproximadamente 0,056 %. Su error aparente respecto al Host fue −0,006883528 %.

Si toda esa discrepancia fuese un sesgo real de frecuencia, equivaldría a unos 0,062 arcsec/min: aproximadamente 142 veces menos que la deriva de 8,8 arcsec/min. Un error de reloj del orden de 0,78 % implicaría alrededor de 14 segundos de diferencia acumulada en 30 minutos, muy superior al desfase observado de 0,127 s.

Por tanto, el contraste externo aporta evidencia sólida contra un error de temporización del orden investigado, sin constituir una calibración absoluta del reloj ni una demostración de precisión a nivel de partes por millón. Para caracterizar ese nivel sería necesario sincronizar explícitamente los instantes de captura o acotar su incertidumbre.

Como referencia, un error continuo de 0,01 % en velocidad sideral equivale aproximadamente a 0,09 arcsec/min y 0,45 arcsec durante una exposición de 300 s.

## 10. Conclusiones sobre el firmware

| Hipótesis | Conclusión actual |
|---|---|
| Constante sideral incorrecta en magnitud relevante | Descartada según la auditoría cuantitativa |
| Error de precisión Go/CDC/C | Descartado como causa de una deriva cercana al 1 % |
| Conversión o cuantización Q28.36 insuficiente | Descartada como explicación numérica de esa magnitud |
| Generación STEP matemáticamente incorrecta a velocidad constante | Fuertemente descartada como causa de la deriva en la placa de pruebas; medición final de 30 minutos dentro de un pulso |
| Diferencia neta entre pulsos contabilizados y detectados | No observada en las cuatro ventanas cuantitativas, incluida la de 30 minutos |
| Compensación de desbordamiento PCNT | Validada en la prueba prolongada de 30 minutos, con múltiples desbordamientos |
| Regresión funcional por PCNT01 | No observada en los 144 tests CDC aprobados |
| Error común de reloj o temporización externa | Fuertemente descartado como origen de una deriva cercana al 1 % en la placa de pruebas; precisión absoluta fina no calibrada |
| Tracking bajo PulseGuide, MoveAxis y cambios de velocidad | No caracterizado matemáticamente en esta etapa |
| Procesamiento interno por TMC2209 | No medido por PCNT |
| Movimiento real del rotor | No medido por PCNT |
| Relación efectiva y comportamiento del armónico y poleas | Pendiente de caracterización física |
| Error periódico de RA | Sigue siendo un problema separado, no explicado ni resuelto por PCNT01 |

**Conclusión central:** la hipótesis de un defecto matemático sistemático de generación de pulsos STEP del orden de la deriva observada queda fuertemente descartada para el perfil y la placa probados, en tracking Fine a velocidad constante. La prueba de 30 minutos también aporta evidencia sólida contra un error común de temporización de esa magnitud respecto del reloj independiente del Host.

El firmware calculó y emitió la cantidad esperada de pulsos, y PCNT observó la misma cantidad. No hay evidencia de que los pulsos falten por un defecto numérico del protocolo o del algoritmo de emisión.

No se puede extender esta conclusión a todos los modos o a todas las placas sin evidencia equivalente. Tampoco se puede afirmar que el TMC2209 consumió electrónicamente todos los pulsos, que el motor ejecutó cada micropaso o que la deriva es necesariamente mecánica. PCNT cuenta flancos eléctricos en el punto de realimentación, no el desplazamiento físico.

## 11. Próximos pasos

1. Dar por concluida la investigación específica de la generación STEP a velocidad sideral constante en la placa de pruebas, con la evidencia de la medición de 30 minutos. Conservar el test como mecanismo de regresión.
2. Si se requiere caracterización de reloj a mayor precisión, mejorar la sincronización de los instantes de captura; no es un requisito para continuar la investigación de la deriva cercana al 1 %.
3. Confirmar, mediante la revisión del código definitivo y pruebas pertinentes, las observaciones pendientes relativas a lecturas PCNT fallidas y validación matemática sin puente.
4. Contrastar con la electrónica instalada en H300 si la placa de pruebas no es su misma placa física.
5. Investigar el comportamiento posterior a STEP: recepción del TMC2209, motor, poleas, correas y reducción efectiva del armónico. No incorporar diagnósticos nuevos sin evidencia que los justifique.
6. Mantener separada la investigación del error periódico y de la deriva promedio.
7. En una fase posterior, considerar la integración matemática de PulseGuide durante operación real. Para microstepping constante:

   ```
   N_expected = K × integral(|v_tracking(t) + v_guide(t)| dt)
   ```

   La referencia debe usar las duraciones y velocidades efectivas admitidas, tratar los cambios de dirección y evitar intervalos de comparación incoherentes. Actualmente PCNT01 invalida las ventanas con correcciones: no realiza esa integración. No se propone incorporarla hasta terminar la caracterización inicial.

## 12. Fuentes y alcance

Este documento consolida lo discutido y analizado en esta conversación, incluidas las revisiones del ZIP base, los patches del 23/12/2026, los informes de implementación y auditoría de Claude, la salida de la regresión CDC (144 aprobados y 7 omitidos) y las salidas cuantitativas de los cuatro tests físicos, incluida la medición sideral de 30 minutos aportada posteriormente por el propietario.

No constituye una certificación general del firmware ni una nueva auditoría de los repositorios a su estado actual. No se modificó código ni se ejecutaron nuevos tests para producir este documento. El cierre formal de PCNT01, cualquier modificación posterior de los contratos y la aceptación definitiva quedan a cargo del propietario.
