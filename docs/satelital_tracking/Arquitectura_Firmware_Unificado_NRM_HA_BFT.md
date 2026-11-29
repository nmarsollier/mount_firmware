# Arquitectura detallada del firmware unificado NRM-HA y BFT

Versión 1.0 · 25 de noviembre de 2026 · Especificación de implementación para Claude.

Requisitos de producto: [PRD del firmware unificado](PRD_Firmware_Unificado_NRM_HA_BFT.md).

> **Nota de evolución — 29 de noviembre de 2026.** Este documento conserva su alcance y contenido histórico de unificación NRM-HA/BFT. El estado posterior (incluido Monturita), la secuencia MA04 → BASE01 → REF01 experimental → MA05 y la evolución de tracking avanzado se registran en [Plan global de evolución](Plan_Global_Mount_Firmware.md). REF01 no modifica los contratos de seguridad de esta especificación ni autoriza iniciar el experimento antes del cierre de MA04. Las exclusiones de alcance originales siguen aplicando a la entrega histórica, no a toda la evolución futura. Consultar el plan para el estado actualizado; no interpretar las propuestas originales como APIs verificadas del repositorio actual.

## 1. Alcance y reglas de implementación

Usar NRM-HA como repositorio base e incorporar BFT como perfil. El resultado es un único código fuente, una configuración electrónica común y dos binarios seleccionados al compilar. Los tipos e interfaces que siguen son contratos propuestos: no existen todavía y deben adaptarse a las convenciones del repositorio sin cambiar sus invariantes.

No implementar el PRD de tracking avanzado. No cambiar el cero mecánico ni eliminar los 90° de NRM por simplificación algebraica. No introducir un framework genérico para futuras monturas. No flashear ni ejecutar pruebas que muevan hardware sin una instrucción específica del usuario.

El hardware electrónico es idéntico según el usuario. Las discrepancias históricas de los ZIP no justifican dos BSP. La mecánica, el sentido físico de transmisión, la geometría, las políticas de trayectoria y los límites sí pueden variar.

## 2. Base de evidencia y discrepancias

Las referencias de origen son los dos ZIP listados en el PRD. Las rutas de este documento son relativas a la raíz de cada repositorio de origen, salvo que se indiquen como propuestas.

| Área | Código a leer | Decisión |
|---|---|---|
| Configuración | Ambos `main/config/config.h`, `sdkconfig`, `sdkconfig.defaults` | Un BSP común; perfiles mecánicos separados |
| Geometría | Ambos `mount_coordinate_tools.c`; BFT `MOUNT.md` | Preservar algoritmos primero; extraer entradas explícitas |
| GoTo | Ambos `mount_slew_to_coordinates.c`; NRM `mount_destination_side_of_pier.c` | Contrato único, selección por estrategia |
| Movimiento | Ambos `motors_motion_task.c`, `motors_rmt.c`, `motors_command_queue.c` | Reconciliar comportamiento, no copiar archivos ciegamente |
| Paradas | Ambos `motors_stop.c`, `motors_park.c`; auxiliares BFT `motors_motion_stop*`, `motors_motion_idle.c` | Drenaje normal más barrera de finalización |
| Rampas | BFT `motors_ramp.c`; NRM `motors_slew_duration.c` y rampa embebida | Algoritmo común parametrizado |
| Guiado | Ambos `mount_pulse_guide.c`, `motors_pulse_guide.c` | Ejecución compartida, signos geométricos |
| Horizonte | BFT `motors_horizon.c`, `mount_slew_to_coordinates.c` | Mover matemáticas a geometría y conectar validación de ejecución |
| Persistencia | Ambos `motors_limits.c`, `mount_settings_load.c`, `mount_settings_save.c` | Esquema identificado e importación explícita |
| Protocolo | Ambos `main/proto/`; NRM `proto_query.c` | Mismo parser y respuesta, capacidades por estrategia |
| TMC | Ambos `main/tmc/`, especialmente `tmc_uart.c` | Revisar diferencias de lectura y temporización con tramas parciales |
| Periféricos | LED, buzzer, USB CDC, runtime | Inventariar también estos módulos antes de declarar paridad |

Hallazgos que corrigen supuestos previos:

- La validación de horizonte BFT está invocada al aceptar GoTo; no se encontró revalidación en `motors_motion_task.c` del ZIP.
- `MOUNT.md` describe recuperación manual con suelo de altitud congelado y rechazo de HOME debajo del horizonte, pero `mount_home.c` contiene un comentario contrario. Se adopta la política segura detallada en la sección 8; debe marcarse como corrección funcional.
- NRM publica READY/PARKED antes de completar ciertas esperas. La existencia de la espera no demuestra coherencia del estado público.
- El STOP de NRM devuelve error si no obtiene reposo, pero `motors_home()` y el reset de límites no siempre propagan ese fallo.
- En ambos estimadores de rampas aparece `log(v/vmin)/(v-vmin)`: cuando `v == vmin` debe usarse el límite `1/vmin`.
- La alimentación se infiere de respuestas UART TMC; no hay una medición analógica de tensión en ese camino.

## 3. Estructura objetivo y dependencias

Conservar inicialmente los directorios actuales para evitar una reestructuración masiva. La nueva separación mínima es:

```text
main/
  board/
    board_config.h             electrónica común, pines y buses
  profiles/
    mount_profile.h            datos mecánicos y capacidades
    profile_nrm_ha.c
    profile_bft.c
  geometry/
    mount_geometry.h           interfaz pura
    geometry_common.c          normalización y tiempo compartidos
    geometry_german.c          implementación NRM
    geometry_fork.c            implementación BFT
    geometry_fork_horizon.c    restricción geométrica BFT
  motion_policy/
    motion_policy.h            validación por tipo de operación
    motion_policy.c
  motors/                      tarea, colas, RMT, rampas, estado
  mount/                       casos de uso y adaptación de APIs existentes
  tmc/                         driver compartido
  proto/                       contrato serial compartido
  config/config.h              adaptador transitorio de macros existentes
  led/ buzzer/ usb_cdc/ runtime/ utils/
test/
  host/common/
  host/profiles/nrm_ha/
  host/profiles/bft/
  proto/
config/
  sdkconfig.board.defaults
```

Dependencia conceptual:

```text
proto -> mount -> geometry
              -> motion_policy
              -> motors -> RMT / GPIO / TMC -> board

profiles -> datos constantes consumidos por geometry, policy y motors
```

La geometría no lee NVS, GPIO, colas, reloj global ni estado de motores. El ejecutor no conoce nombres de monturas ni fórmulas celestes. La política puede consultar geometría con un contexto inmutable; ese cálculo debe ser acotado y no realizar I/O en el bucle de pulsos.

## 4. Configuración común y perfiles

### 4.1 Placa común

Mover STEP/DIR, UART, LED, buzzer, CPU, memoria y configuración USB a una fuente común. Los ZIP coinciden en RA STEP 10/DIR 9, DEC STEP 15/DIR 7; UART RA 1 TX12/RX13, DEC 2 TX17/RX18; LED5. Buzzer y flash están en conflicto.

Para el trabajo de escritorio, usar como baseline provisional la configuración de placa NRM (8 MB, buzzer GPIO6) y marcar ambos valores como pendientes de verificación de la placa común. No afirmarlos como hardware medido. Si se confirma flash de 16 MB o buzzer en GPIO4, cambiar el único BSP y recompilar ambos perfiles. No aumentar flash declarada por la mera existencia de un valor en BFT.

Preservar inicialmente CPU y configuración RMT de NRM. No elegir prioridades, tamaños de lote o memoria por ser numéricamente mayores. Comparar SDK y dependencias, mantener una sola versión y registrar el entorno reproducible. No modificar VID/PID ni descriptores USB sin revisar su uso por el cliente.

### 4.2 Perfil mecánico

Contrato conceptual:

```c
typedef enum { AXIS_RA = 0, AXIS_DEC = 1 } AxisId;
typedef enum { GEOMETRY_GERMAN, GEOMETRY_FORK } GeometryKind;

typedef struct {
    double full_step_deg;
    double gear_ratio;
    uint16_t canonical_microsteps;
    uint16_t slew_microsteps;
    bool dir_positive_level;
    double hard_min_deg, hard_max_deg;
    double default_min_deg, default_max_deg;
    double max_slew_dps, max_manual_dps;
} AxisProfile;

typedef struct {
    double min_speed_dps;
    double short_distance_deg;
    double gentle_distance_deg;
    double gentle_max_dps;
    double accel_distance_deg, decel_distance_deg;
} SlewProfile;

typedef struct {
    const char *id;
    const char *name;
    uint32_t profile_revision;
    GeometryKind geometry;
    double ra_reference_offset_deg;
    AxisProfile axes[2];
    SlewProfile slew;
} MountProfile;

extern const MountProfile mount_profile;
```

Las capacidades derivadas de la estrategia no se duplican como flags contradictorios en múltiples archivos. Corrientes TMC y política 64/8 pueden permanecer en una configuración de accionamiento común mientras sus valores sean iguales; no es necesario inventar diferencias.

Perfil inicial BFT: reducción 500, DIR positivo LOW, RA −100/+100, DEC −135/+50, GoTo 4, manual 1, rampa 10°/10°, offset 0. Perfil NRM: reducción 300, DIR positivo HIGH, envolvente admitida por software ±180, defaults RA ±100/DEC ±150, GoTo 6, manual 1, rampa 5°/5°, offset 90. Ambos usan paso de motor 1.8°, unidades canónicas 64 y slew grueso 8 en el código actual.

`dir_positive_level` expresa el signo del giro mecánico, no una placa diferente. Conservar los valores existentes hasta verificar el giro real. La corrección de un signo no se debe compensar cambiando también fórmulas geométricas sin una prueba independiente.

Validaciones al inicio y en tests: razón positiva y finita; microsteps válidos; cociente canónico/grueso entero; límites finitos y ordenados; defaults dentro de envolvente; velocidades positivas; rampas no negativas. Si un requisito actual del driver obliga a igual resolución en ambos ejes, validarlo explícitamente; no declarar soporte de resoluciones independientes que el driver no ejecuta.

### 4.3 Compilación

Proponer una variable CMake obligatoria `MOUNT_PROFILE=nrm_ha|bft`. Validarla antes de registrar fuentes y seleccionar un solo proveedor de `mount_profile` y un solo proveedor de geometría. El código de negocio no recibe `#ifdef BFT`.

Comandos objetivo, a implementar y verificar con el ESP-IDF instalado:

```sh
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha -D SDKCONFIG=build/nrm_ha/sdkconfig build
idf.py -B build/bft -D MOUNT_PROFILE=bft -D SDKCONFIG=build/bft/sdkconfig build
```

Configurar ambos con los mismos defaults de placa. Un wrapper puede crear los directorios y rechazar un build ya asociado a otro perfil. Los comandos son el contrato deseado, no una afirmación de que funcionen en los ZIP originales.

La entrega incluye binario, perfil, revisión, commit, versión IDF y hash de configuración. No debe exigir escoger una configuración electrónica distinta para BFT.

## 5. Coordenadas y unidades

### 5.1 Tres espacios distintos

- Ecuatorial: RA en horas y DEC en grados.
- Mecánico: ángulos RA/DEC en grados desde HOME; DEC es lineal y no se normaliza como un círculo.
- Ejecución: contadores `int64_t` en microsteps canónicos finos por eje.

Conversión por eje:

```text
deg_por_paso_canonico = full_step_deg / (gear_ratio * canonical_microsteps)
pasos_canonicos_por_pulso = canonical_microsteps / active_microsteps
```

No almacenar posiciones usando la resolución activa. Con 64/8, un pulso grueso representa ocho unidades canónicas. Adaptar utilidades que actualmente asumen una única escala a APIs por eje, sin cambiar los valores de ambos ejes de un perfil.

### 5.2 Significado del offset

HOME mecánico sigue siendo `(0, 0)`. En NRM el offset representa la orientación del plano de DEC respecto del meridiano. La montura alemana no exige por definición 90°; se conserva porque el código actual modela esa mecánica.

Como referencia de paridad, NRM utiliza para su modelo sur:

```text
H = 15 * (LST_h - RA_h), normalizado según el contrato actual
Este:  R = H - offset, D = DEC_celeste + 90
Oeste: R = H - offset + 180, D = -(DEC_celeste + 90)
```

No generalizar esas ecuaciones a BFT ni a ambos hemisferios. El modelo horquilla usa su transformación vectorial actual y equivalencias periódicas. Su elección de solución no se basa en historial de pier. Conservar la cuantización dentro de límites y el tratamiento especial de los polos de BFT.

### 5.3 API geométrica

Esquema de contratos:

```c
typedef struct { double ra_deg, dec_deg; } AxisPosition;
typedef struct { double ra_hours, dec_deg; } SkyPosition;
typedef enum { SIDE_AUTO, SIDE_EAST, SIDE_WEST } SideRequest;
typedef enum { PIER_UNKNOWN, PIER_EAST, PIER_WEST } PierSide;

typedef struct {
    double lat_deg, lon_deg;
    double unix_seconds;
    AxisPosition current;
    /* Snapshot de límites, perfil y revisión del contexto. */
} GeometryContext;

typedef struct {
    AxisPosition target;
    PierSide side;
    bool pole;
    double estimated_duration_s;
} GotoSolution;
```

Funciones propuestas, con error tipado y sin efectos laterales:

```text
geometry_axis_to_sky(context, axes) -> sky + pier
geometry_plan_goto(context, sky, side_request, slew_profile) -> solution
geometry_guide_offset(context, direction, rate, duration) -> signed_axis_rate
geometry_check_path(context, start, end, altitude_floor) -> verdict
geometry_capabilities() -> immutable capabilities
```

El contexto real debe incluir límites y perfil de forma concreta; evitar duplicar configuraciones mutables. Reutilizar los tipos actuales donde sirvan. La consulta de lado de destino llama al mismo planificador que GoTo con el mismo contexto y no encola nada.

En NRM, conservar AUTO asimétrico y fijar lado antes de compensar llegada. En BFT, conservar selección de menor recorrido con compensación temporal por candidato. No forzar un algoritmo de elección común por simplificar la interfaz.

Las funciones de tiempo comunes trabajan con segundos fraccionales y reciben el instante. UTC sirve para astronomía; los plazos de guía, STOP y RMT usan reloj monotónico. Un cambio UTC nunca debe prolongar un PulseGuide.

## 6. Estado y concurrencia

### 6.1 Propietarios

| Estado | Propietario de escritura | Lectores |
|---|---|---|
| Posición contada y lotes RMT | Tarea de movimiento | Snapshot protegido |
| Movimiento activo y finalización | Tarea de movimiento | Mount/proto mediante snapshot |
| Solicitudes de parada/fallo | Productores mediante API sincronizada | Tarea y camino urgente de aborto |
| Consignas MoveAxis RA/DEC/version | API de admisión bajo lock | Tarea mediante lectura coherente |
| Sitio y límites | API de configuración, solo cuando permitido | Snapshots inmutables de comandos/políticas |
| Estado TMC verificado | Driver con serialización de acceso | Ejecutor y monitor |

`volatile` no sustituye locks, atomics ni propiedad de escritura. Nunca mantener un spinlock durante UART, NVS, espera de semáforo, cola bloqueante o RMT wait.

### 6.2 Admisión y generaciones

Definir un punto de orden para STOP frente a nuevos comandos:

1. Serializar la admisión de comandos y el establecimiento de una nueva generación de parada.
2. STOP cierra admisión normal, avanza generación e invalida cola y setpoints anteriores.
3. Notifica la tarea por un camino independiente de la capacidad de la cola.
4. La tarea rechaza comandos de generaciones antiguas y confirma la finalización de esa generación.
5. Reabrir admisión después de reposo confirmado, salvo park/fault.

Evitar retener el lock de admisión mientras se espera reposo. Un evento o contador de completion debe identificar la generación: un semáforo idle antiguo no prueba que el STOP actual terminó. Si dos productores compiten, el orden linealizado determina qué comando queda antes o después de STOP.

Una publicación MoveAxis aceptada debe ser coherente con su enqueue y su generación. El consumidor no puede despertar con valores viejos porque el productor publicó después. Un enqueue rechazado no altera la consigna activa. Resolver con una sección de admisión transaccional y envío no bloqueante o un mecanismo equivalente demostrado por pruebas; no mantener un spinlock durante el timeout de cola actual.

### 6.3 Snapshot público

No publicar READY ni PARKED mientras queden pulsos comprometidos o el ejecutor siga activo. Mantener estado interno STOPPING aunque no se agregue una etiqueta serial nueva; mapearlo de forma compatible a un estado no inactivo. `is_quiescent` exige cola sin trabajo admisible, ausencia de ejecución y ausencia de RMT pendiente; `tracking == NONE` no basta.

Posición RA/DEC, velocidades, tracking, guiado e incertidumbre se leen juntos bajo el lock apropiado. Sitio y hora se capturan una vez para calcular coordenadas y LST. Una generación de configuración permite detectar snapshots incompatibles.

No convertir estimación de velocidad en posición medida. Las velocidades reportadas deben documentar si son comandadas o ejecutadas.

## 7. Parada y contabilidad de RMT

### 7.1 Parada normal

STOP normal y park dejan de comprometer nuevos lotes, permiten terminar los ya enviados dentro de un plazo acotado, consumen sus completions y contabilizan cada lote exactamente una vez. Luego limpian guía/tracking, publican el estado final y confirman la generación solicitada.

Park significa detener y quedar PARKED, conforme al comportamiento actual; no agregar un GoTo a una posición de aparcamiento. HOME significa mover a cero mecánico, no buscar un sensor físico inexistente en el flujo inspeccionado.

### 7.2 Aborto urgente

Ante fallo RMT, energía perdida u otra condición que no permita completar de forma segura, inhibir emisión y abortar. Si puede haber pasos emitidos sin conteo, marcar `position_uncertain`; no inventar el número a partir de tiempo o consigna. Un fault enclavado no se limpia por STOP, unpark ni retorno de alimentación.

El timeout de drenaje se calcula o acota a partir del máximo tiempo comprometido y un margen medido. No fijar un número arbitrario que pueda ser menor que el lote permitido. Si vence: abortar, informar fallo y conservar un estado que no afirme reposo exitoso hasta resolverlo.

### 7.3 Registro de lotes

Mantener por eje un registro suficiente de cada transacción pendiente: identificador/generación, dirección, resolución, número de pulsos y estado de completion. Congelar el factor canónico de conversión por lote; no usar la resolución TMC actual para contabilizar un lote antiguo.

No cambiar microsteps o DIR mientras haya pulsos incompatibles comprometidos. Preservar el tiempo de establecimiento DIR. Resolver los restos de distancia que no sean múltiplos de ocho sin truncar silenciosamente el destino.

La capacidad del registro debe corresponder con las transacciones reales en vuelo; no asumir que hay solo un lote porque una constante se llame batch. Probar completions tardías, duplicadas o ausentes en el harness sin contar dos veces ni acreditar pasos cancelados.

### 7.4 Llamadores y tracking

HOME, reset de límites y cambio de referencia comprueban el resultado de parada antes de modificar estado o encolar. No esperar idle desde la propia tarea de movimiento mediante una API que dependa de ella misma; separar función de solicitud de función de espera externa.

Preservar restauración de tracking tras GoTo y tras terminar movimiento manual en ambos ejes. STOP, park y fallo cancelan restauraciones pendientes. El cero de un eje no debe detener el otro; dos ceros redundantes no deben destruir tracking o guía si no existía movimiento manual que terminar.

## 8. Seguridad geométrica y límites

### 8.1 Límites mecánicos

La envolvente del perfil es inmutable. Los límites operativos pueden estrecharla, nunca ampliarla. Validar números finitos, orden y existencia de posiciones representables. Cuantizar hacia el interior; no redondear el límite hacia una región prohibida.

Modificar límites o referencia solo en reposo confirmado y sin comandos pendientes. Validar, persistir y publicar como una operación coherente. Si falla persistencia, no informar éxito durable. El reset de límites también usa esta ruta.

### 8.2 Horizonte BFT

La fórmula horquilla actual es:

```text
sin(alt) = cos(abs(lat)) * sin(D) * cos(R)
         + sin(abs(lat)) * cos(D)
```

Vive en geometría horquilla, no en el ejecutor común. Reutilizar la validación conservadora del rectángulo RA/DEC para movimientos monótonos. Verificar el tratamiento numérico del borde con una tolerancia explícita y pruebas; no introducir una tolerancia grande que permita descender apreciablemente.

Política final de BFT:

| Operación | Regla |
|---|---|
| GoTo/HOME normal | Origen y trayectoria sobre horizonte; rechazo si no se cumple |
| Tracking/guía normal | Cada compromiso de pasos debe respetar horizonte y límites |
| Manual desde región válida | No cruzar por debajo de horizonte |
| Recuperación manual desde abajo | Suelo congelado a altitud inicial; trayectoria comprometida nunca inferior a ese suelo |
| STOP/park/fallo | Siempre disponibles; no dependen de aprobar una trayectoria nueva |

La recuperación no exige subida monótona: permite variar por encima del suelo inicial. Al salir de recuperación, dejar de emitir, drenar los lotes comprometidos, comprobar posición y establecer suelo cero antes de nuevos lotes normales. No habilitar tracking automáticamente si esa transición no se completó.

Esta política cierra brechas del ZIP y resuelve la contradicción documental; no se debe describir como paridad exacta con toda la ejecución antigua.

### 8.3 Validación en dos momentos

Validar al aceptar para dar errores inmediatos. Revalidar al ejecutar contra la posición real y el contexto vigente. Para movimientos continuos y guía, verificar antes de comprometer cada nueva envolvente de movimiento.

La envolvente incluye lo pendiente de ambos ejes más el nuevo lote, no solo posición contada a destino del lote recién calculado. Si un rechazo llega después del ACK, publicar razón de fallo o detención y cancelar la restauración de tracking y acciones dependientes. No seguir como si el GoTo hubiera finalizado.

Mantener latitud fija mientras haya movimiento o trabajo pendiente, incluyendo guía autónoma. Los cambios de contexto que alteren seguridad se rechazan o invalidan comandos mediante una generación; nunca cambian silenciosamente una trayectoria ya comprometida.

En NRM, conservar límites y política actual sin activar la fórmula BFT. La restricción geométrica equivalente para NRM queda fuera de esta entrega salvo necesidad demostrada; la interfaz permite implementarla más adelante.

## 9. Rampas y TMC

Extraer `ramp_velocity` y duración a un módulo común con parámetros explícitos. Preservar 0.8°/s mínimo, umbral corto 2°, umbral gentle 8° y cap gentle 3.2°/s donde corresponden al código actual; ventanas BFT 10°/10° y NRM 5°/5°. No confundir distancias de rampa con aceleraciones en °/s².

El estimador y el ejecutor usan la misma definición de perfil. Probar límites exactos de umbrales, distancia cero, velocidad mínima, velocidad inválida y ventana triangular/trapezoidal. Tratar `v == vmin` con su límite analítico. No declarar igualdad exacta de duración si el ejecutor discretiza centigrados/lotes; fijar tolerancia basada en esa discretización.

Conservar política TMC: tracking y movimientos suaves a resolución fina/StealthChop; slews grandes a resolución gruesa/SpreadCycle. Cambio detenido y read-back verificado. Las corrientes IRUN14/IHOLD10 son los valores del código, no una recomendación de amperaje ni una calibración nueva.

La diferencia UART NRM que sale al recibir ocho bytes merece revisión: ocho bytes acumulados no garantizan una trama válida si hay eco, ruido o lectura fragmentada. Compartir un parser que valide framing, registro y CRC según el driver existente, con pruebas de fragmentación y timeout. No dar por correcta una optimización por ser más reciente.

Serializar la sonda de disponibilidad y las reconfiguraciones para que no intercalen tramas. Recuperación de alimentación reconfigura drivers y actualiza la resolución verificada; no reutiliza una caché de registros perdidos.

## 10. Protocolo y persistencia

### 10.1 Protocolo

Un parser y un conjunto de handlers sirven a ambos perfiles. Mantener nombres y unidades actuales. `capabilities` sale de velocidades y funciones efectivamente disponibles.

- NRM permite `side` east/west y `destination_side_of_pier`.
- BFT responde pier desconocido/no aplicable según su contrato actual y rechaza una petición explícita de flip. La diferencia respecto del campo antiguamente ignorado debe estar en las notas de compatibilidad.
- `guide_truncated` puede añadirse como campo común sin quitar campos previos; no confundir truncamiento con finalización normal.
- Estado y consultas no producen movimiento ni cambian referencias.
- `sync` sigue sin anunciarse como implementado.

Los fallos detectados después de aceptar un comando deben ser observables. Usar un campo aditivo de razón de detención/error o la infraestructura existente si es suficiente; probar el tamaño del buffer y clientes antes de ampliar mensajes. No afirmar que el gateway admite cambios porque no está incluido.

### 10.2 NVS

Propuesta: almacenar configuración nueva en namespaces por perfil, con nombres dentro del límite NVS, por ejemplo `cfg_nrm_ha` y `cfg_bft`. Guardar versión de esquema, identificador/revisión de perfil y límites en un registro coherente. El firmware usa únicamente el namespace de su perfil.

El namespace legado `mount` no identifica origen. Nunca importarlo automáticamente por inferencia de límites. Procedimiento:

1. Detectar configuración nueva válida para el perfil y cargarla.
2. Si no existe y hay datos legados, informar migración requerida e inhibir movimiento hasta importación explícita o inicialización deliberada.
3. Herramienta de mantenimiento registra perfil de origen elegido por el operador, valida valores y escribe el nuevo registro con commit.
4. No borrar ni modificar el namespace legado; un fallo antes del commit permite reintentar sin perderlo.
5. Si no existe configuración de ningún tipo, usar defaults del perfil como instalación nueva, con el mismo procedimiento de referencia física documentado.
6. Datos nuevos corruptos o incompatibles producen un error de configuración, no una ampliación silenciosa de límites.

La herramienta y el firmware deben compartir el esquema. Definir checksum/versionado si el blob lo requiere, read-back tras commit y tests de fallo de escritura. La importación se puede hacer por una utilidad serial o procedimiento de mantenimiento; elegir una sola vía implementable, documentarla y no imponer cambios al gateway normal.

No afirmar que se persisten posiciones físicas si los ZIP no lo hacen. Reservar identificador de referencia geométrica para futuros datos que sí dependan de ella. Cambiar offset o escala exige una revisión de perfil y tratamiento explícito de datos afectados.

Rollback: volver al binario anterior que lee `mount`; conservar exportación de configuración previa. Los cambios hechos en el esquema nuevo no aparecen mágicamente en el antiguo. Explicar esa limitación y requerir verificación de límites y referencia al volver atrás.

## 11. Pruebas y evidencia

### 11.1 Línea base reproducible

Comandos usados sobre los originales, sin hardware:

```sh
# Desde la raíz BFT
python3 -m unittest discover -s test/host -v

# Desde la raíz NRM; construye primero la biblioteca de host
make -C test/host test
```

Resultados previos: 62 y 64 tests aprobados respectivamente. No ejecutar suites CDC conectadas a una placa durante validación de escritorio. El harness NRM requiere construir su biblioteca antes de ejecutar unittest directamente.

### 11.2 Estrategia de prueba

- Portar casos existentes con trazabilidad del origen; no descartar una prueba porque el comportamiento nuevo la contradiga sin justificar el cambio.
- Comparar funciones puras antiguas y nuevas para entradas representativas; usar oráculos independientes para validar convenciones, no solo comparar dos copias del mismo error.
- Mantener tests de geometría separados por perfil y ejecutar el mismo conjunto de movimiento con ambas escalas.
- Compilar bibliotecas host distintas por perfil para evitar contaminación de símbolos/configuración.
- Observar pulsos emitidos y sus direcciones, además de posición reportada. Conservar las pruebas que fallan si se suprime DEC.

### 11.3 Casos de mayor riesgo

| ID | Caso | Resultado exigido |
|---|---|---|
| T01 | Build sin perfil o perfil desconocido | Error antes de compilar firmware |
| T02 | Cambio de perfil usando el mismo directorio | Rechazo o regeneración explícita, nunca caché mixta |
| T03 | Ida/vuelta cielo/ejes y polos | Paridad de cada geometría y límites representables |
| T04 | NRM cruza meridiano durante compensación de llegada | Conserva lado seleccionado |
| T05 | BFT cruza meridiano | Sin flip ni inversión mecánica dependiente del historial |
| T06 | STOP con ping/pong en ambos ejes | No nuevos lotes; cuenta cada completion una vez; ACK al terminar |
| T07 | STOP concurrente con enqueue/MoveAxis | Orden determinista, sin resurrección de comandos viejos |
| T08 | Cola llena al publicar tasa | Rechazo sin cambiar la consigna vigente |
| T09 | Timeout o completion ausente | Error explícito, aborto cuando corresponde e incertidumbre honesta |
| T10 | HOME/reset tras STOP fallido | Sin nuevo movimiento ni escritura de referencia/límites |
| T11 | Park mientras hay pulsos | PARKED solo al finalizar; STOP no hace unpark |
| T12 | Cambio 64/8 y destino con resto | Conteo canónico y destino correcto por eje |
| T13 | BFT acepta GoTo, cambia el origen antes de ejecutarlo | Revalidación rechaza si la nueva trayectoria es inválida |
| T14 | Horizonte con lotes pendientes en ambos ejes | Valida envolvente comprometida, no solo posición contada |
| T15 | Recuperación BFT y transición a tracking | Suelo congelado respetado, drenaje antes de suelo cero |
| T16 | Cambio de latitud con guía/cola activa | Rechazo coherente |
| T17 | NVS legada o del otro perfil | No importación silenciosa ni movimiento con configuración ambigua |
| T18 | Interrupción de commit/importación | Registro antiguo preservado; reintento definido |
| T19 | UART eco/ruido/trama parcial | Solo acepta respuesta válida completa |
| T20 | Pérdida y retorno TMC con fault previo | Recupera solo fallo recuperable; conserva fault enclavado |
| T21 | Dos ceros manuales redundantes durante tracking/guía | No cancela modos ajenos a una sesión manual |
| T22 | Rampa a velocidad mínima exacta | Duración finita y concordancia con ejecución |
| T23 | Protocolo por perfil | Identidad, rangos, pier y rechazos coherentes |

Pruebas físicas posteriores: pinout y memoria común, signos de los ejes, referencia de 90° NRM, movimientos lentos, límites, STOP, guía, tracking, GoTo y meridiano. Confirmar primero sin carga peligrosa y luego con la carga prevista. Los umbrales de tiempos y precisión se derivan de baseline y mediciones; no inventarlos para lograr PASS.

## 12. Plan de PRs y criterios de revisión

| PR | Cambios | Verificación y dependencia |
|---|---|---|
| 0 | Inventario de todas las diferencias, baseline, manifiesto de fuentes | Suites originales y matriz completa, sin cambios de firmware |
| 1 | BSP común, selección obligatoria de perfil, datos mecánicos y adaptador config | Builds y tests de configuración; conservar comportamiento NRM |
| 2 | Interfaz geométrica pura y extracción NRM | Paridad de NRM, sin simplificación de fórmulas |
| 3 | Geometría BFT, signos de guía, capacidades geométricas | Paridad BFT y pruebas de meridiano/polos |
| 4 | Rampas comunes y conversiones por eje | Escalas, ventanas y caso singular; ambos perfiles |
| 5 | Admisión, generación STOP, drenaje, barrera y snapshots | Carreras, RMT, HOME/park/límites; mantener APIs adaptadoras |
| 6 | Política de trayectoria BFT y cierre de brechas | Horizonte al aceptar/ejecutar/comprometer y recuperación |
| 7 | NVS versionada, importación y rollback | Esquemas cruzados, fallos de commit y configuración pendiente |
| 8 | Protocolo común, periféricos restantes y driver TMC reconciliado | Contrato, UART, regresiones y capacidades |
| 9 | CI de ambos perfiles, documentación, paquete de release | Builds reproducibles y procedimiento de banco |

Se pueden ajustar límites entre PRs por dependencias reales, pero no mezclar renombrados extensos, nuevas matemáticas y cambios de concurrencia en un mismo parche. Cada PR describe qué comportamiento conserva, qué corrige, qué pruebas lo acreditan y qué sigue pendiente.

En PR0 clasificar todas las diferencias de los 92 archivos compartidos no idénticos del ZIP y de archivos exclusivos; esa cifra incluye documentación y tests. No limitarse a motores: LED, USB, runtime, build y clientes de pruebas también pertenecen al alcance de paridad.

## 13. Riesgos y decisiones de cierre

- La identidad electrónica no demuestra igualdad del signo mecánico ni del cero geométrico. Mantener esas dos variables separadas.
- Drenar lotes conserva conteo pero introduce latencia de parada. Medirla y conservar aborto urgente prioritario.
- Las pruebas host pueden ocultar problemas de ISR, caché, planificación y latencia UART. La compilación IDF y el banco son entregas separadas.
- La restricción de horizonte BFT se fortalece respecto al ZIP; señalar el cambio y probar recuperación para no dejar la montura sin salida.
- Un GoTo a cero contado no demuestra referencia física después de pasos inciertos. No limpiar `position_uncertain` solo por llegar al cero estimado; mantener una operación explícita de referencia física según el contrato que se valide.
- El mismo PCB no detecta qué montura está conectada. El binario debe identificar claramente su perfil; no ofrecer autodetección ficticia.
- Las mejoras de movimiento no quedan como flags exclusivos BFT. Una vez reconciliadas, ambos perfiles usan el mismo núcleo.

## 14. Prompt de arranque para Claude

Copiar el siguiente texto junto con ambos documentos y los dos ZIP o repositorios:

> Trabajá sobre NRM-HA para convertirlo en un firmware común para NRM-HA y BFT. Leé primero el PRD de unificación y esta arquitectura. El hardware electrónico es idéntico: usá un BSP común; conservá perfiles mecánicos y estrategias de geometría. No implementes el PRD anterior de tracking avanzado ni elimines el offset de 90° de NRM. Los identificadores y funciones propuestos en la arquitectura son contratos de destino, no APIs ya existentes.
>
> Empezá por PR0: inspeccioná ambos árboles reales, reconciliá todas las diferencias, ejecutá las suites host y registrá discrepancias entre documentación y código. Después implementá incrementalmente perfiles, extracción geométrica y las siguientes fases, manteniendo pruebas de ambos perfiles. Las decisiones rutinarias dentro del alcance se resuelven con el código y las pruebas; las incógnitas físicas se registran y no bloquean trabajo independiente de ellas.
>
> Prestá especial atención a STOP frente a nuevos comandos, conteo de RMT, estado público antes de reposo, recuperación de horizonte BFT y datos NVS sin identificador. No copies una implementación como correcta solo por pertenecer a NRM o BFT. Conservá los casos de prueba de origen y documentá cualquier cambio funcional deliberado.
>
> No flashees, borres NVS ni muevas una montura como parte del trabajo de escritorio. No modifiques el gateway ausente. Al cerrar cada entrega, informá archivos cambiados, pruebas ejecutadas, limitaciones y siguiente paso. Distinguí software validado en host, compilación IDF y aceptación física; no declares terminada esta última sin banco.
