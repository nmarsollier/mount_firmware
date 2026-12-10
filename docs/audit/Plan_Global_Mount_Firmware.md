> **Historical roadmap snapshot (superseded).** This is the complete original
> `Plan_Global_Mount_Firmware.md` (v1.2, 2026-11-29), preserved verbatim as
> historical evidence. It is **not** the current roadmap — the canonical global
> roadmap is [`../ROADMAP.md`](../ROADMAP.md). Status statements below reflect
> their date and are not current. The PERF01 contract (§14) has been extracted to
> [`../specifications/PERF01.md`](../specifications/PERF01.md).

# Plan global de evolución — mount_firmware / mount_panel

Versión 1.2 · 29 de noviembre de 2026 · Plan de trabajo actualizado.

## 1. Propósito y documentos de referencia

Consolidar una base de firmware segura para NRM-HA, BFT y Monturita y evolucionar hacia seguimiento astronómico
avanzado. Este documento establece el orden de trabajo, dependencias, criterios de salida y decisiones pendientes; no
sustituye los contratos técnicos de la unificación.

- [PRD de unificación](PRD_Firmware_Unificado_NRM_HA_BFT.md): requisitos y alcance histórico de la consolidación.
- [Arquitectura de unificación](Arquitectura_Firmware_Unificado_NRM_HA_BFT.md): invariantes, seguridad, geometría y
  pruebas.
- `PRD_NRM_HA_Tracking_Avanzado.md`: antecedente de seguimiento avanzado (referenciado por el PRD original; no aportado
  en esta revisión).
- `ma01.txt`, `ma02.txt`, `ma03.txt`, `ma04_position_drift.txt`: informes de trabajo según las revisiones previas.
- `REF01_motion_executor_refactor.md` (diseño histórico de REF01; consolidado en §6 de este plan).
- `base01.txt`, `ref01_2.txt`, `ref01_3.txt`, `ref01_4.txt` y eventual `ref01_5.txt`: informes de referencia; verificar su presencia y versión en el repositorio.
- `ref02_microstepping_report.md`: referencia activa consolidada de REF02; sustituye los tres documentos preliminares de diseño, análisis numérico y evaluación de hardware.

Los dos documentos de unificación fueron redactados el 25 de noviembre para dos perfiles y no deben leerse como un
inventario actualizado del código. La inclusión posterior de Monturita y MoveAxis continuo no invalida sus invariantes.
Las etapas de esta hoja de ruta son posteriores al alcance original, salvo los trabajos de consolidación y regresión.


## 2. Estado al 29 de noviembre

Estado basado en los informes y resultados comunicados durante las revisiones y en las observaciones físicas del operador. No constituye una auditoría nueva del árbol completo ni una certificación de hardware.

| Área | Estado |
|---|---|
| Unificación NRM-HA/BFT, BSP, perfiles, geometrías | Implementada; conservar contratos vigentes |
| Monturita | Perfil de banco incorporado |
| E01–E12: concurrencia, STOP, admisión, contabilización, snapshots | Revisados; conservar regresiones |
| MA01 / MA02 | Cerrados |
| MA03 | MoveAxis continuo implementado; aceptación física pendiente |
| MA04 | Seguridad CDC revisada; deriva física sin resolver de forma concluyente |
| BASE01 | Referencia de escritorio anterior a REF01; no certificada físicamente |
| REF01.1–REF01.4 | Diseño y migraciones implementados; un ejecutor físico RMT común |
| REF01.5 | Cierre documental/comparativo pendiente de confirmación |
| REF01 | Suspendido: regresión física de suavidad de rampas, sin adopción definitiva |
| BASE02 | Pendiente de commit/tag por el usuario; checkpoint de REF01, no línea estable |
| REF02 | Implementado (generador matemático GPTimer + microstepping dinámico); validación funcional CDC completada; validación física bajo carga pendiente |
| REF02.1–REF02.3 | Auditoría, generador experimental e integración cerrados |
| MA05 | Normalización de velocidades MoveAxis y unificación de HOME con Slew: aprobado funcionalmente; validación mecánica bajo carga pendiente |
| MA06–MA08 / AST01–AST05 | Pendientes |

### Evidencia y limitaciones

- MA04: Monturita registró 199 tests CDC aprobados, 13 omitidos, 1492,21 s. Al finalizar se observó una desviación física aproximada de 10° RA y 8° DEC pese a indicar HOME. No se confirmó causa raíz ni resolución.
- BASE01: suites host y tres builds reportados correctos; 219 tests CDC recolectados. Referencia histórica, no aceptación física.
- REF01.4: último informe comunicado: NRM-HA 251 OK (1 omitido), BFT 251 OK (2 omitidos), Monturita 233 OK (2 omitidos); tres builds correctos. Conservar la distinción entre cifras reportadas y ejecución independiente.
- REF01: el usuario observó saltos y pérdida de suavidad al comenzar y finalizar slew. La transición de períodos variables por pulso a períodos uniformes por batch es una hipótesis causal, no un diagnóstico confirmado.
- REF02: el propietario informa que las suites CDC completas de NRM-HA, BFT y Monturita pasan correctamente tras aplicar E113 (aislamiento de límites por perfil). Se considera completada la validación funcional CDC del generador y del microstepping dinámico. Quedan pendientes la validación de persistencia entre perfiles y la validación mecánica bajo carga real.

**Decisión vigente:** conservar REF01 como punto de recuperación BASE02, sin invertir ahora en corregir sus rampas. Avanzar con REF02 en una rama separada tras consolidar BASE02. Si REF02 no satisface los criterios, volver a BASE02, corregir la regresión de suavidad y completar su validación. MA04 sigue siendo una condición de aceptación física, no un impedimento para análisis y desarrollo de escritorio de REF02.

## 3. Secuencia de entregas

| ID | Entrega | Dependencia y criterio de salida |
|---|---|---|
| MA04 | Diagnóstico y seguridad CDC | Pendiente de resolución física; obligatorio antes de adoptar una base estable |
| BASE01 | Referencia histórica reproducible | Conservar versión y resultados anteriores a REF01 |
| REF01 | Ejecutor común RMT | Implementado; suspendido por regresión de rampas |
| BASE02 | Checkpoint reproducible de REF01 | Cierre documental, commit/tag del usuario, registrar regresiones pendientes |
| REF02.1 | Auditoría de BASE02 y análisis matemático | BASE02; representación, curvas, reloj, límites y plan concreto justificados |
| REF02.2 | Generador experimental | REF02.1; pruebas matemáticas y mediciones sobre ESP32-S3 |
| REF02.3 | Integración y sustitución de RMT | REF02.2 viable; preservar contratos e invariantes |
| REF02.4 | Validación comparativa | Host, CDC, mediciones eléctricas y físicas; cerrar deriva y verificar suavidad |
| REF02.5 | Decisión de adopción | Adoptar REF02 o regresar a BASE02 y terminar REF01 |
| MA05 | Normalización de velocidades MoveAxis y unificación de HOME con Slew | Aprobado funcionalmente (CDC); validación mecánica bajo carga pendiente |
| MA06 | Telemetría y contrato de velocidades | MA05; signo, solicitado/aplicado, capacidades, evaluar lease/watchdog |
| MA07 | Integración mount_panel / Alpaca | MA06; N.I.N.A. y PHD2 sin regresiones |
| MA08 | Seguimiento externo de velocidades | MA07; consignas temporizadas, pérdida de enlace y vencimiento seguros; decisiones aprobadas documentadas, sin implementar |
| PROTO01 | Simplificación del protocolo interno USB CDC | Protocolo CSV restringido (§12); implementado y validado (CDC 3 perfiles; Alpaca NRM-HA/BFT) |
| PERF01 | Cache de estado compartido (todos los dispositivos) | Tras el cierre de PROTO01, antes de MA06; ver §14 |
| AST01 | Sync y referencia astronómica | Contratos de geometría; sin redefinir HOME ni límites |
| AST02 | Modelo de alineación multipunto | AST01; calibración y validación independiente |
| AST04 | Seguimiento de cometas | Efemérides, tasas variables, precisión |
| AST05 | Satélites e ISS | MA08; trayectoria, aceleraciones, velocidades y límites |

El orden de las etapas astronómicas podrá ajustarse por dependencias reales. No es necesario terminar un modelo multipunto para experimentar con seguimiento externo si se dispone de una referencia suficientemente precisa.

## 4. MA04 — Validación física pendiente

1. Terminar la seguridad de los tests CDC: no redefinir HOME, no ampliar límites del usuario silenciosamente, no ocultar
   errores de STOP/unpark/comunicación, comprobar seguridad antes de fixtures con movimiento. Abortar la suite con
   código no nulo ante posición incierta, fallo de parada o imposibilidad de confirmar HOME/reposo.
2. Establecer una referencia física conocida por decisión explícita del operador. Las pruebas no deben recalibrarla.
   Comparar marcas físicas con los contadores antes y después de cada escenario.
3. Ejecutar diagnósticos individuales en Monturita: slew relativo RA, DEC, distintas velocidades, MoveAxis continuo,
   cambios de microstepping y ambos ejes. Registrar resultados incluso cuando pasan. Verificar desplazamientos
   intermedios, desplazamiento neto y retorno físico. Detener la investigación al detectar deriva y aislar el escenario.
4. Distinguir error de codificación/emisión RMT, contabilidad, transición de MRES/chopper y pérdida mecánica. Son
   hipótesis, no causas confirmadas. Si hace falta, medir STEP/DIR físicamente y comparar pulsos solicitados,
   codificados, emitidos y contabilizados.
5. Corregir la causa demostrada con cambios mínimos y pruebas de regresión. Repetir diagnóstico y suite completa en
   Monturita. Validar después NRM-HA y BFT en condiciones controladas, primero sin carga peligrosa. No mover hardware
   sin autorización.
6. Registrar resultados, incertidumbres y configuración. Solo cerrar MA04 si la referencia física se conserva dentro de
   tolerancias justificadas y no se ocultan fallos de seguridad.

## 5. BASE01 y BASE02 — Referencias para comparación

Identificar versión de firmware, commit, perfil, ESP-IDF, configuración de drivers, entorno de prueba y resultados.
Registrar métricas de temporización STEP/DIR, frecuencia máxima simultánea, regularidad del tracking, PulseGuide, STOP,
cambios de resolución y retorno físico a HOME. Definir tolerancias con datos reales y requisitos de seguridad antes de
comparar el experimento. No inventar umbrales para aprobarlo.

Conservar una ruta de rollback al firmware y configuración originales. El usuario decide cuándo crear commit/tag o
flashear.


BASE02 identifica el estado de REF01 al suspender el trabajo en RMT. Registrar commit/tag, builds, resultados, código y problemas conocidos. No etiquetarlo como estable ni afirmar que MA04 está resuelto. Conservar BASE01 para comparar la suavidad anterior a REF01. La creación del checkpoint corresponde al usuario.

## 6. REF01 — Unificación experimental de ejecutores RMT

### Resultado y estado

REF01 separó planificación y ejecución física y migró incrementalmente MoveAxis, tracking/PulseGuide y slew a `motors_axis_exec.c`, manteniendo RMT y los contratos públicos. El resultado conserva planificadores específicos; no se afirma que exista un único loop persistente para todos los modos.

| Subetapa | Estado |
|---|---|
| REF01.1 | Análisis y diseño realizados |
| REF01.2 | Ejecutor común y MoveAxis implementados |
| REF01.3 | Tracking y PulseGuide migrados |
| REF01.4 | Slew, HOME, movimientos relativos y residuo fino migrados |
| REF01.5 | Cierre documental/comparativo pendiente de confirmación |

La equivalencia de rampas no se alcanzó físicamente según el usuario. Registrar esta regresión y la hipótesis de períodos uniformes por batch, sin declararla causa confirmada. No continuar corrigiéndola mientras REF02 esté en evaluación.

### Contratos que deben sobrevivir

- Admisión transaccional, generaciones STOP, reposo confirmado, fallos enclavados y posición incierta cuando corresponda.
- Contabilización exactamente una vez, posición canónica y límites mecánicos y operativos. No reintroducir restricciones astronómicas de horizonte BFT eliminadas por decisión del usuario.
- Independencia RA/DEC, continuidad de fase e integral temporal de PulseGuide.
- MoveAxis: actualización de consigna, cero por eje, inversión y restauración del tracking según contrato vigente.
- PARK detiene y queda PARKED; HOME conserva el cero mecánico original.
- Cambios seguros de DIR/MRES y snapshots coherentes.

Si REF02 no funciona, recuperar BASE02, investigar y corregir la pérdida de suavidad de rampas, completar REF01.5 y la validación física. BASE01 permanece como referencia y alternativa histórica si fuera necesario. No mezclar ambos generadores en una arquitectura híbrida.

## 7. REF02 — Generador matemático de movimiento

La referencia técnica activa es `ref02_microstepping_report.md`. Este plan define hitos y dependencias, no duplica el diseño.

### Decisiones acordadas

- Reemplazar RMT por un GPTimer común y STEP/DIR directo, sin buffers de pulsos ni arquitectura híbrida.
- Curvas de posición respecto del tiempo; planificador por eventos, trayectorias finitas completas y dos ejes independientes.
- Enteros en punto fijo; diferencias finitas como candidato principal. Elegir escala mediante rango, precisión de velocidad/aceleración y operaciones intermedias; no asumir Q32.32 suficiente para todo.
- Medir tiempo real transcurrido incluso con interrupciones demoradas; no confundir contador de callbacks con reloj.
- Máximo un pulso por eje y oportunidad temporal, con intervalos eléctricos reales seguros; recuperar deuda naturalmente con margen conservador. Cancelar deuda ante STOP o trayectoria inválida.
- Tracking permanente; PulseGuide como corrección temporal que conserva desplazamiento acumulado al vencer; reemplazar una corrección del mismo eje y diagnosticarlo. Rechazar PulseGuide y MoveAxis durante slew.
- MoveAxis cambia pendiente; durante tracking conservar resolución y limitar velocidad. Mantener semántica pública y restauración de tracking.
- Microstepping seleccionado antes de cada trayectoria/sesión, constante durante ella; límites conservadores. GoTo termina en destino representable cercano; HOME debe alcanzar el cero sin redefinirlo.
- STOP inmediato cancela curva y deuda, confirma inhibición y cierre del pulso activo. No agregar parada suave como comando nuevo.
- Conservar inicialmente cola, admisión, generaciones, protocolo y perfiles. No ampliar funcionalidades ni introducir abstracciones especulativas.
- Motores de 0,9° (StepperOnline 17HM19-1684S) en NRM-HA y BFT (paso de motor BFT corregido a 0,9° por confirmación física del propietario); validar con configuración física real y derivar tasas desde el perfil. Pendiente: validación de banco del límite continuo experimental de 2,5°/s (resonancias StealthChop, arranque directo, inversiones, pérdida de sincronismo, vibración sin rotación, repetibilidad y carga) en ambos ejes y los tres perfiles.

### Etapas

**REF02.1 — Auditoría y cierre matemático.** Leer BASE02 y ref02_microstepping_report.md. Inventariar módulos a conservar, modificar o eliminar; analizar rampas de BASE01 y REF01, representación numérica, cuantización, desbordamientos, recuperación de tiempo, límites, transiciones DIR/MRES, destino representable, publicación coherente y semántica de comandos. Definir experimento mínimo y criterios de medición. No modificar producción todavía.

**REF02.2 — Generador experimental.** Núcleo matemático determinista y GPTimer/STEP/DIR mínimo en ESP32-S3. Frecuencia de 40 kHz y margen normal del 50 % son candidatos, no requisitos certificados. Medir costo ISR, jitter, dos ejes, carga concurrente y tiempos eléctricos. No asumir 4 % de CPU ni ausencia de deriva.

**REF02.3 — Integración.** Reemplazar RMT en rama independiente. Preservar seguridad y contratos, eliminar código sin consumidores, adaptar harness de forma mínima. No introducir una segunda implementación permanente ni modificar mount_panel.

**REF02.4 — Validación.** Suites host y builds de tres perfiles, CDC sin relajar expectativas, pruebas matemáticas con oráculo independiente, analizador lógico y pruebas físicas escalonadas. Resolver discrepancias de posición; comparar suavidad con BASE01 y comportamiento con BASE02. Validar tracking y PulseGuide con PHD2. No redefinir HOME. Monturita primero, después NRM-HA/BFT bajo autorización y condiciones seguras.

**REF02.5 — Decisión.** Adoptar únicamente si demuestra seguridad, precisión astronómica, suavidad, compatibilidad, simplicidad y rendimiento suficiente. Si no, volver a BASE02 y corregir REF01. No declarar estable una línea con deriva o regresiones pendientes.

### Criterios de aceptación

Priorizar seguridad, tracking sideral y PulseGuide, suavidad y repetibilidad, compatibilidad y reducción efectiva de complejidad. Conservar velocidades mecánicas máximas actuales como techo, no como obligación de alcanzarlas durante centrado manual. Cuantificar tolerancias con mediciones y requisitos reales. Recuperar posición matemática no deshace perturbaciones en una exposición. Los contadores de pulsos no sustituyen medición física.

## 8. MA05–MA08 — Control continuo e integración

MA05 (aprobada funcionalmente): normalizar MoveAxis — límite funcional global de 2°/s por eje con rechazo explícito
(nunca recortar), sin rampas de aceleración/desaceleración. La implementación de rampas queda descartada. Velocidades
manuales de interfaz (2x..256x sideral) como opciones del panel, no como lista de protocolo. MRES dimensionado
experimentalmente a 3°/s. HOME se unificó con la familia Slew (mismo techo de velocidad y política de chopper),
preservando su exactitud; PARK y GoTo no se alteraron.

MA06: publicar velocidades firmadas, semántica de solicitado/aplicado y estado coherente; capacidades derivadas del
perfil. Diseñar caducidad de consignas externas y comportamiento ante pérdida de comunicación. Preservar compatibilidad
de protocolo y tamaños de mensajes; comprobar clientes antes de ampliar.

MA07: integrar con mount_panel y Alpaca; verificar MoveAxis, tasas admitidas, cero por eje, STOP, tracking, guide y
restauración; validar con N.I.N.A. y PHD2. No afirmar compatibilidad solo por un ACK.

MA08: External Tracking como modalidad explícita de seguimiento continuo que comparte la implementación de movimiento
continuo con MoveAxis (sin otro subsistema). Diferencias: velocidad máxima = máximo slew del perfil, aceleración/
desaceleración del perfil, SpreadCycle, MRES seleccionado antes de la sesión y dimensionado al máximo slew, chopper y
MRES fijos durante toda la sesión, continuidad matemática, desaceleración controlada en finalización/pérdida de
consignas/frenado ante límites, rechazo explícito de consignas incompatibles, sin meridian flip automático y STOP
global preservado. Documentado en MA05, no implementado. La simulación orbital de la ISS continúa como investigación
independiente y no bloquea MA05.

## 9. Evolución astronómica

Migrar cálculos astronómicos hacia mount_panel de forma gradual cuando sea útil, manteniendo una única fuente de verdad
por cálculo y evitando cambios simultáneos de geometría, concurrencia y hardware. No es requisito de REF01 ni REF02.

**Principio acordado para esa migración:** la cobertura de regresión sigue al
componente responsable de la funcionalidad. Los tests de cálculo astronómico se
mueven a Go cuando el cálculo correspondiente migre a mount_panel. La ejecución
mecánica, la seguridad y el movimiento determinista permanecen en firmware. Se
preserva la cobertura de integración Alpaca de extremo a extremo.

Sync ajusta la relación cielo/ejes, no el origen físico ni la escala. El modelo multipunto se calibra con observaciones
y se valida con puntos independientes. La compensación polar modifica tasas según el modelo: no equivale a corregir
físicamente el eje polar ni garantiza eliminar rotación de campo. Cometas y satélites requieren efemérides, tiempo
fiable y evaluación de trayectorias; ISS exige además verificar aceleración, velocidades y límites reales por perfil. No
prometer seguimiento sin flip o cobertura de todos los pases si la mecánica no lo permite.

## 10. Reglas permanentes y seguimiento

KISS, YAGNI, DRY. No crear frameworks ni capas especulativas. Comentarios explican motivos, contratos e invariantes; no
duplican valores numéricos de configuración, referencian el campo real. Mantener las reglas en CLAUDE.md.

Pruebas comunes basadas en CAPABILITIES y límites efectivos de STATE; expectativas independientes de perfiles
concentradas en tests de capacidades y geometría según corresponda. No redefinir HOME, no ampliar límites
automáticamente y no recuperar incertidumbre mediante tests. Distinguir aceptación del comando, pulsos emitidos,
contabilidad y movimiento físico.

Cada entrega debe registrar alcance, archivos, pruebas realmente ejecutadas, resultados, limitaciones, riesgos y
siguiente paso. Mantener informes de trabajo en el repositorio. No flashear, mover hardware, borrar NVS ni realizar
commits por cuenta del agente. No declarar MA04 ni una base estable cerrados sin validación física explícita. El desarrollo experimental de REF02 puede avanzar antes de ese cierre; las pruebas físicas y la adopción definitiva quedan condicionadas a seguridad y resultados.


## 11. Estado actualizado (diciembre de 2026)

REF02 está **implementado y validado en host**: generador matemático GPTimer,
resolución canónica de 256, selección dinámica de MRES por pico efectivo y HOME
exacto. La investigación MSCNT se cerró **sin compensación** (no se observó
desplazamiento mecánico en 10 000 ciclos de B2); la contabilización de posición se
mantiene por pulsos STEP. La **validación física integral** en las tres monturas
(NRM-HA, BFT, Monturita) está **pendiente** y es condición para cerrar REF02.

Las tareas MA06–MA08 y AST01–AST05 siguen **pendientes**. PROTO01 está
**implementado y validado** (CDC en los tres perfiles, dos pasadas completas sin
fallos; Alpaca en NRM-HA y BFT); queda pendiente la integración Alpaca de Monturita.
MA05 quedó aprobada funcionalmente (CDC); su validación mecánica bajo carga está pendiente.

## 12. PROTO01 — Simplificación del protocolo interno USB CDC

**Implementado y validado.** CSV restringido, handshake obligatorio y catálogo de
comandos numéricos migrados coordinadamente en firmware, `mount_panel` y pruebas
CDC. Las decisiones acordadas a continuación siguen siendo el contrato vigente.

Decisiones acordadas:

- Reemplazar el JSON interno por un protocolo **CSV restringido**: mensajes
  posicionales con esquemas por comando, una línea por mensaje, coma como separador
  de campos y punto como separador decimal (independiente de la configuración
  regional).
- Comandos, estados, enumeraciones, booleanos y errores representados
  **numéricamente**, con identificadores explícitos, estables e independientes de los
  enums internos.
- Parsing in-place con funciones estándar de C; preservar campos vacíos durante el
  parsing para validarlos; rechazar comas iniciales/finales, campos vacíos no
  permitidos y argumentos sobrantes.
- Buffers acotados y **cero asignaciones dinámicas propias** en la capa de protocolo;
  generación directa de respuestas; percent-encoding para texto libre cuando sea
  necesario.
- Validación estricta de conversiones, overflow, rangos y valores no finitos.
- Conservar identificadores de solicitudes/respuestas y las garantías actuales de
  seguridad y consistencia.

**Handshake obligatorio:**

- Identificación inequívoca del protocolo y versión de protocolo independiente de las
  versiones de software/firmware; formato estable entre versiones.
- Validación en **cada** conexión y reconexión; bloqueo de operaciones ante
  incompatibilidad e información al operador indicando qué componente actualizar.
- Distinguir incompatibilidad de un fallo de comunicación; no anunciar una conexión
  Alpaca operativa hasta completar la validación.

Mantener JSON en las interfaces externas que lo requieran. Migrar coordinadamente
firmware, `mount_panel` y pruebas CDC, sin implementaciones paralelas innecesarias.
Medir reducción de código, memoria y tiempos de procesamiento.

## 13. Acción inmediata (anterior)

1. Terminar el cierre documental de REF01 y registrar la regresión física de rampas.
2. El usuario crea el commit/tag BASE02 y conserva BASE01.
3. Crear una rama experimental REF02 desde BASE02, sin alterar el checkpoint.
4. Auditar el código real de BASE02 y `ref02_microstepping_report.md` en REF02.1; definir el plan concreto antes de implementar.
5. Mantener MA04 abierto y no iniciar MA05 ni etapas astronómicas hasta decidir y validar la arquitectura.

## 14. PERF01 — Cache de estado compartido (planificado)

Nueva etapa independiente, programada **después del cierre de PROTO01 y antes de
MA06**. Alcance: `mount_panel`, para todos los tipos de dispositivo conectados.

Objetivos:

- Snapshot de estado compartido por dispositivo y por sesión.
- TTL de frescura por defecto de **800 ms**.
- Edad máxima de snapshot aceptable definida por el consumidor.
- Adquisición explícita de estado fresco cuando se requiera.
- Marca de tiempo de adquisición **monótona**.
- Coalescencia de refrescos concurrentes en una única petición CDC.
- Invalidación tras comandos que mutan estado.
- Invalidación tras resultados ambiguos de comandos.
- Invalidación tras pérdida de sesión, desconexión o reinicio del firmware.
- Prevención de que respuestas en vuelo obsoletas repueblen un cache invalidado.
- Preservación de la semántica read-and-reset de AMB `STATE_VIBRATION`.
- Medición del tráfico y latencia CDC antes y después de la implementación.
- Preservación de los contratos externos Alpaca y Web.

El TTL es una **política por defecto, no una restricción universal**. Los futuros
consumidores de External Tracking y del seguimiento de satélites e ISS (AST05)
deben poder solicitar telemetría con la frescura adecuada a sus requisitos de
control. El firmware sigue siendo responsable de la ejecución determinista del
movimiento y de la seguridad física.

**No implementar PERF01 durante PROTO01.6.** Diferir polling adaptativo,
extrapolación de posición, streaming de telemetría y priorización de transporte
hasta que los justifiquen requisitos y mediciones reales.

**Ubicación canónica (consolidación documental 2026-12-08):** el contrato central
de PERF01 se extrajo a [`../specifications/PERF01.md`](../specifications/PERF01.md). El diseño técnico y la
implementación de gateway son canónicos en `mount_panel/docs/audit/PERF01_DESIGN.md` y
`mount_panel/internal/statecache`. PERF01 ya está implementado en el gateway; el
título "planificado" de esta sección es histórico.

