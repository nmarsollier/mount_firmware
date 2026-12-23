# Reglas de Desarrollo del Proyecto mount_firmware

Mantener este archivo en formato simple, para que pueda leerse y editarse rapidamente

## Proyecto hermano (gateway Go)

Este firmware se comunica por USB CDC-ACM con una app de escritorio Go que expone
Alpaca/UI. Su código vive en **otro repo local**:

- **`~/Dev/mount_panel`** — gateway Go (módulo `github.com/nmarsollier/mount_panel`).
  Documentación en su `README.md` y `CLAUDE.md`.

Cuando se necesite buscar referencias de código del gateway, leer su protocolo de
consumo o consultar cómo se implementa el lado Alpaca/UI, mirar ahí.

**Ubicación de la documentación (por propiedad, no por directorio de trabajo).** Los análisis,
diseños y registros específicos del gateway viven en su propio repo (`~/Dev/mount_panel/docs/`); la
documentación cross-componente — el audit ASTRO01, el roadmap, el producto/arquitectura, los ADRs y las
especificaciones de protocolo — vive en `mount_firmware/docs/`. Al crear o mover documentación, ubicarla
según el componente que la posee, independientemente del directorio de trabajo actual.

## Documentación definitiva

- `README.md` — Informacion general del proyecto, Configuración del entorno, compilación y ejecución.
- `docs/README.md` — navegación y responsabilidades de directorios.
- `docs/WORKFLOW.md` — metodología de desarrollo compartida (canónica).
- `docs/DEVELOPMENT.md` — procedimientos de build/flash/test del firmware.
- `docs/VALIDATION.md` — resumen de validación.
- Producto, dominio y arquitectura (documento maestro, normativo y obligatorio) — authoritative in `mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md` (relocated from this repository as part of ASTRO01.9).
- Roadmap global (REF01/REF02, MA04–MA08, PROTO01, PERF01, ASTRO01/AST01/AST02/AST04/AST05) — authoritative in `mount_panel/docs/ROADMAP.md` (relocated from this repository as part of ASTRO01.9).
- Architecture Decision Records D01–D37 — authoritative in `mount_panel/docs/adr/` (relocated from this repository as part of ASTRO01.9).
- `docs/specifications/` — especificaciones normativas (protocolo PROTO01, contrato PERF01).
- `docs/audit/` — auditoría histórica ASTRO01 y análisis consolidados.
- `docs/analysis/` — investigaciones activas (ASTRO01.7.5.4).
- `docs/reference/TMC.md` — Documentacion de hardware TMC2209.
- `docs/reference/MOTOR_17HM19-1684S.md` - Detalles tecnicos motor paso a paso de 0.9 grados por pase.
- `docs/specifications/PROTO01_SPECIFICATION.md` + `docs/specifications/PROTO01_COMMON.md` — protocolo serial CDC-ACM (framing, catálogo de comandos, handshake).
- `test/README.md` — suites de pruebas (host y CDC) y perfiles.

El código actual es la fuente de verdad sobre el comportamiento implementado; los
informes históricos (REF01/REF02 intermedios) no prevalecen sobre él.

## Flashing policy

The operator is responsible for connecting the intended ESP32 and selecting the
firmware to flash; only one ESP32 is connected during flashing.

Flashing tools must flash the selected firmware directly onto the connected
ESP32. They must never validate `device_id`, `device_type`, board identity,
installed firmware identity or firmware version, never require the installed
application protocol to match the firmware being flashed, never implement
firmware-to-device compatibility checks, and never request identity
confirmations. Keep the scripts simple and independent of application-level
device identity, retaining only the operational checks for bootloader entry,
communication, flash writing and error reporting.

Applies to MOUNT, EAF, FAN and AMB. Here it affects the flash workflow
(`idf.py flash` via `make flash`, with the flash port auto-detected by
`test/proto/client.py`).

## README policy

The root `README.md` is concise and operational, with this order of sections:

- Overview
- Features
- Requirements
- Build
- Flash
- Tests
- Documentation

Describe the project and its capabilities at a high level. Provide complete,
accurate and reproducible build, flashing and test commands from the actual
implementation. Respect the flashing policy (one connected ESP32, no device or
firmware identity validation). Keep architecture, hardware details, protocol
specifications, state machines, synchronization mechanisms and detailed test
coverage in their own documentation files and link to them instead of
duplicating their contents. This file remains the authoritative source of
project rules and development guidelines.

## Definicion del proyecto

- Logica para manejar montura ecuatorial con harmonic drives para astrofotografia
- Monturas H300 con harmonic drives de reduccion 100:1 y poleas GT2 9mm 3:1 (20T→60T) reduccion 303:1 en ambos ejes
- Montura BFT con harmonic de reduccion 100:1 y poleas GT2 9mm 5:1 (20T-100T), reduccion 500:1 en ambos ejes
- Montura Monturita con poleas GT2 reduccion total 4:1
- Utiliza una placa ESP32-S3 44 pines
- Utiliza 2 motores Nema 17 controlados por drivers TMC2209 (microstepping dinámico: la resolución se selecciona por la velocidad máxima prevista de cada trayectoria/sesión)
- Los motores se alimentan directo de fuente 12V (VM de los TMC2209); la placa ESP32-S3 se alimenta exclusivamente por USB (5V)

### Harmonic Drives

En las monturas que lo poseen : 
- Harmonic Drive de reduccion 100:1 (https://www.ebay.com/itm/286960016334)

### Motores Nema 17 con TMC2209

- Motores Nema 17 de 1.8° o 0.9° dependiendo de la montura, controlados por drivers TMC2209 (StealthChop/SpreadCycle)
- Los drivers se configuran por UART single-wire (TX por resistor 1kΩ, RX directo a PDN_UART)
- Microsteps dinámicos via CHOPCONF.MRES (la resolución se selecciona por la velocidad máxima prevista)
- Reduccion total 303:1, 500:1 y 4:1
- Documentacion de referencia del TMC2209: ver `docs/reference/TMC.md` (datasheet rev 1.09)
- Corrientes IRUN/IHOLD en el perfil de las monturas 

### Drivers TMC2209

- Driver inteligente por eje, alimentado por VM (12V), logica VCC_IO 3.3V (sin level shifting)
- STEP/DIR directos desde GPIO (3.3V CMOS, flanco ascendente en STEP)
- Sin pin ENABLE (habilitado por defecto) ni ALARM conectados
- Deteccion de energia: los drivers quedan mudos sin VM → `tmc2209_probe()` (lee DRV_STATUS)

## Placa ESP32-S3

### Identificacion

- **Modelo**: ESP32-S3 44 pines
- https://www.amazon.com/dp/B0F5QCK6X5
- **SoC**: ESP32-S3 (Xtensa 32-bit LX7, doble nucleo)
- **Chip USB-Serial**: Bridge QinHeng CH343 (VID 0x1A86) cableado a UART0 — flasheo + monitor; el protocolo CDC-ACM va por el USB nativo del SoC (VID 0x303A, /dev/cu.usbmodem*)
- **Flash**: 16 MB
- **PSRAM**: 8 MB (octal)

### Especificaciones tecnicas

- **CPU**: Tensilica Xtensa 32-bit LX7, doble nucleo, hasta 240 MHz
- **Alimentacion**: 5V via USB (exclusivamente; los 12V alimentan solo el VM de los motores)
- **Logica I/O**: 3.3V (no tolera 5V, LED y buzzer directos a GPIO 5 y 4)
- **GPIO digitales**: 45 (configurables)
- **ADC**: 2 conversores SAR ADC de 12 bits, hasta 20 canales
- **UART**: 3 controladores UART
- **I2C**: 2 controladores I2C
- **SPI**: 4 controladores SPI
- **PWM**: 8 canales LEDC independientes
- **USB**: USB OTG 1.1 (nativo, sin chip externo)

### Pinout definitivo H300

Se definen en los perfiles, como base se toma:

| GPIO | Funcion           | Notas                                              |
|------|-------------------|----------------------------------------------------|
| 10   | STEP- RA          | Pulso STEP eje ascension recta (directo al TMC2209)  |
| 9    | DIR- RA           | Direccion eje ascension recta (directo al TMC2209)    |
| 15   | STEP- DEC         | Pulso STEP eje declinacion (directo al TMC2209)       |
| 7    | DIR- DEC          | Direccion eje declinacion (directo al TMC2209)        |
| 12   | TMC RA TX         | UART1 TX → 1kΩ → PDN_UART del TMC de RA              |
| 13   | TMC RA RX         | UART1 RX directo a PDN_UART del TMC de RA             |
| 17   | TMC DEC TX        | UART2 TX → 1kΩ → PDN_UART del TMC de DEC             |
| 18   | TMC DEC RX        | UART2 RX directo a PDN_UART del TMC de DEC            |
| 5    | LED externo       | LEDC PWM, indicador de estado (directo a GPIO)        |
| 4    | BUZZER            | Buzzer activo (directo a GPIO, HIGH=beep)             |
| 41   | PCNT RA           | Entrada PCNT del STEP-RA (diagnostico PCNT01, solo H300) |
| 42   | PCNT DEC          | Entrada PCNT del STEP-DEC (diagnostico PCNT01, solo H300) |

**Conexion TMC2209 (sin level shifting):**
Los drivers TMC2209 aceptan logica 3.3V en STEP/DIR, asi que van
directos a los GPIO (no hace falta el UMC2003). Cada TMC se configura
por un UART single-wire dedicado: TX (con resistor serie de 1kΩ) y RX
(directo) sobre el pin PDN_UART. El pin de habilitacion (EN) no se
conecta (habilitado por defecto) y los pines de diagnostico (DIAG/INDEX)
no se usan en esta revision.

**Alimentacion:**
| Pin  | Funcion           |
|------|-------------------|
| USB  | 5V — alimentacion exclusiva de la logica de la placa ESP32-S3 |
| 12V  | Alimentacion de potencia (VM de los TMC2209) — no alimenta la logica de la placa |
| GND  | Tierra comun (placa y drivers comparten la misma tierra) |

**Uso futuro:**
| GPIO | Funcion     | Notas                              |
|------|-------------|------------------------------------|
| 6    | I2C SCL (2do bus) | Display / sensor adicional  |
| 1    | Libre       | (ex PWR-SENSE, ya no se usa ADC)   |
| 14   | Libre       | (ex STEP- RA)                      |

### Pines con restricciones (NO USAR)

| GPIO | Restriccion                                 |
|------|---------------------------------------------|
| 0    | Boot: LOW en reset = modo flash (ROM boot)  |
| 3    | Strapping JTAG (LOW al boot)                |
| 43   | UART0 TX, consola debug (USB-Serial nativo) |
| 44   | UART0 RX, consola debug (USB-Serial nativo) |
| 45   | Strapping (VDD_SPI voltage)                 |
| 46   | Strapping: modo de arranque (con GPIO0). GPIO46=1 + GPIO0=0 es invalido |

## Arquitectura

Capas del sistema, de afuera hacia adentro:

```
App de escritorio Go (Alpaca/UI) → USB CDC-ACM → Proto → Mount (orquestacion) → Motors → STEP/DIR (hardware)
```

- **usb_cdc** (`main/usb_cdc/`) — Transporte USB CDC-ACM via TinyUSB: init, RX task, TX.
- **proto** (`main/proto/`) — Protocolo serial: framing, dispatch, handlers por familia, sesion.
- **Mount** (`main/mount/`) — Orquestacion logica del montaje: estado, coordenadas, sincronizacion.
- **Runtime** (`main/runtime/`) — Inicializacion y ciclo de vida del sistema.
- **Motors** (`main/motors/`) — Control de motores de alto nivel y ejecucion hardware: GPIO DIR, GPTimer para STEP, microstepping dinamico y gating de energia.
- **TMC** (`main/tmc/`) — Driver TMC2209 por UART single-wire: init, probe, reinit y cambio de microsteps con verificacion.
- **Motion** (`main/motion/`) — Conversión de unidades (grados ↔ pasos canónicos) y rampa de slew.
- **Geometry** (`main/geometry/`) — Geometría de montura (alemana / horquilla).
- **Profiles** (`main/profiles/`) — Perfiles de montura (datos mecánicos, pines, techos).
- **LED** (`main/led/`) — Control PWM del LED externo en GPIO 5. Estados: tenue (normal), brillante (slewing), respiracion (error).
- **Buzzer** (`main/buzzer/`) — Buzzer activo de eventos en GPIO 4 (directo a GPIO, HIGH=beep). Beeps de arranque, inicio y fin de goto/move axis.
- **StepCheck** (`main/stepcheck/`) — Diagnostico PCNT01 de pulsos STEP via PCNT: contadores emitidos/detectados/esperados por eje, lectura periodica y exposicion por protocolo (solo lectura, habilitado por profile).
- **Utils** (`main/utils/`) — Utilidades transversales (parser, validacion).

## Reglas generales

- **Consistencia arquitectónica:** la consistencia arquitectónica prevalece sobre la
  conveniencia de implementación local. Las inconsistencias existentes no deben tratarse
  como precedentes arquitectónicos válidos. Seguir la arquitectura canónica e informar las
  desviaciones en lugar de perpetuarlas.
- Nunca hacer commit o push a github sin autorizacion explicita
- Siempre basarse en codigo desde el disco como unica fuente de verdad. 
- El codigo fuente es la unica referencia valida para entender detalles de implementacion
- La documentacion en /doc es la referencia sobre arquitectura, capacidades y diseño
- Cualquier ambiguedad entre documentacion y codigo, se debe consultar, nunca asumir una de las dos como valida
- Antes de cualquier cambio leer el estado actual del archivo a modificar
- Proyecto programado en C funcional
- Modulos separados por dominio, cada dominio en una carpeta dentro de `main/`
- Cada dominio expone exactamente un header público y a lo sumo un header interno compartido:
    - `dominio.h` — API publica (funciones que otros modulos pueden llamar)
    - `dominio_internal.h` — API interna (funciones compartidas solo entre archivos del mismo modulo)
  Sin headers específicos de feature, sin headers internos vacíos y sin dependencias entre
  headers privados de paquetes distintos. Los helpers locales de una unidad de traducción
  permanecen `static`.
- La funcionalidad matemática de un dominio pertenece al paquete dueño del dominio, no a
  `utils` por defecto.
- Un archivo `.c` por caso de uso dentro de cada modulo
- Las funciones publicas comienzan con el nombre del modulo, seguido de `_`
- Las variables de estado de un modulo nunca se acceden directamente desde afuera. Solo a traves de funciones publicas del modulo
- Respetar principios: DRY - YAGNI - KISS
- El codigo y sus comentarios dentro de archivos con extension .c y .h se escriben en **siempre en ingles**
- La documentacion (archivos .md) se escribe **siempre en ingles**
- Los tags de comentarios deben definirse como constante y su valor es el mismo nombre del archivo en mayuscular y sin la extension .c

## Gobernanza de cambios — jerarquía de autoridad y contratos

Los tests verifican el producto definido; no redefinen el producto para que pasen.
Ante un test fallido nunca se modifica una decisión funcional o arquitectónica ya
aprobada sin autorización explícita del propietario.

### Jerarquía de autoridad

1. Decisiones explícitas y autorizaciones del propietario del proyecto.
2. Contratos funcionales y arquitectónicos aprobados (ver `docs/PRODUCT_AND_ARCHITECTURE.md`).
3. Implementación de producción.
4. Tests.

El código fuente es la fuente de verdad sobre el comportamiento actualmente
implementado, pero no sobre el comportamiento que debería implementar el producto.
Los tests pueden contener errores, expectativas obsoletas o supuestos incorrectos.
Un test fallido no autoriza cambiar un requisito funcional o arquitectónico.

### Reglas obligatorias (prohibiciones)

- No modificar decisiones de producto para solucionar tests fallidos.
- No cambiar contratos arquitectónicos sin autorización explícita.
- No modificar parámetros físicos, velocidades, aceleraciones, límites o políticas de seguridad para conseguir que una prueba pase.
- No eliminar tests que protegen contratos aprobados para ocultar regresiones.
- No relajar tolerancias sin una justificación matemática o física verificable.
- No aumentar timeouts indiscriminadamente.
- No introducir recuperaciones automáticas que oculten errores.
- No modificar artificialmente posiciones o referencias mecánicas.
- No modificar el documento de contratos para justificar retrospectivamente un cambio de implementación.

Estas restricciones no impiden refactorizar código, mejorar algoritmos, eliminar
duplicaciones o corregir defectos, siempre que se preserven los contratos.

### Procedimiento ante tests fallidos

Antes de modificar código o tests:

1. Identificar qué pretende verificar la prueba.
2. Identificar los contratos relacionados.
3. Analizar el comportamiento esperado y observado.
4. Determinar la causa del fallo.
5. Clasificar el problema:
   - A. Defecto de implementación → corregir la implementación preservando los contratos.
   - B. Defecto del test → corregir el test y justificar por qué su expectativa anterior era incorrecta.
   - C. Problema del entorno o hardware → documentar y corregir el entorno sin modificar el producto innecesariamente.
   - D. Contradicción o insuficiencia de la especificación → detener solo el cambio conflictivo y solicitar una decisión del propietario.

Si no hay evidencia suficiente para determinar la causa, agregar diagnóstico
acotado. No realizar modificaciones especulativas.

### Propuestas de cambios arquitectónicos

Para modificar un contrato, presentar primero una propuesta al propietario con:
contrato afectado, comportamiento actual, problema detectado, evidencia disponible,
cambio propuesto, alternativas y consecuencias funcionales, técnicas y de seguridad.
No implementar la propuesta hasta recibir autorización explícita. Una instrucción
genérica (corregir los tests, revisar el firmware, solucionar errores, optimizar el
código) no autoriza modificar contratos.

### Verificación antes de entregar cambios

- Revisar el diff completo e identificar los contratos afectados.
- Confirmar que los contratos existentes se preservan.
- Informar cualquier cambio de comportamiento observable.
- Informar cualquier test eliminado, modificado o con tolerancia cambiada, indicando la justificación.
- Distinguir correcciones de implementación de modificaciones funcionales.
- Informar los fallos que permanecen pendientes.

Si existe una modificación no autorizada de un contrato, corregirla antes de
entregar el resultado. Es preferible entregar tests fallidos correctamente
diagnosticados que todos los tests aprobados con requisitos de producto alterados.

### Mantenimiento del documento maestro

- Consultar `docs/PRODUCT_AND_ARCHITECTURE.md` antes de modificar funcionalidades.
- Toda nueva decisión de producto o arquitectura aprobada debe incorporarse al capítulo correspondiente del documento maestro.
- Los informes temporales no sustituyen al documento maestro.
- Al consolidar y eliminar informes temporales, preservar previamente las decisiones permanentes.
- No modificar contratos para justificar cambios de código.
- No cambiar decisiones normativas sin autorización explícita.
- No moficar /docs/reference/TMC.md ni MOTOR*.md ya que son especificaciones tecnicas de hardware.
 
## Reglas de testing — preservacion de HOME (seguridad mecanica)

La referencia HOME es una condicion de seguridad mecanica del sistema. La suite
CDC (test/proto) debe preservarla obligatoriamente:

- Ningun test, fixture, helper o mecanismo de recuperacion puede redefinir HOME
  automaticamente (`limits set_home` / `motors_set_current_as_home`).
- El origen establecido por el usuario antes de ejecutar la suite debe permanecer
  intacto durante toda la ejecucion.
- Prohibido usar `set_home` para corregir desviaciones, limpiar `position_uncertain`
  o facilitar la preparacion de escenarios.
- `action home` se usa exclusivamente para regresar al origen existente.
- Si se pierde la certeza de posicion (`position_uncertain` true, o un retorno al
  origen que no confirma reposo), abortar la suite completa. No intentar
  recuperarla redefiniendo HOME.
- Si falla una operacion de retorno al origen, detener la ejecucion de las pruebas
  que impliquen movimiento.
- Las pruebas especificas de redefinicion de HOME pertenecen a la suite host
  (test/host). Excluirlas de la suite CDC ordinaria sobre monturas reales.
- Ninguna fixture de cleanup puede modificar el sistema de referencia.

Cualquier violacion de estas reglas se trata como defecto critico de seguridad.

## Regla de testing — validacion incremental (ejecucion del agente)

Esta restriccion incremental aplica **solo al firmware C**. Para el **gateway Go**
(`~/Dev/mount_panel`) la validacion completa sin hardware esta autorizada durante la
implementacion: `go build ./...`, `go vet ./...`, `go test ./...`, `go test -race ./...`
(y `node --test` cuando haya cambios de frontend), ejecutados cuando corresponda tras la
implementacion y antes de la entrega del checkpoint, sin repetir suites cuyas fuentes no
cambiaron. Ver `docs/VALIDATION.md`.

Durante la implementacion y las correcciones de revision del firmware, el agente compila solo los
componentes afectados y ejecuta unicamente las pruebas directamente relevantes al cambio y sus
dependencias, usando **H300** como perfil por defecto; los perfiles adicionales solo se
ejecutan cuando el cambio afecta su configuracion mecanica o su comportamiento dependiente del
perfil. El agente **no** ejecuta `make -C test/host test-all`, la suite completa de regresion
ni la validacion multi-perfil, ni repite pruebas de protocolo no afectadas, y reporta los
comandos exactos y sus resultados, distinguiendo validacion enfocada de validacion completa de
regresion. El **propietario** ejecuta las suites completas de regresion en la aceptacion de cada
checkpoint y en la integracion final. Ver `docs/VALIDATION.md`.

### MA10 — restriccion de validacion obligatoria (intermedia)

Durante los checkpoints intermedios de MA10 (CP1–CP6) **queda prohibido** para el agente ejecutar
la suite host completa (`python3 -m unittest discover`), los targets que impliquen la suite completa,
o el descubrimiento de tests sin restriccion — en H300 o en cualquier otro perfil. Solo se permite:
compilar el codigo afectado; ejecutar tests individuales o modulos **directamente** afectados por el
cambio; ejecutar regresiones especificas que reproduzcan un defecto demostrado; y validar perfiles
adicionales solo cuando el cambio sea dependiente del perfil. No se repiten tests independientes del
perfil entre perfiles, ni se re-ejecutan tests ya exitosos tras cambios no relacionados. La **regresion
completa queda diferida a CP7** y requiere autorizacion expresa del propietario; completar un
checkpoint no autoriza una campana de regresion. Antes de ejecutar, identificar el conjunto minimo de
tests y usar los mecanismos de seleccion enfocados del runner; si la ejecucion enfocada no es posible
con el tooling existente, reportar la limitacion en lugar de lanzar la suite completa. Esta restriccion
prevalece sobre cualquier instruccion anterior que dispare una regresion completa durante los
checkpoints intermedios de MA10.

## Convenciones de Codigo

- **Lenguaje**: C (no C++)
- **snake_case** para funciones y variables
- **UPPER_CASE** para macros y defines
- **Headers**: `#pragma once`, includes organizados: primeros los propios del modulo, luego librerias del framework
- **Logging**: usar `ESP_LOGI()`, `ESP_LOGW()`, `ESP_LOGE()` con tag estatico por archivo
- **Resultados entre capas**: usar los tipos `MotorResultCode` y `MountResult` definidos en el proyecto

## Comentarios y documentación

- El codigo es la unica fuente de verdad de los valores de configuracion.
- No duplicar valores configurables en comentarios ni documentacion. Al referirse a un parametro configurable, usar el nombre real del campo, variable, macro o constante en lugar de su valor (ej. `mount_profile.gear_ratio`, `mount_profile.canonical_microsteps`, `mount_profile.max_slew_dps`).
- Los comentarios explican el caso de uso, la intencion, la razon, las restricciones o el comportamiento no evidente; nunca repiten lo que el codigo ya expresa.
- Preferir nombres descriptivos de funciones y variables antes que comentarios explicativos.
- Mantener los comentarios concisos y tecnicamente relevantes.
- Preservar los comentarios que expliquen invariantes de concurrencia, orden de adquisicion de locks, restricciones de hardware, convenciones matematicas, requisitos de seguridad y orden de ejecucion no evidente.
- No incluir historial de desarrollo, referencias a defectos resueltos ni explicaciones de implementaciones anteriores; Git conserva ese historial.
- No documentar supuestos sobre una montura especifica cuando el comportamiento depende de su perfil o de sus capacidades.
- Un cambio de configuracion no debe requerir actualizar comentarios ni documentacion no relacionados.
- Los valores numericos pueden aparecer cuando representen propiedades matematicas intrinsecas, especificaciones externas o ejemplos con sentido, no configuracion interna duplicada.
- Todos los informes de auditoría, implementación y validación deben guardarse en archivos descriptivos dentro de docs/. Conservarlos mientras la etapa esté abierta. Al cerrar la etapa, consolidar las decisiones relevantes en la documentación definitiva y eliminar los informes temporales cuando se solicite.

### Revision obligatoria antes de completar una tarea

Antes de entregar cualquier modificacion de codigo:

- Revisar los comentarios nuevos o modificados y eliminar las explicaciones redundantes.
- Verificar que los valores configurables se referencien por simbolo y no se dupliquen numericamente.
- Verificar que los comentarios sigan siendo validos si cambian los parametros del perfil.
- Asegurar que la documentacion describa el contrato actual y no el historial de implementacion.
- Revisar la documentacion de README.md y de docs/PRODUCT_AND_ARCHITECTURE.md, asegurar consistencia de la documentacion con los cambios.

Estas reglas aplican a codigo de produccion, tests, headers, scripts, archivos de build y documentacion tecnica.

Las violaciones de esta politica se tratan como defectos en la revision de codigo, no como preferencias de estilo.

## Relaciones entre modulos (dependencias)

- usb_cdc depende de TinyUSB (componente gestionado `espressif/esp_tinyusb`)
- proto depende de usb_cdc (transporte) y de mount/motors (estado y comandos)
- Motors depende de tmc (microsteps y probe de energia) y controla GPIOs DIR y GPTimer para STEP
- tmc depende de config (pines/registros) y del driver UART de ESP-IDF
