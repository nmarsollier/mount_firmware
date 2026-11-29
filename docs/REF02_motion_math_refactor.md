# REF02 — Generador de movimiento basado en curvas matemáticas temporales

**Proyecto:** mount_firmware  
**Estado:** Diseño conceptual acordado. Implementación experimental pendiente.  
**Dependencia:** Finalización de REF01.  
**Carácter:** Experimental, sujeto a validación matemática, electrónica y mecánica.

---

## 1. Objetivo

Evaluar una arquitectura alternativa de generación de movimiento que sustituya completamente RMT y la planificación de batches de pulsos por un modelo matemático de posición en función del tiempo.

El objetivo principal no es aumentar las prestaciones de las monturas, sino reducir la complejidad del firmware, eliminar problemas de sincronización asociados a los buffers y conseguir una ejecución más sencilla, determinista y verificable.

Se debe conservar la funcionalidad existente, priorizando especialmente la calidad del tracking sideral y la precisión de PulseGuide.

REF02 no debe interferir con el desarrollo ni la finalización de REF01.

## 2. Motivación

La arquitectura basada en RMT presenta ventajas importantes en la generación autónoma de señales eléctricas, pero requiere que el firmware administre:

- Planificación anticipada de pulsos.
- Generación y mantenimiento de buffers.
- Transmisiones pendientes.
- Drenaje de batches.
- Contabilización de pulsos comprometidos y completados.
- Invalidación de movimientos previamente planificados.
- Transiciones entre velocidades.
- Coordinación entre ambos ejes.
- Recuperación ante errores de transmisión.
- Sincronización entre el ejecutor y los cambios de estado.

Parte de esta complejidad existe como consecuencia del mecanismo de generación de pulsos, no como consecuencia de los requisitos funcionales de la montura.

REF02 busca eliminar estos problemas por diseño, sustituyendo la planificación de pulsos por la planificación matemática de posiciones.

## 3. Principio fundamental

El movimiento de cada eje se representa mediante una función matemática de posición respecto del tiempo.

Se distinguen tres conceptos:

- Posición deseada: posición correspondiente a la trayectoria matemática en el instante actual.
- Posición ejecutada: posición calculada a partir de los pulsos efectivamente emitidos.
- Quantum: desplazamiento canónico representado por cada pulso físico, según el microstepping configurado.

La diferencia entre posición deseada y ejecutada determina si corresponde generar un pulso.

El generador físico no necesita conocer el tipo de movimiento solicitado.

Tracking, PulseGuide, MoveAxis, GoTo y HOME deben utilizar el mismo mecanismo de generación.

La posición ejecutada representa los pasos emitidos, no una medición independiente de la posición mecánica real. Sin encoders no es posible garantizar la detección de pasos perdidos por el motor.

## 4. Arquitectura conceptual

```text
Protocolo CDC / Comandos
          |
          v
Gestión de movimiento y seguridad
          |
          v
Planificador matemático
          |
          +--------------------+
          |                    |
       Curva RA             Curva DEC
          |                    |
          +--------------------+
                     |
                     v
          Generador STEP/DIR
          Timer de hardware común
                     |
          +----------+----------+
          |                     |
       TMC2209 RA            TMC2209 DEC
```

La arquitectura se divide conceptualmente en dos responsabilidades principales.

### 4.1. Planificador

Responsable de:

- Construir curvas de movimiento.
- Calcular velocidades y aceleraciones.
- Determinar destinos.
- Seleccionar el microstepping.
- Validar las restricciones mecánicas.
- Gestionar comandos y transiciones.
- Publicar las trayectorias de forma coherente.
- Administrar los estados funcionales de la montura.

El planificador debe funcionar principalmente por eventos.

No debe necesitar ejecutarse periódicamente para mantener un movimiento cuya trayectoria ya es conocida.

### 4.2. Generador físico

Responsable de:

- Obtener el tiempo actual.
- Evaluar el avance matemático de cada eje.
- Comparar la posición deseada con la ejecutada.
- Emitir los pulsos STEP/DIR correspondientes.
- Actualizar la posición ejecutada.
- Respetar los límites de movimiento.
- Inhibir inmediatamente nuevos pulsos ante STOP o fallos.

Debe ser un componente pequeño, eficiente y con un costo computacional predecible.

No debe realizar cálculos astronómicos, operaciones UART, asignaciones dinámicas ni operaciones bloqueantes.

## 5. Reloj y frecuencia de ejecución

Se utilizará un timer de hardware de frecuencia fija, compartido por ambos ejes.

Cada tick representa una oportunidad de emitir un pulso físico por eje.

No todos los ticks deben generar un pulso.

La frecuencia se seleccionará considerando:

- Capacidad real del ESP32-S3.
- Tiempos eléctricos de STEP/DIR.
- Capacidad del TMC2209.
- Características de los motores.
- Microstepping seleccionado.
- Reducción mecánica.
- Carga física.
- Margen de seguridad.
- Capacidad de recuperación ante demoras ocasionales.

No tiene sentido establecer una frecuencia de emisión superior a la capacidad segura del conjunto mecánico y electrónico.

Se evaluarán frecuencias como 10, 20 y 40 kHz durante la experimentación, sin establecer anticipadamente una frecuencia definitiva.

Se permitirá como máximo un pulso físico por eje en cada tick, respetando también el intervalo mínimo real entre pulsos consecutivos.

La implementación deberá resolver correctamente los flancos HIGH y LOW de STEP y los tiempos de establecimiento y mantenimiento de DIR.

## 6. Representación matemática

Las curvas deberán representar posición respecto del tiempo.

Inicialmente se considerarán funciones de bajo orden:

- Lineales para movimientos a velocidad constante.
- Cuadráticas para movimientos con aceleración constante.
- Curvas de mayor orden únicamente cuando exista una necesidad demostrada.

Una curva general podría expresarse como:

```text
P(t) = A + B*t + C*t² + D*t³
```

No es obligatorio implementar polinomios cúbicos si las curvas lineales y cuadráticas son suficientes para reproducir los perfiles de movimiento actuales.

Se priorizará la representación matemática más sencilla que permita conservar el comportamiento requerido.

## 7. Aritmética entera de punto fijo

La generación de movimiento utilizará preferentemente enteros de 64 bits con representación de punto fijo.

Las unidades internas estarán relacionadas con los microsteps canónicos de cada montura, no con grados ni coordenadas astronómicas.

La posición matemática podrá representar fracciones de un microstep físico.

Se evaluarán formatos como:

- Q32.32.
- Q28.36.
- Q24.40.

Estos formatos son candidatos, no decisiones definitivas.

La escala se seleccionará mediante análisis matemático considerando:

- Posiciones mecánicas máximas.
- Resolución canónica.
- Velocidades máximas.
- Frecuencia del timer.
- Precisión del tracking durante sesiones prolongadas.
- Cuantización de aceleraciones.
- Duración de las curvas.
- Operaciones intermedias.
- Riesgo de desbordamiento.
- Error acumulativo.

Se preferirá una escala única si resulta matemáticamente suficiente.

No se utilizarán escalas adicionales únicamente por conveniencia teórica.

## 8. Evaluación eficiente de curvas

Se evaluarán dos mecanismos principales.

### 8.1. Evaluación directa

Calcular la posición deseada a partir del tiempo real transcurrido.

El método de Horner permite evaluar polinomios con pocas operaciones.

```c
target = a + t * (b + t * (c + t * d));
```

Su principal ventaja es permitir calcular directamente la posición correspondiente a cualquier instante.

### 8.2. Diferencias finitas

Representar el avance mediante incrementos precalculados.

```c
position += delta1;
delta1 += delta2;
delta2 += delta3;
```

Esto permite evaluar una curva cúbica utilizando solamente tres sumas por tick.

Para curvas lineales o cuadráticas se necesitan todavía menos operaciones.

El planificador realiza los cálculos iniciales y el generador ejecuta únicamente las operaciones necesarias.

Se deberá contemplar correctamente el avance de varios ticks cuando exista una demora de CPU.

La decisión entre evaluación directa, diferencias finitas o una combinación matemática sencilla deberá basarse en precisión, rendimiento y complejidad real.

## 9. Generación física de pulsos

El núcleo conceptual del generador es:

```c
target = evaluate_curve(now);
error = target - executed_position;

if (error >= quantum) {
    emit_forward_step();
} else if (error <= -quantum) {
    emit_reverse_step();
}
```

Cada pulso efectivamente emitido actualiza la posición ejecutada utilizando el quantum correspondiente y la dirección física.

No se contabilizará un pulso que no haya sido generado.

No se emitirán múltiples pulsos consecutivos dentro de una misma iteración para recuperar retrasos.

El generador deberá conservar la fracción de desplazamiento pendiente mientras la trayectoria continúe siendo válida.

El código mostrado es conceptual. No incluye sincronización, temporización eléctrica ni protecciones.

## 10. Recuperación natural de retrasos

No se implementará inicialmente un algoritmo especial de recuperación.

La diferencia entre posición deseada y ejecutada representa naturalmente el desplazamiento pendiente.

Ejemplo:

En condiciones normales, cada tick representa un avance de 0,25 pulsos físicos. Se genera un pulso cada cuatro ticks.

Si la CPU demora diez ticks:

| Evento | Avance pendiente antes del pulso | Pulso emitido | Avance restante |
|---|---:|---:|---:|
| Reanudación | 2,50 | 1 | 1,50 |
| Tick siguiente | 1,75 | 1 | 0,75 |
| Tick siguiente | 1,00 | 1 | 0,00 |
| Tick siguiente | 0,25 | 0 | 0,25 |

La recuperación ocurre automáticamente utilizando las oportunidades de emisión disponibles.

La política será recuperar el desplazamiento lo más rápidamente posible dentro de la frecuencia segura, sin ráfagas de múltiples pulsos por tick.

La frecuencia normal de movimiento deberá dejar margen suficiente para esta recuperación.

No se agregarán rampas especiales de recuperación salvo que las pruebas físicas demuestren su necesidad.

Demoras extraordinarias o condiciones en las que ya no pueda garantizarse una ejecución segura deberán tratarse como situaciones de fallo. No se recuperará indefinidamente una trayectoria obsoleta o insegura.

Recuperar la posición matemática no implica recuperar la calidad de una exposición afectada por una perturbación temporal.

## 11. Tracking sideral

El tracking se representa mediante una curva lineal permanente.

```text
P(t) = P0 + Vtracking * (t - T0)
```

La curva se publica al iniciar el tracking.

No requiere actualizaciones periódicas mientras se mantenga la misma tasa.

El generador puede continuar ejecutando el tracking independientemente de que el planificador esté procesando comandos o consultas de estado.

Se conservará una resolución de microstepping elevada y constante.

La precisión y regularidad del tracking sideral constituyen uno de los criterios principales de aceptación de REF02.

## 12. PulseGuide

PulseGuide se representa mediante una curva de corrección temporal independiente de la curva principal.

Cada eje podrá tener una corrección activa.

Conceptualmente:

```c
typedef struct {
    int64_t increment;
    uint64_t start_tick;
    uint64_t end_tick;
} GuideCurve;
```

La corrección representa una velocidad adicional positiva o negativa durante un intervalo conocido.

Matemáticamente:

```text
C(t) = Vguide * clamp(t - Tstart, 0, Duration)

Ptotal(t) = Pmain(t) + C(t)
```

La curva principal no necesita modificarse para aplicar una corrección.

Al alcanzar el tiempo final:

- Se deja de incrementar la corrección.
- Se conserva el desplazamiento acumulado.
- Se elimina la estructura temporal de corrección.

El generador no necesita recibir un comando adicional para finalizar PulseGuide.

Si existe una demora que atraviesa el instante de finalización, solamente se integra el tiempo durante el cual la corrección estuvo vigente.

### Correcciones superpuestas

Si llega una nueva corrección sobre el mismo eje antes de finalizar la anterior:

- Se interrumpe la corrección anterior.
- Se conserva el desplazamiento producido hasta ese instante.
- Se instala la nueva corrección.
- Se registra el evento mediante un contador de diagnóstico.

No se implementarán colas de PulseGuide ni mecanismos complejos de combinación de correcciones sobre un mismo eje.

Las correcciones sobre RA y DEC son independientes y pueden coexistir.

Durante slew no se aceptarán correcciones PulseGuide.

La precisión de duración y desplazamiento de PulseGuide tendrá máxima prioridad junto con el tracking sideral.

## 13. MoveAxis

MoveAxis se representa mediante una curva cuya pendiente puede modificarse al recibir una nueva consigna.

Cada actualización debe conservar la continuidad de posición matemática.

No se generan nuevos batches ni se reinicia el generador físico.

Se mantendrá la semántica funcional actual de MoveAxis, incluyendo la restauración del tracking cuando corresponda.

No se modificará silenciosamente su contrato para convertirlo en una corrección aditiva de tracking.

### MoveAxis durante tracking

Cuando se utiliza MoveAxis mediante joystick para centrar un objeto:

- Se conserva el microstepping activo.
- Se limita la velocidad a la capacidad segura disponible.
- No se reconfigura el TMC2209.
- Se recupera el tracking al finalizar el movimiento manual.

No es necesario permitir velocidades extremadamente elevadas durante una operación de centrado.

Para desplazamientos largos se utilizarán movimientos finitos como GoTo.

### MoveAxis independiente

Cuando se inicia una sesión de movimiento manual independiente, el microstepping podrá seleccionarse según la velocidad máxima permitida por el perfil.

La resolución permanece constante durante toda la sesión.

Durante slew, MoveAxis deberá rechazarse en lugar de interrumpir o modificar inesperadamente una trayectoria finita.

## 14. Slew y movimientos finitos

GoTo, HOME y movimientos relativos se representarán mediante trayectorias completas precalculadas.

La trayectoria podrá contener segmentos matemáticos correspondientes a:

- Aceleración.
- Velocidad de crucero.
- Desaceleración.

Estos segmentos no son batches de pulsos.

Son una descripción matemática compacta de toda la trayectoria.

El generador deberá poder avanzar entre los segmentos sin depender de actualizaciones periódicas del planificador.

Cada eje conserva su trayectoria independiente.

La finalización de un eje no debe detener prematuramente el movimiento del otro.

Inicialmente se conservarán las velocidades máximas y el comportamiento de las rampas actuales. Cualquier cambio necesario en el perfil matemático deberá evaluarse explícitamente.

No se incorporarán nuevas estrategias de aceleración únicamente por disponer de una arquitectura diferente.

## 15. Selección anticipada de microstepping

No se utilizará microstepping dinámico durante la ejecución de una trayectoria.

La resolución física se seleccionará antes de comenzar el movimiento y permanecerá constante durante toda su ejecución o sesión.

Para seleccionar el microstepping se considera:

```text
Frecuencia de pulsos =
    Velocidad angular máxima
    * Reducción mecánica
    * Microstepping
    / Ángulo de paso del motor
```

Se utilizará la mayor resolución compatible con la frecuencia segura, las restricciones del perfil y un margen conservador.

### Política de selección

| Movimiento | Velocidad de referencia |
|---|---|
| Tracking | Tasa máxima combinada de tracking y PulseGuide |
| PulseGuide | Mantiene la resolución del tracking |
| Slew | Pico de velocidad de la trayectoria |
| HOME | Pico de velocidad y destino representable |
| MoveAxis independiente | Máximo permitido por el perfil |
| Joystick durante tracking | Mantiene la resolución activa y limita velocidad |
| Cometas | Envolvente prevista con margen |
| Satélites | Envolvente prevista con margen |

Si una consigna supera la velocidad permitida por la resolución activa, se limitará la velocidad en lugar de cambiar el microstepping durante el movimiento.

La velocidad efectivamente aplicada deberá poder determinarse correctamente.

Los cambios de resolución solamente podrán realizarse durante transiciones seguras entre movimientos, respetando la fase eléctrica del TMC2209.

Esta decisión elimina:

- Histéresis entre resoluciones.
- Cambios de microstepping durante rampas.
- Reconfiguraciones UART durante trayectorias activas.
- Modificaciones del quantum durante la generación.
- Complejidad asociada a transiciones eléctricas frecuentes.

## 16. Posición canónica y quantum

La representación matemática de posición será independiente del microstepping físico.

Cada pulso representa un quantum determinado por la relación entre la resolución canónica y la resolución física configurada.

Cambiar la resolución física no debe cambiar el significado de la posición canónica.

El generador solamente necesita conocer el quantum activo.

No necesita conocer los motivos por los cuales el planificador seleccionó determinado microstepping.

## 17. Precisión del destino

Un movimiento finito puede tener un destino que no sea exactamente representable mediante el microstepping seleccionado.

Para GoTo y movimientos relativos se aceptará el destino representable más cercano, siempre que respete los límites.

Se conservará la posición realmente contabilizada.

No se realizará un cambio de microstepping ni un ajuste fino adicional al finalizar un slew normal.

Con los futuros motores de 0,9°, los errores máximos teóricos de redondeo son:

| Microstepping | NRM-HA | BFT |
|---|---:|---:|
| 64 | ±0,084″ | ±0,051″ |
| 32 | ±0,169″ | ±0,101″ |
| 16 | ±0,338″ | ±0,203″ |
| 8 | ±0,675″ | ±0,405″ |
| 4 | ±1,350″ | ±0,810″ |

Estos errores corresponden exclusivamente a cuantización matemática y no representan la precisión mecánica total.

Se consideran suficientemente pequeños para movimientos GoTo normales.

HOME constituye una excepción: se debe preservar el cero mecánico original y seleccionar una ejecución compatible con su posición representable.

Nunca se redefinirá HOME para ocultar errores de posición.

## 18. STOP y desaceleración

STOP representa la cancelación inmediata de la trayectoria activa.

Conceptualmente:

```c
enabled = false;
desired_position = executed_position;

clear_main_curve();
clear_guide_curve();
```

No es suficiente poner la velocidad en cero si existe desplazamiento pendiente.

STOP debe cancelar también ese desplazamiento para impedir que el generador intente recuperarlo posteriormente.

Se deberá finalizar correctamente cualquier pulso eléctrico que ya haya comenzado y confirmar el reposo antes de publicar el estado correspondiente.

No se necesitan drenajes de batches porque no existen transmisiones futuras comprometidas.

Se conservarán las protecciones de admisión, generaciones de STOP y prevención de reactivación de comandos obsoletos desarrolladas anteriormente.

Una parada suave puede representarse mediante una nueva curva de desaceleración.

La parada suave y STOP inmediato son conceptos diferentes.

No se incorporará una operación adicional de parada suave hasta que exista un requisito concreto.

## 19. Seguridad y concurrencia

La simplificación del mecanismo de generación no implica eliminar las protecciones funcionales existentes.

Se deberán conservar:

- Límites mecánicos y operativos.
- Admisión coherente de comandos.
- Generaciones de STOP.
- Prevención de ejecución de comandos obsoletos.
- Estados ERROR y PARKED.
- Detección de fallos.
- Posición incierta cuando corresponda.
- Publicación coherente del estado.
- Independencia entre ambos ejes.
- Protección de la referencia HOME.

La publicación de curvas entre el planificador y el generador deberá ser coherente.

El ESP32-S3 es un procesador de 32 bits; no se asumirá que las estructuras o variables de 64 bits pueden compartirse sin sincronización.

La ISR no debe realizar operaciones bloqueantes.

La lectura de STATE no deberá interferir innecesariamente con la generación física de movimiento.

Se utilizará el mecanismo de sincronización más sencillo que permita demostrar estas garantías.

No se crearán frameworks, capas genéricas ni mecanismos adicionales de concurrencia sin una necesidad concreta.

## 20. Motores previstos

Para NRM-HA y BFT se utilizarán como referencia los motores:

- Fabricante: StepperOnline.
- Modelo: 17HM19-1684S.
- Formato: NEMA 17.
- Ángulo de paso: 0,9°.
- Pasos completos por revolución: 400.
- Corriente nominal: 1,68 A por fase.
- Driver previsto: TMC2209.

Referencia:

https://www.stepperonline.es/nema-17-bipolar-0-9deg-44ncm-62-3oz-in-1-68a-2-8v-42x42x47mm-4-hilos-17hm19-1684s

Las características eléctricas definitivas deberán verificarse contra la ficha técnica del fabricante.

La frecuencia segura no se determinará exclusivamente a partir del torque nominal.

Deberá considerarse el conjunto completo formado por motor, driver, alimentación, transmisión, carga y comportamiento durante aceleraciones.

Se utilizarán límites conservadores.

No se aumentarán las velocidades mecánicas máximas actuales como parte de REF02.

El firmware deberá continuar obteniendo los parámetros de cada montura desde su perfil correspondiente, incluyendo Monturita.

## 21. Impacto esperado sobre producción

El impacto debería concentrarse principalmente en el subsistema de motores.

Módulos candidatos a modificación:

- Tarea de movimiento.
- Inicialización de motores.
- Configuración de hardware.
- Gestión de microstepping.
- Estado interno de motores.
- STOP y tratamiento de errores.
- Publicación de posición.
- Sincronización de consignas.
- Configuración de compilación.

Módulos candidatos a eliminación:

- Generación RMT.
- Buffers de pulsos.
- Ping-pong de transmisiones.
- Drenaje de batches.
- Contabilización de transmisiones comprometidas.
- Callbacks de finalización RMT.

Podrían incorporarse dos componentes pequeños:

```text
motors_curve.c
motors_step_generator.c
```

Los nombres y la distribución definitiva dependerán de la estructura resultante de REF01.

Se intentará conservar sin cambios funcionales:

- Protocolo CDC.
- Geometría astronómica.
- Casos de uso de mount.
- Perfiles de montura.
- Comunicación UART con TMC2209.
- Política de límites.
- Integración con mount_panel.
- Integración Alpaca.
- Integración con NINA y PHD2.

No se mantendrán simultáneamente RMT y el generador experimental dentro de la misma implementación.

La comparación entre ambas arquitecturas se realizará mediante ramas independientes del repositorio.

## 22. Impacto sobre las pruebas

### 22.1. Tests CDC

La suite CDC existente deberá reutilizarse conservando sus expectativas funcionales.

No se modificarán tests para ocultar regresiones introducidas por REF02.

Se deberán conservar las pruebas correspondientes a:

- Tracking.
- PulseGuide.
- MoveAxis.
- GoTo.
- HOME.
- Meridian flip.
- STOP.
- PARK.
- Límites.
- Sesiones mixtas.
- Protocolo.
- CAPABILITIES.
- Diagnósticos de posición.

Los tests deberán continuar utilizando los parámetros y capacidades del perfil, sin introducir configuraciones mecánicas duplicadas.

### 22.2. Tests host

Las pruebas independientes del mecanismo RMT deberán conservarse.

Las pruebas que verifican específicamente buffers, drenajes y transmisiones RMT podrán eliminarse o reemplazarse.

Las garantías de seguridad verificadas por esas pruebas deberán mantenerse mediante pruebas equivalentes aplicables al nuevo generador.

El harness host deberá adaptarse al nuevo mecanismo sin construir un emulador innecesariamente complejo.

### 22.3. Tests matemáticos

Se incorporarán pruebas deterministas de:

- Evaluación de curvas.
- Precisión de punto fijo.
- Desbordamientos.
- Tracking durante sesiones prolongadas.
- Desplazamiento de PulseGuide.
- Finalización temporal de correcciones.
- Reemplazo de correcciones.
- Continuidad de MoveAxis.
- Destinos representables.
- Avance de múltiples ticks.
- Recuperación de desplazamiento pendiente.
- Cancelación mediante STOP.
- Respeto de límites.

Se utilizarán referencias matemáticas independientes de la implementación de producción.

## 23. Validación experimental

Antes de integrar completamente REF02 deberá evaluarse el núcleo matemático y el generador físico sobre ESP32-S3.

Las mediciones deberán incluir:

- Tiempo de ejecución del generador.
- Frecuencia máxima sostenible.
- Utilización de CPU.
- Jitter de pulsos.
- Intervalos mínimos entre pulsos.
- Tiempos eléctricos STEP/DIR.
- Comportamiento simultáneo de ambos ejes.
- Comportamiento bajo consultas STATE concurrentes.
- Precisión temporal de PulseGuide.
- Precisión acumulada del tracking.
- Recuperación de demoras.
- Suavidad de movimientos rápidos.
- Repetibilidad física de HOME.
- Ausencia de pérdidas mecánicas de pasos observables.

Se utilizará inicialmente Monturita para las pruebas físicas.

Posteriormente se evaluarán NRM-HA y BFT, una vez comprobadas las condiciones de seguridad.

Se utilizarán analizadores lógicos cuando sea necesario para verificar la generación eléctrica real.

La validación astronómica deberá incluir comparaciones de tracking y guiado mediante PHD2.

Ninguna prueba física podrá redefinir HOME para compensar diferencias.

## 24. Prioridades de aceptación

REF02 se evaluará según el siguiente orden de prioridades:

### 1. Seguridad mecánica

No introducir regresiones en límites, STOP, HOME, fallos ni conservación de la posición.

### 2. Precisión astronómica

El tracking sideral y PulseGuide deberán ser iguales o mejores que la implementación de referencia.

Estas son las funcionalidades de mayor importancia para astrofotografía de larga exposición.

### 3. Suavidad y estabilidad

Los movimientos deberán mantenerse suficientemente suaves y confiables, sin pérdidas de pasos ni vibraciones excesivas.

### 4. Compatibilidad funcional

La arquitectura deberá conservar el comportamiento esperado por los clientes existentes.

### 5. Simplicidad

Deberá existir una reducción real de código, estados internos, estructuras, mecanismos de sincronización y casos especiales.

### 6. Rendimiento

Deberá existir capacidad suficiente para las velocidades actuales y las futuras necesidades razonables de seguimiento.

No es obligatorio superar el rendimiento máximo de RMT si REF02 cumple los requisitos y proporciona una simplificación significativa.

## 25. Evolución futura

La representación mediante curvas matemáticas podría facilitar posteriormente:

- Tracking no sideral.
- Seguimiento de cometas.
- Seguimiento de satélites.
- Seguimiento de ISS.
- Compensación de errores de alineación polar.
- Trayectorias calculadas externamente.
- Integración de modelos astronómicos más avanzados.

Estas funcionalidades no forman parte de REF02.

La arquitectura debe evitar dificultarlas, pero no se implementarán mecanismos especulativos exclusivamente para soportarlas.

## 26. Alternativas descartadas inicialmente

Quedan descartadas para el experimento inicial:

- Arquitectura híbrida RMT y timer.
- RMT para slew y GPIO directo para tracking.
- Batches periódicos de posiciones.
- Batches periódicos de pulsos.
- Cambios dinámicos de microstepping durante una trayectoria.
- Histéresis entre resoluciones.
- Algoritmos especiales de recuperación sin evidencia de necesidad.
- Ajustes finos adicionales al terminar GoTo.
- Colas de correcciones PulseGuide.
- Planificadores que necesiten ejecutarse periódicamente para mantener curvas conocidas.
- Frameworks genéricos de generación de movimiento.

Estas alternativas solamente deberán reconsiderarse si una limitación real demuestra su necesidad.

## 27. Secuencia experimental propuesta

### REF02.1 — Análisis matemático

Determinar escalas enteras, precisión, desbordamientos, representación de curvas y requisitos temporales.

### REF02.2 — Generador experimental

Implementar un generador mínimo sobre ESP32-S3, sin integrar todavía todos los comandos del firmware.

Medir rendimiento, estabilidad y comportamiento eléctrico.

### REF02.3 — Integración

Sustituir el mecanismo RMT dentro de una rama experimental independiente, conservando los contratos funcionales existentes.

### REF02.4 — Validación

Ejecutar pruebas matemáticas, host, CDC y físicas.

Comparar con la referencia resultante de REF01.

### REF02.5 — Decisión

Determinar si REF02 proporciona una mejora real de arquitectura sin comprometer la seguridad, precisión o estabilidad.

Si no cumple estos criterios, conservar REF01.

## 28. Filosofía de implementación

REF02 deberá seguir los principios KISS, YAGNI y DRY.

Se priorizarán soluciones matemáticas sencillas frente a algoritmos procedurales que introduzcan estados y casos especiales innecesarios.

Cada complejidad adicional deberá resolver un problema concreto.

Cuando aparezca una dificultad de diseño, deberá explicarse el problema y discutirse antes de incorporar una solución compleja.

Las configuraciones numéricas deberán tener una única fuente de verdad. Los comentarios y documentos internos no deberán duplicar valores de configuración susceptibles de quedar obsoletos.

No se cambiarán funcionalidades ajenas al experimento.

## 29. Conclusión

REF02 propone cambiar la fuente de verdad del movimiento.

En lugar de administrar secuencias de pulsos previamente calculadas, el firmware mantiene una representación matemática de dónde debe encontrarse cada eje en función del tiempo.

El generador físico intenta alcanzar esa posición mediante pulsos individuales, dentro de límites eléctricos y mecánicos conservadores.

Las correcciones de guiado, la recuperación de demoras, la precisión fraccional y las diferentes resoluciones de microstepping pasan a formar parte de un mismo modelo matemático.

La hipótesis principal es que esta arquitectura permitirá obtener un firmware considerablemente más sencillo, con menos estados, menos condiciones de carrera y menos mecanismos de sincronización, manteniendo o mejorando la calidad del tracking.

Esta hipótesis deberá demostrarse experimentalmente.

REF02 permanecerá pendiente hasta finalizar REF01.