# REF02 — Base de diseño y plan de acción

**Proyecto:** mount_firmware  
**Estado:** diseño experimental consolidado; implementación pendiente.  
**Fecha:** 29 de noviembre de 2026  
**Punto de partida:** BASE02 (commit/tag pendiente de consolidación por el responsable del proyecto).  
**Alcance:** sustituir RMT por un generador STEP/DIR basado en trayectorias matemáticas temporales.

Este documento sustituye como referencia activa a `REF02_motion_math_refactor.md`, `REF02_analisis_numerico.md` y `REF02_evaluacion_hardware_actual.md`. Conserva sus conclusiones válidas y las decisiones acordadas, sin convertir estimaciones ni hipótesis en hechos verificados. Los documentos anteriores pueden mantenerse como antecedentes históricos; no constituyen contratos adicionales.

## 1. Contexto y objetivo

REF01 unificó los mecanismos físicos de ejecución sobre RMT. Durante su evaluación física se observó una pérdida de suavidad al comienzo y al final de los movimientos rápidos. La utilización de períodos uniformes dentro de los batches es una explicación plausible, no una causa raíz demostrada.

BASE02 conservará el estado final de REF01, con esa regresión documentada. BASE01 seguirá siendo la referencia anterior a REF01. Ninguno se considerará una referencia físicamente certificada mientras existan problemas pendientes de posición o seguridad.

Se suspende la corrección de las rampas de REF01 para evaluar REF02 en una rama independiente. Si REF02 no alcanza los criterios de aceptación, volver a BASE02, corregir las rampas y completar la validación de REF01. No mantener ambas implementaciones en el mismo firmware.

REF02 busca reducir complejidad mediante un cambio de modelo: planificar posiciones en el tiempo, no secuencias de pulsos. Debe conservar la seguridad, las funcionalidades existentes y, especialmente, la calidad del tracking sideral y de PulseGuide. Debe recuperar la suavidad anterior a REF01. No busca aumentar las velocidades actuales ni implementar seguimiento avanzado todavía.

## 2. Decisiones de diseño

| Tema | Decisión |
|---|---|
| Emisión física | STEP/DIR directo, sin RMT ni arquitectura híbrida |
| Reloj | GPTimer de hardware, frecuencia fija común para RA y DEC |
| Emisión por eje | Como máximo un pulso por tick y respetando el intervalo eléctrico y mecánico seguro |
| Planificación | Curvas completas por eventos; no alimentación periódica de batches |
| Matemática | Punto fijo entero, preferentemente int64_t; diferencias finitas como candidato principal |
| Tracking | Curva permanente hasta cambio de intención o límite |
| PulseGuide | Corrección temporal independiente por eje, con vencimiento autónomo |
| MoveAxis | Actualización de pendiente; conservar semántica absoluta vigente y restauración de tracking |
| Slew | Trayectoria finita completa precalculada, con aceleración y frenado |
| Microstepping | Seleccionado antes de la trayectoria o sesión; constante durante ella |
| Velocidad | Limitar consignas a la capacidad segura de la resolución activa |
| STOP | Inhibir nuevos pasos, cancelar toda deuda y confirmar reposo eléctrico |
| Cola y admisión | Conservar inicialmente el mecanismo vigente y las generaciones STOP |
| Compatibilidad | Conservar protocolo, geometría, perfiles y clientes, salvo cambios de comportamiento explícitamente acordados |

No crear frameworks ni abstracciones especulativas. Preferir soluciones matemáticas pequeñas, verificables e independientes del hardware cuando sea posible. Consultar antes de agregar complejidad considerable o modificar un contrato funcional.

## 3. Modelo matemático y responsabilidades

Cada eje mantiene una posición deseada P(t), una posición ejecutada E y un quantum q. E representa desplazamiento contabilizado por pulsos STEP, no una medición física independiente del eje. Sin encoders no se garantiza detectar pérdidas mecánicas de pasos.

La diferencia P(t) - E determina si corresponde emitir un pulso positivo o negativo. El generador no necesita conocer si el movimiento es GoTo, tracking o manual: recibe una trayectoria y restricciones. No debe confundir el signo del error con el signo absoluto de la posición ni exigir que ambas posiciones crucen cero simultáneamente.

```text
CDC / comandos / botones
        |
Admisión y seguridad (generación STOP)
        |
Planificador por eventos ── TMC UART / selección de MRES
        |
Publicación coherente de curvas y restricciones RA/DEC
        |
GPTimer: avance matemático + decisión STEP/DIR
        |
Contadores canónicos y snapshots de estado
```

El planificador calcula destinos, curvas, velocidades, límites y transiciones; gestiona los estados funcionales y las notificaciones de finalización. Puede utilizar double y operaciones costosas fuera del camino crítico. El generador posee el estado de ejecución por eje, evalúa el tiempo real, verifica los límites y emite/contabiliza pasos. No realiza cálculos astronómicos, UART, asignaciones dinámicas ni esperas bloqueantes. El control de alto nivel puede permanecer dormido mientras una trayectoria conocida se ejecuta.

El contador de posición ejecutada puede conservar la representación canónica entera actual. La posición deseada y los coeficientes pueden usar punto fijo. No es obligatorio convertir el contador público o persistido a punto fijo si ello no aporta nada.

## 4. Unidades, hardware y frecuencias

Derivar siempre del perfil de montura: `full_step_deg`, `gear_ratio`, `canonical_microsteps`, `slew_microsteps`, `max_slew_dps`, `max_manual_dps` y límites. No duplicar configuraciones numéricas en producción ni en comentarios. Las tablas siguientes son resultados analíticos de los perfiles descritos en los documentos de entrada, no parámetros nuevos ni una auditoría del commit BASE02.

```text
C = canonical_microsteps
M = active_microsteps
R = gear_ratio
θ = full_step_deg
q = C / M                       [unidades canónicas / pulso]
u = θ / (C × R)                 [grados / unidad canónica]
f_step = |v| × R × M / θ         [pulsos / segundo]
v_cap = f_segura × θ / (R × M)  [grados / segundo]
```

Para conservar un quantum canónico entero, M debe ser una resolución soportada por el TMC y compatible con C (M divide C). Cualquier ampliación de resolución por encima de C queda fuera del diseño inicial.

### 4.1 Tasas derivadas del perfil actual (1,8°)

| Montura | C | R | Canónicos/grado | Tracking sideral @C | MoveAxis máximo @C | Slew máximo @8 |
|---|---:|---:|---:|---:|---:|---:|
| NRM-HA | 64 | 300 | 10.666,67 | 44,6 Hz | 10.667 Hz | 8.000 Hz |
| BFT | 64 | 500 | 17.777,78 | 74,3 Hz | 17.778 Hz | 8.889 Hz |
| Monturita | 128 | 4 | 284,44 | 1,19 Hz | 1.138 Hz | 178 Hz |

Se utiliza la tasa sideral aproximada 0,004178°/s y las velocidades máximas informadas por los análisis de entrada (NRM-HA 6/1°/s, BFT 4/1°/s, Monturita 10/4°/s, slew/manual). Verificar contra BASE02 antes de implementar.

### 4.2 Motores futuros

Para NRM-HA y BFT están previstos StepperOnline 17HM19-1684S, NEMA 17, 0,9°, 400 pasos completos/vuelta, corriente nominal 1,68 A/fase, driver TMC2209. No alterar todavía los perfiles ni mezclar el cambio físico de motor con el experimento.

Referencia del motor: https://www.stepperonline.es/nema-17-bipolar-0-9deg-44ncm-62-3oz-in-1-68a-2-8v-42x42x47mm-4-hilos-17hm19-1684s

Con 0,9° las tasas para una misma velocidad angular y M se duplican: tracking NRM-HA ≈89 Hz y BFT ≈149 Hz; slew a 8 microsteps ≈16.000 y 17.778 Hz; manual máximo a 64 ≈21.333 y 35.556 Hz, respectivamente. Monturita permanece según su propio perfil. Las prestaciones mecánicas seguras deben medirse con motor, alimentación, transmisión y carga reales; el torque de retención no basta.

## 5. Presupuesto temporal y política de recuperación

40 kHz (25 µs por tick) es el primer candidato experimental; 10 y 20 kHz son alternativas si permiten satisfacer los requisitos con las resoluciones y limitaciones acordadas. No afirmar que 40 kHz sea óptimo ni que una frecuencia menor sea inviable simplemente por no alcanzar el máximo manual a resolución canónica: se permite limitar el joystick y seleccionar M antes de un movimiento independiente.

Se distinguen:

- F_tick: frecuencia del reloj, oportunidades de emisión por eje.
- F_hard: techo efectivo de pulsos, limitado por F_tick, temporización STEP/DIR, latencia de CPU y capacidad mecánica a la resolución activa, incluyendo recuperaciones breves.
- F_normal: techo de velocidad planificada. Candidato inicial: F_normal ≤ 0,5 × F_hard. El margen es experimental, no una garantía física.

F_hard puede ser igual a F_tick si las mediciones lo justifican. Si no, limitar las oportunidades de emisión mediante el intervalo mínimo real o utilizar una frecuencia de tick inferior. Una ISR tardía no puede generar dos pulsos excesivamente próximos aunque correspondan a ticks distintos. No efectuar ráfagas de pulsos para compensar interrupciones omitidas.

El límite de cada eje debe combinarse con la capacidad de atender ambos simultáneamente. Un techo matemático de frecuencia no certifica la velocidad angular ni la aceleración del motor.

Ejemplo con avance normal de 0,25 pulsos/tick: si transcurren diez ticks sin emisión, el objetivo avanza 2,5 pulsos; se emite uno y queda 1,5. El tick siguiente acumula 1,75, emite uno y queda 0,75; el siguiente acumula 1,0 y emite uno. Recuperación natural sin algoritmo especial, siempre que los intervalos eléctricos y mecánicos permitan emitir en cada oportunidad.

```c
// Conceptual: no incluye sincronización, temporización eléctrica ni límites.
advance_curve_to_actual_time();
error = desired - executed;
if (error >= quantum && can_emit_forward()) {
    emit_forward_step();
    executed += quantum;
} else if (error <= -quantum && can_emit_reverse()) {
    emit_reverse_step();
    executed -= quantum;
}
```

No usar un while para materializar la deuda en una sola ISR. Conservar el desplazamiento devengado mientras la trayectoria siga siendo válida. Si la tasa normal es menor que la capacidad real de emisión, existe margen para recuperar pequeñas demoras. Una demora excesiva, una trayectoria caducada o una deuda que ya no puede recuperarse de forma segura requiere una política de fallo acotada, a definir con mediciones. No añadir inicialmente rampas especiales de recuperación.

## 6. Curvas y aritmética de punto fijo

### 6.1 Representación

Priorizar rectas y parábolas por segmentos. No introducir cúbicas, jerk limitado o perfiles S sin necesidad. El perfil actual de rampas se auditará en BASE02 y, si corresponde, se comparará con BASE01 para conservar o recuperar su suavidad. No asumir que la rampa vigente es de aceleración constante.

Para un tramo de aceleración constante: P(t)=P0+v0·t+a·t²/2. Para velocidad constante: a=0. Una trayectoria finita puede contener aceleración, crucero y desaceleración, o solo aceleración y desaceleración si es corta. Los segmentos se precalculan completos, con fronteras temporales, posición y velocidad coherentes. No son buffers de pulsos ni requieren república periódica.

### 6.2 Diferencias finitas

Con paso temporal h=1/F_tick y P medida en unidades canónicas:

```text
D1 = v0·h + a·h²/2
D2 = a·h²
P_next = P + D1
D1_next = D1 + D2
```

El orden de actualización importa: esta definición utiliza primero D1 y después lo incrementa. Si se elige el orden inverso, recalcular el coeficiente inicial correspondiente. No mezclar convenciones.

Para avanzar n ticks:

```text
P_new = P + n·D1 + n(n-1)/2·D2
D1_new = D1 + n·D2
```

El camino habitual n=1 solo necesita sumas; la recuperación excepcional puede utilizar multiplicaciones enteras verificadas y acotadas. Si un intervalo atraviesa un cambio de segmento, inicio/vencimiento de guía o cambio de consigna, integrar separadamente los tramos correspondientes. No extrapolar la última aceleración fuera de su vigencia. Horner o la evaluación directa son referencias independientes útiles para tests y candidatos de comparación si las mediciones lo justifican; no prohibir operaciones necesarias por una estimación de costo.

### 6.3 Escala y precisión

Candidatos sobre int64_t firmado: Q32.32, Q28.36 y Q24.40 (la parte entera incluye el signo). La posición máxima no es suficiente para justificar el formato: también se necesitan cotas de diferencias, coeficientes, productos intermedios, deuda y redondeo.

Para escala S=2^F, redondeo al más cercano de D1 y D2, y P inicial exacta, una cota de error de posición tras n ticks sin reajuste de coeficientes es:

```text
|E_num| ≤ n/(2S) + n(n-1)/(4S)  [unidades canónicas]
```

Si P inicial también se cuantiza, sumar su error inicial. Esta cota no incluye error de reloj, error del perfil matemático ni cuantización de pulsos físicos.

A 40 kHz, contribución máxima del redondeo de D2 por tramo:

| Duración | Q32.32 | Q28.36 | Q24.40 |
|---|---:|---:|---:|
| 1 s | 0,0931 | 0,00582 | 0,000364 |
| 2 s | 0,3725 | 0,0233 | 0,00146 |
| 5 s | 2,3283 | 0,1455 | 0,00909 |
| 10 s | 9,3132 | 0,5821 | 0,03638 |

En tracking lineal, D2=0. Q32.32, a 40 kHz, tiene un error máximo de redondeo de D1 de aproximadamente 0,01676 unidades canónicas por hora (0,00566″/h para NRM-HA 1,8°). El error de reloj y la resolución física son independientes. No afirmar ausencia de deriva.

Rangos absolutos aproximados de posición representable en unidades canónicas: Q32.32 ±2.147 millones; Q28.36 ±134 millones; Q24.40 ±8,39 millones. Como envolvente de análisis, BFT 0,9° a ±180° requiere ±6,4 millones; la diferencia entre extremos es 12,8 millones, que no cabe en Q24.40. Esta envolvente no modifica sus límites operativos. NRM-HA 1,8° tiene 3,84 millones de unidades por vuelta, no por semivuelta. Q28.36 resulta un candidato atractivo por su margen de rango y precisión, sin mayor costo en sumas de 64 bits, pero se elegirá tras verificar el perfil real y todas las operaciones intermedias. No seleccionar múltiples escalas si una sola satisface el error y el rango.

El destino finito se fijará de manera explícita; la cuantización de coeficientes no debe crear una corrección brusca al final de la trayectoria. Validar continuidad, velocidad final y llegada representable. Si un coeficiente de aceleración cuantiza a cero o la desviación supera el presupuesto, cambiar la escala o representación antes de agregar lógica correctiva.

## 7. Tiempo real y ejecución eléctrica

Usar una base temporal monótona de hardware compartida conceptualmente por planificador y generador. Un contador que incrementa solo por entrada a la ISR no detecta alarmas perdidas; calcular ticks transcurridos a partir del reloj real y conservar la referencia temporal. No mezclar ticks y microsegundos sin un mapeo definido de origen y unidad. Considerar el redondeo de los deadlines al reloj escogido.

GPTimer es el mecanismo inicial, no una tarea periódica de software. La implementación concreta de STEP HIGH/LOW (por ejemplo, fases de timer) se decidirá en el análisis de hardware. Debe garantizar ancho mínimo HIGH y LOW, DIR setup/hold, ausencia de pulsos espurios en la inversión y separación real de pulsos, incluyendo ISR demorada. No asumir que escribir DIR y STEP consecutivamente satisface el datasheet. No mantener una espera ocupada larga dentro de la ISR. Si los flancos requieren eventos adicionales, incluirlos en el presupuesto de CPU.

Contabilizar cada flanco válido exactamente una vez; no contabilizar pasos no emitidos. Eliminar la contabilidad de batches comprometidos, pero conservar el tratamiento del pulso individual en curso, la confirmación de reposo y la incertidumbre cuando no puede garantizarse la emisión o el estado eléctrico.

No aceptar como hecho la estimación de 0,5–1 µs por ISR ni 4 % de CPU a 40 kHz. Son hipótesis de rendimiento. A 240 MHz hay 6.000 ciclos teóricos entre ticks de 25 µs, compartidos con el resto del sistema. Medir en condiciones reales, incluyendo dos ejes, ISR de flancos, lectura de reloj, sincronización, USB/STATE, fallos y caminos excepcionales. Importan máximos y distribución de latencias, no solo promedios. La estabilidad del reloj y el jitter de salida deben evaluarse por separado del error numérico.

## 8. Comportamiento de los movimientos

### 8.1 Tracking

Curva lineal permanente con tasa firmada, una vez iniciada no requiere nuevas publicaciones. Resolución canónica alta y constante. Dimensionar la capacidad para la máxima combinación válida de tracking y guía, obtenida del contrato real de PulseGuide, no asumir que `max_manual_dps` equivale a máxima tasa de guiado. No degradar la precisión de una corrección válida por saturación silenciosa; el planificador debe reservar capacidad para las combinaciones admitidas.

### 8.2 PulseGuide

Corrección adicional por eje, descrita por velocidad firmada g, instante de inicio t0 y duración T. C(t)=g·clamp(t-t0,0,T). La posición total es Pmain(t)+C(t) más las correcciones anteriores consolidadas. Al vencer, conservar el desplazamiento devengado y limpiar la curva temporal, no borrar el desplazamiento.

Un nuevo PulseGuide del mismo eje interrumpe el anterior en el instante efectivo de reemplazo, conserva lo devengado y publica la nueva corrección. Incrementar un contador de diagnóstico de reemplazos. RA y DEC pueden tener correcciones concurrentes independientes. No implementar colas de curvas de guiado. Integrar la corrección anterior antes de sustituir sus parámetros. No aplicar retrospectivamente la nueva velocidad a un intervalo anterior a su entrada en vigor.

El vencimiento temporal no implica que todos los pulsos devengados se hayan emitido. En tracking el desplazamiento pendiente permanece en la curva total; en guiado independiente no finalizar como reposo hasta resolver los pasos enteros pendientes o un límite/fallo. La fase menor que un pulso no debe impedir la finalización. Conservar el significado público de `guiding` y las reglas de PulseGuide independiente; auditar BASE02 si existen diferencias. Durante slew rechazar PulseGuide. La interacción específica con MoveAxis se conservará según el contrato vigente y se discutirá si presenta una ambigüedad; no sumar indiscriminadamente velocidades manuales y de tracking.

### 8.3 MoveAxis

Cambiar la pendiente en el instante efectivo de aplicación, manteniendo continuidad de posición deseada. Conservar semántica de velocidad absoluta, manejo independiente de ejes, consigna más reciente y restauración de tracking. No introducir rampas nuevas para MoveAxis en este experimento si no son necesarias para reproducir el contrato vigente.

Si se usa joystick mientras hay tracking, mantener MRES y limitar la velocidad según el presupuesto del eje. No reconfigurar el driver. Para desplazamientos largos, usar GoTo/movimiento finito: detener tracking, seleccionar resolución apropiada y recuperar tracking al finalizar normalmente. Una sesión manual independiente puede seleccionar MRES desde su velocidad máxima de perfil y conservarlo hasta terminar. Durante slew rechazar MoveAxis. No agregar watchdog de seguimiento externo ni implementar MA08 en esta etapa.

### 8.4 Slew, HOME, relativos y flip

Construir una trayectoria completa antes de emitir; considerar posición inicial, destino alcanzable, velocidades, aceleración/frenado y límites. Cada eje puede terminar en un instante distinto; la finalización de uno no cancela al otro. No confundir el fin temporal de la curva con la llegada física contabilizada. Mantener el objetivo final fijo hasta resolver el desplazamiento restante permitido. Distinguir destino alcanzado, truncamiento por límite, STOP y fallo. Mantener la semántica de PARK (no convertirlo en GoTo).

Para GoTo y relativos se acepta el destino alcanzable más cercano dentro de los límites. No introducir corrección fina adicional al final de un slew normal. El error de redondeo máximo, si existe un punto de la retícula a ambos lados y no lo restringe un límite, es medio pulso. La retícula parte de la posición inicial efectiva, no necesariamente de cero.

Con los futuros motores 0,9°, a 8 microsteps el error máximo teórico es ±0,675″ NRM-HA y ±0,405″ BFT; a 4 es ±1,35″ y ±0,81″. No son errores mecánicos medidos. Cerca de límites, usar un destino alcanzable permitido aunque el error exceda medio pulso.

HOME debe conservar exactamente la referencia mecánica original. Seleccionar MRES compatible con llegar a cero desde la posición de partida; si no es posible con la velocidad prevista, evaluar una resolución más fina y limitar la velocidad. Verificar la fase eléctrica del TMC en las transiciones. No redefinir HOME ni corregir contadores para aparentar llegada.

La prioridad de REF02 es recuperar las rampas suaves de BASE01 sin reproducir la complejidad de los batches. La continuidad matemática de velocidad ayuda, pero la suavidad mecánica exige mediciones reales: la retícula temporal de pulsos, MRES, chopper, carga y resonancias pueden introducir saltos aunque la curva sea continua.

## 9. Microstepping y límites de velocidad

Seleccionar una resolución soportada al construir la trayectoria o comenzar la sesión, usando la máxima velocidad prevista y el margen seguro. Conservar la resolución hasta el final. El quantum es constante en el camino crítico.

| Movimiento | Política |
|---|---|
| Tracking y guía | Conservar resolución alta; reservar capacidad de guía |
| Joystick durante tracking | Conservar MRES; limitar velocidad efectiva |
| MoveAxis independiente | Seleccionar antes de la sesión según el máximo de perfil |
| Slew | Seleccionar desde el pico de la curva |
| HOME | Seleccionar además según alcanzabilidad exacta del cero |
| Cometas/satélites (futuro) | Seleccionar según envolvente prevista con margen; no implementar ahora |

La consigna efectiva no excederá el máximo del perfil ni el derivado de F_normal y MRES. Reportar correctamente la velocidad aplicada mediante el contrato existente. No aumentar los máximos mecánicos actuales. Mantener la resolución constante también durante recuperación de retrasos.

La transición MRES requiere inhibición de pulsos, reposo eléctrico, confirmación del driver y coherencia de fase y posición. La posición canónica no cambia de significado ni se redondea artificialmente al cambiar MRES. La alcanzabilidad de un destino depende de la posición inicial, el quantum y la fase eléctrica real. No afirmar que la interpolación del TMC garantiza exactitud mecánica.

## 10. STOP, fallos, concurrencia y seguridad

STOP normal inhibe nuevos flancos de subida, finaliza correctamente el pulso en curso, cancela curvas y correcciones y elimina la deuda de desplazamiento. La posición deseada se ancla a la ejecutada definitiva. No conserva el resto fraccional de una trayectoria cancelada. No restaura tracking después de STOP/PARK global. Una parada suave puede modelarse como otra curva de frenado, pero no se incorpora una operación adicional sin requisito.

Mantener las garantías de admisión y generaciones desarrolladas en REF01 y etapas previas: publicación transaccional, invalidación de comandos anteriores a STOP, confirmación de reposo asociada a la generación correcta, no reapertura en ERROR/PARKED ni tras fallos no resueltos. Un STOP debe llegar independientemente de la capacidad de la cola. Preservar `position_uncertain` y la política de fallo ante estados eléctricos o mecánicos no confiables. No limpiar errores mediante STOP, retorno de alimentación o unpark.

El generador comprueba límites antes de cada pulso sobre la posición proyectada. No emitir fuera del intervalo operativo; conservar la política vigente de recuperación hacia el interior y los límites duros. Un eje en límite no debe arrastrar indebidamente al otro. No confundir un destino alcanzado con un movimiento truncado. Revisar también cambios de límites durante movimiento.

Conservar la cola FreeRTOS y la serialización existentes inicialmente. La coalescencia de MoveAxis no demuestra que todos los comandos puedan descartarse o reordenarse. Una simplificación de la cola podrá evaluarse después con evidencia, como trabajo separado. No introducir slots de 1–2 comandos como requisito.

La ISR y el planificador comparten un contrato de publicación coherente: posición, tiempos, curva, quantum, límites, generación y estado asociado no pueden sufrir tearing ni versiones mezcladas. ESP32-S3 es de 32 bits; los int64_t compartidos no son automáticamente atómicos. Elegir un único mecanismo breve de sincronización, sin secciones críticas largas ni I/O bloqueante dentro de ellas. STATE utiliza snapshots coherentes y serializa fuera de la sección crítica. READY/PARKED solo se publican cuando el generador confirma la condición correspondiente, sin pulso pendiente.

## 11. Alcance en producción y pruebas

La auditoría de BASE02 identificará las rutas exactas; no presumir que los archivos de REF01 conservan los nombres o estructura de versiones anteriores. El impacto esperado se concentra en `main/motors/`, inicialización de periféricos, estado, temporización, STOP, fallos, microstepping y compilación. Dos módulos candidatos son `motors_curve.c` y `motors_step_generator.c`; nombres provisionales. La tarea de movimiento seguirá coordinando las operaciones de alto nivel.

Eliminar en la rama experimental, cuando ya no tengan consumidores, RMT, ping-pong, buffers de símbolos, callbacks de transmisión, drenajes y contabilización por batch. No conservar una implementación híbrida ni un selector de backends en producción. Git es el mecanismo de reversión. No eliminar la confirmación de reposo, las transiciones seguras, los estados funcionales ni las protecciones por el mero hecho de que desaparezca RMT.

Conservar protocolo CDC, geometría, casos de uso mount, perfiles, driver TMC UART, política de límites y gateway mount_panel. No modificar MA05, MA08, Sync, modelo multipunto, compensación polar, cometas, satélites ni ISS. La representación matemática puede facilitar esos trabajos sin introducir sus requisitos ahora.

### 11.1 Tests host

Conservar tests de contratos, geometría, perfiles, admisión, STOP, fallos, límites, restauración de tracking y finalización. Sustituir los tests específicos de RMT por pruebas equivalentes de las garantías de seguridad, no simplemente eliminarlos. Adaptar el harness con un reloj virtual pequeño y emisión de pasos observable. No construir un emulador de hardware complejo.

Pruebas matemáticas con oráculo independiente: tracking largo en todos los perfiles, rampas cortas/largas y de ambos signos, cambios de segmento, precisión y desbordamientos, avance de múltiples ticks, guía con vencimiento/reemplazo entre ticks, independencia RA/DEC, continuidad MoveAxis, inversión sin paso espurio, cancelación STOP, destinos alcanzables, límites y MRES. Validar intervalos de emisión, no solo conteo final.

### 11.2 Tests CDC

Reutilizar la suite, sin relajar expectativas para esconder regresiones. Cambios de comportamiento ya acordados (por ejemplo limitación de joystick o cuantización de destino sin ajuste fino) deben identificarse explícitamente, comprobarse contra el contrato público y justificarse antes de adaptar una prueba. Conservar expectativas de seguridad y referencia mecánica. Derivar parámetros de CAPABILITIES y límites efectivos de STATE, sin duplicar valores de perfiles.

Prohibido redefinir HOME desde pruebas CDC, fixtures o limpieza. `home` mueve hacia la referencia existente; no usar `set_home` para corregir resultados. Ante ERROR, posición incierta, referencia incorrecta o fallo de HOME, detener la suite y no continuar moviendo. No ejecutar pruebas que modifiquen límites sin autorización explícita. No limpiar incertidumbre para seguir probando.

## 12. Validación y criterio de adopción

Orden de prioridad: seguridad mecánica; precisión de tracking y guía; suavidad y repetibilidad; compatibilidad; reducción real de complejidad; capacidad y rendimiento suficientes. No es obligatorio superar el máximo de RMT ni alcanzar un porcentaje arbitrario de CPU.

Medir pulsos reales con analizador lógico: períodos, jitter (distribución y máximos), ancho HIGH/LOW, DIR setup/hold, tasa sostenida, flancos reales vs contadores, recuperación tras demoras y latencia de STOP. Medir CPU bajo consultas STATE y USB, con RA/DEC simultáneos, velocidades máximas admitidas y transiciones. El cálculo de error numérico debe ser independiente de los pulsos contabilizados. Definir los presupuestos cuantitativos de aceptación a partir de resolución, exposición, restricciones eléctricas y referencia medida; no fijar arbitrariamente un límite universal de jitter.

Validación física en Monturita primero: comprobar referencia marcada, ida/vuelta, movimientos positivos y negativos, cambios MRES, ambos ejes, STOP, tracking, guía, movimiento manual y rampas. Existe un antecedente de deriva física durante MA04 (aprox. 10° RA y 8° DEC reportados); su causa no está demostrada. No atribuir su resolución a la eliminación de RMT sin verificar físicamente. No pasar a monturas pesadas mientras exista discrepancia de posición. Luego validar NRM-HA/BFT con los motores instalados y posteriormente repetir cuando se cambien a 0,9°.

Comparar PHD2 y calidad de tracking/guía con la referencia disponible, y suavidad de rampas con BASE01 además de BASE02. Una posición final correcta no demuestra regularidad durante una exposición. Las fotografías de cometas pueden requerir exposiciones largas; no asumir que todo seguimiento no sideral tolera jitter.

Comparar complejidad con BASE02 y BASE01: líneas de código, módulos, estado compartido, mecanismos de sincronización, binarios, número de caminos físicos, pruebas y carga real. Menos líneas no bastan para aprobar. Si hay una degradación significativa de seguridad, guiado, tracking o suavidad, no adoptar REF02 hasta resolverla; si no es viable sin perder la ventaja estructural, regresar a BASE02.

## 13. Plan de acción

### BASE02 — Checkpoint previo (responsable del proyecto)

- Finalizar el cierre documental de REF01, registrar regresión física de rampas y mediciones disponibles.
- Commit y tag BASE02; registrar hash, perfil, versión de ESP-IDF, builds y tests disponibles. Conservar BASE01.
- Crear rama experimental desde ese commit, sin alterar la rama de recuperación. No declarar validación física completa.

### REF02.1 — Auditoría matemática y del código de BASE02 (COMPLETADO)

Sin modificar producción. Revisar el árbol real y contratos, identificar productores de comandos, estado, locks, barreras STOP, notificaciones, TMC MRES/chopper, límites, referencias HOME, curvas y estimadores de rampas actuales. Mapear dependencias RMT hasta compilación y harness, y clasificar archivos en conservar/modificar/eliminar. Distinguir lógica de negocio de infraestructura física. Verificar también el código anterior de rampas en BASE01.

Recalcular tasas, rangos de punto fijo, errores por curva, duración de tramos, productos intermedios y alcanzabilidad de destinos para los tres perfiles y motores actuales/futuros. Resolver el formato numérico y convención exacta de diferencias finitas. Proponer presupuesto temporal inicial, tiempos STEP/DIR según datasheet/driver real, fuente de tiempo y mecanismo de flancos. Identificar contratos que puedan verse afectados por limitación de velocidad y cuantización de destino.

Entregar informe `ref02_1.txt` (nombre propuesto) con referencias a código, fórmulas verificables, inventario de archivos/tests, decisiones demostradas, incertidumbres, diseño mínimo de experimento y criterios medibles. No repetir los documentos originales. No implementar ni flashear; consultar únicamente decisiones que impliquen cambiar requisitos o aumentar complejidad.

### REF02.2 — Generador experimental mínimo (COMPLETADO)

Implementar núcleo matemático y temporización física mínima, con dos ejes, reloj real y pruebas deterministas. No integrar todavía toda la máquina de comandos. Compilar y medir el generador sobre ESP32-S3 con autorización del responsable; comenzar con señales observables sin carga mecánica peligrosa. Evaluar frecuencia, jitter, recuperación, CPU y flancos. Elegir F_tick y techo seguro preliminar según resultados, no por el valor teórico de 40 kHz. Detenerse si el núcleo no cumple los requisitos.

[COMPLETADO] Etapas cerradas: REF02.2A núcleo matemático puro (ref02_2a.txt), REF02.2B generador físico GPTimer (ref02_2b.txt), REF02.2C instrumentación y validación (ref02_2c.txt).  Validación computacional y mecánica satisfactoria (Monturita, MRES=128, StealthChop: SEQUENCE OK, retorno contabilizado y físico, fault=0).  Se conservan para REF02.3 el núcleo motors_curve, el generador motors_step_generator y su capa hardware motors_step_generator_hw; las aplicaciones experimentales se eliminaron en la limpieza previa al checkpoint.

### REF02.3 — Integración y eliminación de RMT (siguiente)

En la rama experimental integrar el generador con las protecciones y API existentes. Migrar primero trayectorias continuas (tracking/guía y MoveAxis), luego movimientos finitos y transiciones; orden concreto sujeto a la auditoría de BASE02. No mantener una arquitectura híbrida como solución final. Si se necesitan pasos intermedios de trabajo, no declararlos listos para uso físico. Eliminar código y stubs RMT sin consumidores. Ejecutar builds y host por perfil en cada paso. No cambiar motores ni ampliar alcance a MA05.

### REF02.4 — Validación comparativa

Ejecutar host, builds, recolección y CDC con protecciones físicas. Comparar con BASE01/BASE02. Validar Monturita y luego monturas grandes bajo supervisión, y comprobar PHD2. Registrar métricas, casos fallidos, diferencias de contrato y cualquier incertidumbre. No modificar origen para enmascarar desviaciones.

### REF02.5 — Decisión

Adoptar únicamente si cumple los criterios y existe una simplificación real. De lo contrario conservar el resultado experimental como rama y volver a BASE02 para resolver las rampas de REF01. Continuar MA05 y etapas posteriores solo después de decidir qué arquitectura se adopta.

## 14. Hipótesis descartadas y cuestiones abiertas

**Descartadas como decisiones o garantías:** RMT híbrido; microstepping dinámico durante una trayectoria; batches periódicos de pulsos o posiciones; ajuste fino al finalizar todo GoTo; colas de curvas PulseGuide; sustitución inmediata de la cola de comandos por slots; Q32.32 suficiente para toda aceleración sin demostrarlo; 40 kHz óptimo por cálculo de tasa solamente; consumo CPU del 4 % demostrado; jitter irrelevante; contador de entradas a ISR equivalente al tiempo real; tracking sin error numérico; signo absoluto de posición como regla de inversión; fin de curva equivalente a reposo; conservar deuda tras STOP; contabilidad GPIO equivalente a medición física; causa de la deriva MA04 resuelta por eliminar RMT.

**Abiertas para REF02.1/2:** escala final; forma de reproducir las rampas suaves; representación de fronteras y reloj; temporización de flancos; política acotada de demora extraordinaria; frecuencia y margen realmente seguros; transición MRES y fase eléctrica; contratos específicos de guía/manual y destinos; métricas de aceptación. Resolver únicamente lo que resulte necesario, con cálculos o mediciones, sin crear soluciones preventivas complejas.

## 15. Procedencia y límites

Fuentes de consolidación: los tres documentos REF02 aportados (diseño conceptual, análisis numérico y evaluación del hardware), más las decisiones posteriores sobre BASE02, recuperación, microstepping y regresión de suavidad. Las cotas y correcciones matemáticas de este documento se derivan de esas unidades y perfiles; las cifras de hardware son ilustrativas hasta auditar el commit real. No se ha auditado todavía el código definitivo de BASE02, ejecutado builds ni realizado mediciones físicas como parte de esta consolidación.

La hipótesis central permanece: una trayectoria de posición temporal y un generador pequeño que materializa el error pueden sustituir buena parte de la complejidad de RMT. REF02 debe demostrarla; no darla por cierta por anticipado.
