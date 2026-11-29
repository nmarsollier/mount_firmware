# Plan global de evolución — mount_firmware / mount_panel

Versión 1.1 · 29 de noviembre de 2026 · Plan de trabajo actualizado.

## 1. Propósito y documentos de referencia

Consolidar una base de firmware segura para NRM-HA, BFT y Monturita y evolucionar hacia seguimiento astronómico avanzado. Este documento establece el orden de trabajo, dependencias, criterios de salida y decisiones pendientes; no sustituye los contratos técnicos de la unificación.

- [PRD de unificación](PRD_Firmware_Unificado_NRM_HA_BFT.md): requisitos y alcance histórico de la consolidación.
- [Arquitectura de unificación](Arquitectura_Firmware_Unificado_NRM_HA_BFT.md): invariantes, seguridad, geometría y pruebas.
- `PRD_NRM_HA_Tracking_Avanzado.md`: antecedente de seguimiento avanzado (referenciado por el PRD original; no aportado en esta revisión).
- `ma01.txt`, `ma02.txt`, `ma03.txt`, `ma04_position_drift.txt`: informes de trabajo según las revisiones previas.
- `motion_executor_refactor.md`: propuesta técnica experimental, acordada en la conversación; verificar su presencia y versión en el repositorio antes de iniciar REF01.

Los dos documentos de unificación fueron redactados el 25 de noviembre para dos perfiles y no deben leerse como un inventario actualizado del código. La inclusión posterior de Monturita y MoveAxis continuo no invalida sus invariantes. Las etapas de esta hoja de ruta son posteriores al alcance original, salvo los trabajos de consolidación y regresión.

## 2. Estado al 29 de noviembre

Estado basado en informes y resultados comunicados durante las revisiones, no en una auditoría nueva del árbol completo.

| Área | Estado |
|---|---|
| Unificación NRM-HA/BFT, BSP, perfiles, geometrías | Implementada según revisiones anteriores; conservar contratos originales |
| Monturita, perfil de banco | Incorporado |
| E01–E12: concurrencia, STOP, admisión, contabilización, snapshots | Revisados; mantener regresiones |
| MA01 / MA02: auditoría y diseño MoveAxis | Cerrados |
| MA03: MoveAxis continuo | Implementado y revisado; aceptación física pendiente |
| MA04: pruebas CDC y diagnóstico de posición | En curso |
| BASE01 | Validación de escritorio completa (host + 3 builds + recolección CDC); estable pendiente de validación física |
| REF01 | Acordado como experimento reversible; no iniciado |
| MA05 y siguientes | Pendientes |

Último resultado CDC comunicado por el usuario en Monturita: 199 aprobados, 13 omitidos, 1492,21 s. A pesar de ello, se observó un desplazamiento físico aproximado de 10° RA y 8° DEC al final, mientras el firmware informaba HOME. No es una medición instrumental ni identifica la causa. Los resultados de host/CDC no equivalen a una validación física. Los datos de avances anteriores no acreditan por sí solos cada requisito original de NVS, horizonte, UART o compilación: mantener trazabilidad y registrar lo que falte comprobar.

**Bloqueo actual:** resolver la pérdida de referencia física y terminar las protecciones de las pruebas antes de declarar una nueva línea base estable.

BASE01 dispone de informe `base01.txt` (validación de escritorio y caracterización de los tres ejecutores). La línea base no se declara estable hasta cerrar MA04 con validación física del usuario.

## 3. Secuencia de entregas

| ID | Entrega | Dependencia y criterio de salida |
|---|---|---|
| MA04 | Diagnóstico, seguridad CDC, validación física | Resolver deriva; pruebas host/CDC y retorno físico correcto en las tres monturas |
| BASE01 | Línea base reproducible | MA04 cerrado; identificar commit/tag, builds, perfiles y mediciones |
| REF01 | Experimento de ejecutor común | BASE01; decisión explícita de adoptar o descartar |
| MA05 | Aceleración/desaceleración de MoveAxis | Decisión REF01; rampas, inversión, precisión y latencia verificadas |
| MA06 | Telemetría y contrato de velocidades | MA05; unidades, signo, estado y capacidades documentados; evaluar lease/watchdog |
| MA07 | Integración mount_panel / Alpaca | MA06; MoveAxis continuo, tasas por eje y cancelación, N.I.N.A. y PHD2 sin regresiones |
| MA08 | Seguimiento externo de velocidades | MA07; consignas temporizadas, pérdida de enlace y vencimiento seguros |
| AST01 | Sync y referencia astronómica | Contratos de geometría; Sync sin redefinir HOME ni límites |
| AST02 | Modelo de alineación multipunto | AST01; calibración por estrellas, residuos y validación independiente |
| AST03 | Compensación polar por software | AST02 y control de ambos ejes; medir deriva y límites; no confundir con alineación física |
| AST04 | Seguimiento de cometas | Efemérides, tasas variables, verificación de campo y precisión |
| AST05 | Satélites e ISS | MA08 y validación de trayectoria, velocidades, aceleraciones y límites; ensayar primero objetos manejables |

Los identificadores BASE01 y AST01–AST05 se introducen aquí para facilitar seguimiento; no presuponen archivos o tareas ya existentes. El orden de las etapas astronómicas podrá ajustarse por dependencias reales. No es necesario terminar un modelo multipunto para experimentar con seguimiento externo si se dispone de una referencia suficientemente precisa.

## 4. MA04 — Cierre antes del experimento

1. Terminar la seguridad de los tests CDC: no redefinir HOME, no ampliar límites del usuario silenciosamente, no ocultar errores de STOP/unpark/comunicación, comprobar seguridad antes de fixtures con movimiento. Abortar la suite con código no nulo ante posición incierta, fallo de parada o imposibilidad de confirmar HOME/reposo.
2. Establecer una referencia física conocida por decisión explícita del operador. Las pruebas no deben recalibrarla. Comparar marcas físicas con los contadores antes y después de cada escenario.
3. Ejecutar diagnósticos individuales en Monturita: slew relativo RA, DEC, distintas velocidades, MoveAxis continuo, cambios de microstepping y ambos ejes. Registrar resultados incluso cuando pasan. Verificar desplazamientos intermedios, desplazamiento neto y retorno físico. Detener la investigación al detectar deriva y aislar el escenario.
4. Distinguir error de codificación/emisión RMT, contabilidad, transición de MRES/chopper y pérdida mecánica. Son hipótesis, no causas confirmadas. Si hace falta, medir STEP/DIR físicamente y comparar pulsos solicitados, codificados, emitidos y contabilizados.
5. Corregir la causa demostrada con cambios mínimos y pruebas de regresión. Repetir diagnóstico y suite completa en Monturita. Validar después NRM-HA y BFT en condiciones controladas, primero sin carga peligrosa. No mover hardware sin autorización.
6. Registrar resultados, incertidumbres y configuración. Solo cerrar MA04 si la referencia física se conserva dentro de tolerancias justificadas y no se ocultan fallos de seguridad.

## 5. BASE01 — Referencia para comparación

Identificar versión de firmware, commit, perfil, ESP-IDF, configuración de drivers, entorno de prueba y resultados. Registrar métricas de temporización STEP/DIR, frecuencia máxima simultánea, regularidad del tracking, PulseGuide, STOP, cambios de resolución y retorno físico a HOME. Definir tolerancias con datos reales y requisitos de seguridad antes de comparar el experimento. No inventar umbrales para aprobarlo.

Conservar una ruta de rollback al firmware y configuración originales. El usuario decide cuándo crear commit/tag o flashear.

## 6. REF01 — Unificación experimental de motion executors

### Objetivo y alcance

Probar una arquitectura más simple que la suma de `slewing_loop_rmt()`, `tracking_loop_rmt()` y `move_axis_loop_rmt()`. No es obligatorio adoptarla. Iniciar solo después de MA04 y BASE01, antes de MA05, en una rama independiente. No agregar funcionalidades públicas, modificar curvas GoTo ni migrar astronomía a Go en este experimento.

Separar planificación de movimiento y ejecución física. Mantener una tarea FreeRTOS, un loop persistente, una implementación de ejecución por eje y dos instancias independientes de estado RA/DEC. Los canales RMT siguen siendo independientes en hardware. El servicio de un eje no debe bloquear el otro.

### Diseño a evaluar

- Planificadores específicos para movimientos finitos, tracking, guiado y consignas externas. El ejecutor no conoce coordenadas celestes ni nombres de monturas.
- Estado por eje: velocidad solicitada/aplicada, referencia temporal, fase fraccional, posición canónica, destino opcional, dirección, resolución activa, transmisiones comprometidas y confirmaciones. No duplicar estado sin necesidad.
- Emisión adaptativa: pulsos individuales a baja frecuencia y batches a alta frecuencia, doble buffer cuando resulte necesario. Conservar optimizaciones actuales, sin imponer una frecuencia física o microstepping único.
- Cambios DIR/MRES solo en condiciones seguras; registrar el factor canónico por transmisión y preservar fase, posición y restos. No asumir que la interpolación garantiza el movimiento físico.
- Movimientos finitos: limitar emisiones por destino y posición proyectada; preservar inicialmente curvas, estimación y política de coordinación actuales. La trayectoria normalizada común es una posible mejora posterior, no requisito de REF01.
- MoveAxis: conservar publicación atómica, actualizaciones sin reinicio innecesario, independencia de ejes, inversión, cero localizado, restauración de tracking y semántica vigente.
- Seguridad: conservar STOP por generaciones, admisión transaccional, drenaje normal, aborto urgente, contabilidad exactamente una vez, reposo confirmado, snapshots y fault enclavado. Mantener límites mecánicos, operacionales y restricciones de horizonte BFT sobre la envolvente conjunta de ambos ejes.
- PARK conserva su semántica actual de detener y quedar PARKED; no convertirlo en GoTo. HOME conserva el cero mecánico original.

### Punto central: continuidad de PulseGuide

La velocidad de cada eje durante guiado debe representar la suma de su velocidad base de tracking y la corrección temporal aplicable:

`v_eje(t) = v_tracking_eje(t) + v_guide_eje(t)`

Al terminar la corrección, su componente vuelve a cero sin reiniciar innecesariamente fase, reloj o contabilidad. Preservar el desplazamiento integrado de tracking y de guía, con la cuantización física correspondiente. Usar tiempo monotónico para duraciones y plazos. No introducir rampas que modifiquen la integral de la corrección; considerar los pulsos ya comprometidos y la latencia de aplicación.

La auditoría MA01 indica que el tracking actual ya usa offsets de guiado. **No está demostrado que cada PulseGuide detenga el tracking o pierda pasos.** Medir el comportamiento original y comparar el nuevo, incluyendo correcciones RA en ambos sentidos, DEC, simultáneas, cortas, repetidas, inversiones y transiciones. Una pausa sin pérdida de desplazamiento puede producir jitter; no confundir ambos fenómenos.

### Estrategia de trabajo

REF01.1: auditar responsabilidades duplicadas, contratos y perfiles temporales; diseñar la frontera mínima. Evaluar MoveAxis como punto de partida, no como obligación.

REF01.2: generalizar el controlador de eje y migrar incrementalmente modos; mantener pruebas de regresión en cada paso. Orden candidato: MoveAxis, tracking, guía, movimientos finitos. Ajustar si la evidencia técnica lo requiere.

REF01.3: eliminar código anterior sin consumidores; no dejar permanentemente dos implementaciones equivalentes ni envolver tres loops en un gran switch. Comparar tamaño y complejidad del código, propiedad de estado y transiciones.

REF01.4: probar host, build de los tres perfiles, CDC y banco físico. Comparar con BASE01 bajo condiciones equivalentes. No expandir el emulador por conveniencia ni usar pruebas que alteren HOME.

### Criterios para adoptar

- Menor complejidad total y duplicación real, no solo menos funciones o líneas.
- Contratos públicos, geometría, límites, STOP y seguridad sin regresiones.
- Posicionamiento físico, regularidad temporal y capacidad simultánea de emisión iguales o mejores dentro de tolerancias justificadas.
- Tracking y PulseGuide sin pérdida sistemática de desplazamiento ni discontinuidades evitables.
- Suites host/CDC aprobadas y validación física escalonada de Monturita, NRM-HA y BFT.
- Sin cambios funcionales no autorizados, sin deterioro de latencia de comandos/parada y sin nuevo estado compartido innecesario.

**Decisión:** si cumple, adoptar como nueva base para MA05. Si no, descartar la rama y continuar MA05 sobre BASE01. No convertir REF01 en un bloqueo indefinido ni exigir su éxito para seguimiento avanzado.

## 7. MA05–MA08 — Control continuo e integración

MA05: incorporar aceleración/desaceleración en movimientos que la requieran; separar consigna y velocidad aplicada, inversión pasando por cero cuando corresponda, límites proyectados y parada segura. No alterar la integral de PulseGuide. Si REF01 se descartó, aplicar al ejecutor correspondiente sin duplicar trabajo innecesario.

MA06: publicar velocidades firmadas, semántica de solicitado/aplicado y estado coherente; capacidades derivadas del perfil. Diseñar caducidad de consignas externas y comportamiento ante pérdida de comunicación. Preservar compatibilidad de protocolo y tamaños de mensajes; comprobar clientes antes de ampliar.

MA07: integrar con mount_panel y Alpaca; verificar MoveAxis, tasas admitidas, cero por eje, STOP, tracking, guide y restauración; validar con N.I.N.A. y PHD2. No afirmar compatibilidad solo por un ACK.

MA08: ejecutar velocidades externas de ambos ejes con actualización frecuente, reloj monotónico para plazos locales y política segura de timeout. Medir latencia, jitter y capacidad bajo carga. El firmware mantiene autoridad sobre límites y ejecución; no confiar seguridad mecánica a Go.

## 8. Evolución astronómica

Migrar cálculos astronómicos hacia mount_panel de forma gradual cuando sea útil, manteniendo una única fuente de verdad por cálculo y evitando cambios simultáneos de geometría, concurrencia y hardware. No es requisito de REF01.

Sync ajusta la relación cielo/ejes, no el origen físico ni la escala. El modelo multipunto se calibra con observaciones y se valida con puntos independientes. La compensación polar modifica tasas según el modelo: no equivale a corregir físicamente el eje polar ni garantiza eliminar rotación de campo. Cometas y satélites requieren efemérides, tiempo fiable y evaluación de trayectorias; ISS exige además verificar aceleración, velocidades y límites reales por perfil. No prometer seguimiento sin flip o cobertura de todos los pases si la mecánica no lo permite.

## 9. Reglas permanentes y seguimiento

KISS, YAGNI, DRY. No crear frameworks ni capas especulativas. Comentarios explican motivos, contratos e invariantes; no duplican valores numéricos de configuración, referencian el campo real. Mantener las reglas en CLAUDE.md.

Pruebas comunes basadas en CAPABILITIES y límites efectivos de STATE; expectativas independientes de perfiles concentradas en tests de capacidades y geometría según corresponda. No redefinir HOME, no ampliar límites automáticamente y no recuperar incertidumbre mediante tests. Distinguir aceptación del comando, pulsos emitidos, contabilidad y movimiento físico.

Cada entrega debe registrar alcance, archivos, pruebas realmente ejecutadas, resultados, limitaciones, riesgos y siguiente paso. Mantener informes de trabajo en el repositorio. No flashear, mover hardware, borrar NVS ni realizar commits por cuenta del agente. No avanzar de MA04 a REF01 sin cierre explícito del usuario.

## 10. Acción inmediata

Terminar MA04. REF01 queda incorporado al plan, pero no debe iniciarse ni mezclarse con la corrección de deriva física. El próximo hito es una versión estable reproducible con referencia física preservada.
