# PRD del firmware unificado NRM-HA y BFT

Versión 1.0 · 25 de noviembre de 2026 · Estado: alcance acordado y especificación para implementación incremental.

Documento complementario: [Arquitectura detallada](Arquitectura_Firmware_Unificado_NRM_HA_BFT.md).

> **Nota de evolución — 29 de noviembre de 2026.** Este documento conserva su alcance y contenido histórico de unificación NRM-HA/BFT. El estado posterior (incluido Monturita), la secuencia MA04 → BASE01 → REF01 experimental → MA05 y la evolución de tracking avanzado se registran en [Plan global de evolución](Plan_Global_Mount_Firmware.md). REF01 no modifica los contratos de seguridad de esta especificación ni autoriza iniciar el experimento antes del cierre de MA04. Las exclusiones de alcance originales siguen aplicando a la entrega histórica, no a toda la evolución futura. Consultar el plan para el estado actualizado; no interpretar las propuestas originales como APIs verificadas del repositorio actual.

## 1. Objetivo y decisión principal

Convertir el firmware NRM-HA en una única base de código que permita generar un firmware para NRM-HA y otro para BFT mediante perfiles de compilación. Incorporar todas las funcionalidades existentes de BFT: las mejoras generales pasarán al núcleo común; las diferencias de geometría, mecánica y capacidades se conservarán en su perfil y estrategia geométrica.

El usuario confirmó que el hardware electrónico es idéntico. Habrá una configuración común de placa, periféricos y entorno ESP-IDF. No se mantendrán dos configuraciones electrónicas por diferencias históricas de los repositorios. Los valores contradictorios de flash, buzzer y cableado deben reconciliarse con el equipo instalado antes de flashear.

La base de integración es NRM-HA. Esto no significa que todas sus implementaciones prevalezcan: BFT aporta geometría con entradas explícitas, rampas separadas, parada con drenaje RMT, validaciones de guiado y protección de horizonte al aceptar GoTo.

## 2. Relación con el PRD anterior

El documento `PRD_NRM_HA_Tracking_Avanzado.md` aporta contexto de evolución futura. Sus instrucciones de comenzar por MoveAxis y trabajar primero solo en NRM no gobiernan esta entrega. La prioridad actual es unificar los firmwares.

Quedan fuera de alcance:

- Seguimiento de satélites, efemérides y clientes SkyTrack.
- Tasas no siderales, modelo multipunto y compensación polar.
- Cambios en el gateway Go o promesas de compatibilidad ASCOM no verificadas.
- Nuevo planificador de velocidades continuas sin abortos RMT.
- Cambiar el cero físico de HOME o recalibrar automáticamente una montura.
- Flashear o mover hardware como parte de la implementación de escritorio.

La arquitectura debe permitir esas ampliaciones posteriormente, sin crear subsistemas especulativos ahora.

## 3. Fuentes y línea base

| Fuente | Referencia del ZIP |
|---|---|
| NRM-HA | `nrm_ha-motores-tmc.zip`, raíz `nrm_ha-motores-tmc/`, identificador archivado `dd2b71e8f3d4feeb7a7b99e77b4cfd748cd54937` |
| BFT | `bft_firmware-motores-tmc.zip`, raíz `bft_firmware-motores-tmc/`, identificador archivado `f74563c58ea674fb8ae239e1f40fb4dcb21a473b` |
| Contexto futuro | `PRD_NRM_HA_Tracking_Avanzado.md` |

Ambos ZIP contienen código TMC2209. La descripción ISS42 del PRD anterior no corresponde a estos archivos.

Durante el análisis se ejecutaron las pruebas de host originales: BFT, 62 aprobadas; NRM, 64 aprobadas después de construir su biblioteca de host. No se ejecutó compilación ESP-IDF ni pruebas físicas. Las cifras son una referencia, no un objetivo de cantidad de tests.

En `main/` hay 100 rutas comunes, 56 idénticas byte por byte. Los comentarios y documentos internos no deben considerarse prueba de que una protección esté conectada a todos los caminos de ejecución.

## 4. Diferencias que el producto debe representar

| Propiedad del código actual | BFT | NRM-HA | Destino |
|---|---|---|---|
| Geometría | Horquilla ecuatorial | Ecuatorial alemana | Estrategia geométrica |
| Reducción total | 500:1 | 300:1 | Perfil mecánico por eje |
| GoTo máximo | 4°/s | 6°/s | Perfil de movimiento |
| MoveAxis máximo | 1°/s | 1°/s | Parámetro común inicial, extensible por perfil |
| Límites RA iniciales | −100° a +100° | −100° a +100° | Perfil |
| Límites DEC iniciales | −135° a +50° | −150° a +150° | Perfil |
| Envolvente admitida por el software | RA −100/+100, DEC −135/+50 | Ambos ejes dentro de ±180° | Perfil; no confundir con validación física |
| Referencia RA geométrica | Sin offset de 90° | Offset de 90° | Perfil geométrico |
| Flip de meridiano | No | Sí | Capacidad y política |
| Ventana de rampa por tramo | 10° | 5° | Perfil de movimiento |
| Conversión por hemisferio | Norte y sur | Formulada para el sur | Estrategia; no ampliar NRM sin pruebas |

Los valores representan el comportamiento del código aportado, no nuevos límites certificados con carga.

HOME continúa siendo RA mecánica 0°, DEC mecánica 0° en ambos. Los 90° de NRM describen una referencia geométrica, no una posición inicial distinta del contador. Se preservan hasta verificar físicamente que corresponden; no se eliminan durante la unificación.

Los ZIP difieren en DIR positivo (BFT LOW, NRM HIGH), buzzer (4/6) y flash (16/8 MB). Tras la aclaración del usuario, estas diferencias se tratan así: una sola placa y pinout; el signo entre giro del motor y giro mecánico puede seguir siendo una calibración por eje; la flash se configura por capacidad real, no por tamaño máximo encontrado en los repositorios.

## 5. Requisitos funcionales

### RF01 Una sola base y dos perfiles

Debe existir una selección explícita de `nrm_ha` o `bft`, con dos artefactos identificables y directorios de compilación separados. Perfil ausente o desconocido produce error de configuración. No hay selección de montura en ejecución ni detección automática por USB.

El núcleo no debe depender de comparaciones de nombres ni de condicionales BFT/NRM repartidos por los algoritmos. El enlace selecciona el perfil y la estrategia geométrica.

### RF02 Hardware electrónico común

Ambos destinos usan el mismo soporte ESP32-S3, configuración de periféricos, drivers y ajustes de memoria. Preservar STEP/DIR, UART TMC, LED, buzzer, USB y secuencia de inicialización.

La mejor configuración significa una configuración coherente y verificada para la placa común. No implica aumentar corrientes, memoria declarada, velocidad ni frecuencia sin evidencia. Mantener los valores TMC actuales durante la consolidación.

### RF03 Mecánica y geometría independientes

Mantener reducción, sentido mecánico por eje, límites y parámetros de rampa en perfiles declarativos. La geometría resuelve conversiones y selección de solución; el ejecutor trabaja en unidades mecánicas.

BFT conserva cruce del meridiano sin flip y no adquiere dependencia del lado de pier. NRM conserva selección AUTO asimétrica, lado explícito y bloqueo del lado elegido durante el GoTo. Guiado y estado utilizan la misma convención geométrica que GoTo.

### RF04 Motor de movimiento único

Compartir colas, RMT, contabilidad de pasos, GoTo, tracking sideral/solar/lunar, MoveAxis, PulseGuide, HOME, park/unpark y gestión de errores. Mantener los contadores en unidades canónicas finas, incluso durante slews a resolución gruesa.

La parada normal debe reconciliar lotes comprometidos cuando sea posible y confirmar reposo antes de devolver éxito. El aborto por fallo tiene prioridad sobre el drenaje y reporta incertidumbre si no se puede acreditar el conteo.

No declarar resuelto el problema de continuidad MoveAxis por trasladar las consignas versionadas de NRM: su camino actual todavía aborta RMT al cambiar velocidad.

### RF05 Límites y seguridad

Separar envolvente mecánica del perfil, límites operativos persistidos y restricciones geométricas. Validar finitud, orden y pertenencia a la envolvente. Ningún modo puede saltarse los límites mecánicos.

Conservar la validación de horizonte BFT existente y cerrar explícitamente sus brechas según la arquitectura. El comportamiento ante una trayectoria rechazada y los comandos dependientes debe ser determinista. Las protecciones de guiado de BFT no deben desaparecer al portar su perfil.

Fallos de hardware enclavados no se limpian al volver la alimentación. La pérdida de alimentación se detecta actualmente a través de disponibilidad de los TMC por UART; no debe presentarse como medición de tensión ni detección física instantánea.

### RF06 Contrato serial común

Conservar mensajes y campos de ambos perfiles. Publicar identidad, velocidades y capacidades verdaderas desde el perfil. BFT no anuncia flip; NRM mantiene consulta de lado de destino y selección explícita.

Una operación específica no soportada devuelve un rechazo claro. Los cambios respecto de entradas que antes se ignoraban se documentan y prueban; no se promete compatibilidad exacta con comportamiento ambiguo.

Usar una captura coherente de posición, sitio y tiempo para coordenadas y LST. Conservar `position_uncertain` y documentar la incorporación común de `guide_truncated`.

### RF07 Persistencia identificada

Evitar que una configuración mecánica de una montura se interprete como perteneciente a la otra. Versionar e identificar los datos nuevos, conservar el almacenamiento antiguo durante la migración y ofrecer una importación explícita y validada.

No inferir el perfil de datos antiguos sin identificador a partir de valores que se solapan. Una migración pendiente o incompatible no debe habilitar movimiento con límites más amplios sin advertencia.

### RF08 Observabilidad y pruebas

Registrar perfil, revisión de configuración, versión de firmware y causa de errores. Probar ambos perfiles en host y ESP-IDF. Las pruebas comunes verifican el núcleo y las específicas preservan geometría, trayectoria y capacidades.

Distinguir aceptación de comando, ejecución de pasos, contabilidad y movimiento físico. Ni un ACK ni un contador actualizado prueban que el eje giró.

## 6. Brechas detectadas que forman parte de la migración

| Tema | Hecho observado | Tratamiento |
|---|---|---|
| Horizonte BFT | La llamada a validación se encuentra en `mount_slew_to_coordinates.c`; no se encontró llamada equivalente en la tarea de movimiento | Conservar la validación inicial y añadir validación al ejecutar y comprometer movimiento bajo una política explícita |
| Recuperación BFT | `MOUNT.md` rechaza HOME debajo del horizonte; un comentario de `mount_home.c` lo presenta como recuperación permitida | Adoptar recuperación manual controlada; HOME/GoTo/tracking normales se rechazan debajo del horizonte. Es una corrección de seguridad documentada |
| STOP y park | Drenaje BFT y espera NRM resuelven partes distintas; existen escrituras tempranas de READY/PARKED | Unificar solicitud, finalización y publicación de estado |
| HOME NRM | `motors_home()` no propaga actualmente el resultado de `motors_stop()` | No encolar HOME si no se confirmó la parada |
| Reset de límites NRM | Puede continuar tras un STOP fallido | Aplicar y persistir únicamente tras reposo confirmado |
| Estimación de rampas | La expresión logarítmica tiene un caso singular cuando objetivo y velocidad mínima coinciden | Añadir límite analítico y pruebas; no trasladar el defecto |
| Concurrencia | `volatile` no establece coherencia de estructuras ni orden de operaciones | Definir propietario y sincronización de estado, consignas, cola y parada |

Estas correcciones se separan de los movimientos de archivos y se acompañan de pruebas de regresión.

## 7. Entregas y criterios de salida

| Entrega | Resultado | Criterio de salida |
|---|---|---|
| E0 Inventario | Matriz de todas las diferencias, contratos y pruebas base | Cada diferencia funcional tiene destino o decisión registrada |
| E1 Perfiles y placa | Dos builds, una electrónica común, perfiles mecánicos | Perfil obligatorio, configuración aislada, constantes rastreables |
| E2 Geometría | Horquilla y alemana detrás del mismo contrato | Pruebas de conversión, HOME, polos, meridiano y guiado |
| E3 Límites y persistencia | Restricciones e importación identificada | Tests de NVS inválida, perfil cruzado, cambios en movimiento y trayectoria |
| E4 Movimiento | Rampas, STOP, park, colas, RMT y TMC comunes | Pruebas con lotes en vuelo, fallos, carreras y cola llena |
| E5 Protocolo | Contrato compartido y capacidades por perfil | Suites seriales/simuladas para ambos destinos sin pérdida de funciones |
| E6 Banco y cierre | Builds reproducibles, documentación y rollback | Validación física de cada montura, resultados y pendientes explícitos |

Cada entrega puede dividirse en PRs pequeños. E3 y E4 comparten invariantes de parada y admisión; la infraestructura necesaria puede adelantarse, manteniendo cada cambio testeable.

## 8. Matriz mínima de aceptación

| Grupo | Casos obligatorios |
|---|---|
| Compilación | Ambos perfiles; perfil ausente/inválido; cambio de perfil sin reutilizar caché incorrecta |
| Electrónica | Pinout común, identidad de placa, flash coherente, lecturas/escrituras TMC verificadas |
| Mecánica | Conversión pasos/grados por eje; sentido DIR; microsteps 64/8; restos de pasos gruesos |
| Geometría | Ida/vuelta, polos, HOME, límites, cuantización, hora/sitio coherentes |
| BFT | Meridiano continuo, sin flip, hemisferios, horizonte y recuperación manual |
| NRM | AUTO, EAST/WEST, lado bloqueado al llegar, consulta sin efectos laterales |
| Movimiento | Tracking, GoTo, MoveAxis por eje, PulseGuide y restauración de tracking |
| Parada | Cola llena, guía activa, lotes en vuelo, timeout, parqueo, comandos simultáneos |
| Fallos | Pérdida TMC, RMT sin completion, fallo de reconfiguración, fault enclavado |
| Persistencia | Datos antiguos, válidos, corruptos, perfil incorrecto, commit interrumpido, rollback |
| Protocolo | Capacidades, estado, rechazos, rangos y campos de cada perfil |
| Banco | Giro real, HOME real, parada y límites con montaje controlado; luego carga habitual |

## 9. Decisiones pendientes y cómo avanzar

- Offset NRM: preservar 90° durante el refactor; confirmar en banco antes de recalibrar.
- Electrónica común: verificar capacidad de flash, GPIO del buzzer y conexión física; no bloquea las pruebas host ni la extracción de perfiles.
- Polaridad mecánica: conservar inicialmente LOW BFT/HIGH NRM como datos de perfil, hasta medir el sentido físico positivo.
- Finales de carrera: no se encontró una ruta GPIO explícita en la búsqueda del código de `main/`. Si existen externamente, documentar su circuito; una función nueva de firmware requiere conocer el cableado.
- Gateway: no está incluido. Conservar el contrato observado; probar integración real antes de afirmar compatibilidad completa.

## 10. Definición de terminado

Una base NRM-HA genera ambos firmwares sin duplicar el ejecutor ni los drivers. La placa es común y las diferencias legítimas viven en perfiles y estrategias. Todas las funcionalidades de BFT y NRM tienen una prueba o una validación física identificada; las correcciones deliberadas tienen comportamiento documentado. Ambos builds pasan sus pruebas, la migración NVS y el rollback están definidos y el banco confirma cada montura.

La finalización de software y la aceptación física se reportan separadamente. No se declara el proyecto terminado con simulaciones solamente, ni se incorporan las funcionalidades futuras del PRD de tracking para ampliar artificialmente esta entrega.
