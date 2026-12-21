# Proyecto mount_firmware

## Definición del proyecto

- logica para manejar montura ecuatorial con harmonic drives para astrofotografía
- Monturas H300 con harmonic drives de reducción 100:1 y poleas GT2 9mm 3:1 (20T→60T) reducción 300:1 en ambos ejes
- Montura BFT con harmonic de reducción 100:1 y poleas GT2 9mm 5:1 (20T-100T), reducción 500:1 en ambos ejes
- Montura Monturita con poleas GT2 reducción total 4:1
- Utiliza una placa ESP32-S3 44 pines
- Utiliza 2 motores Nema 17 controlados por drivers TMC2209 (microstepping dinámico: la resolución se selecciona por la
  velocidad máxima prevista de cada trayectoria/sesión)
- Los motores se alimentan directo de fuente 12V (VM de los TMC2209); la placa ESP32-S3 se alimenta exclusivamente por
  USB (5V)

## Reglas

- Respetar principios: DRY - YAGNI - KISS, en código, documentación, y herramientas adicionales.
- **Consistencia arquitectónica:** la consistencia arquitectónica prevalece sobre la conveniencia de implementación
  local.
- Las inconsistencias existentes no deben tratarse
  como precedentes arquitectónicos válidos.
- Respetar la arquitectura canónica e informar las
  desviaciones en lugar de perpetuarlas.
- Nunca hacer commit o push a github sin solicitud explicita
- Nunca ejecutar suite de tests completas sin solicitud explícita.
- Solo se permite ejecutar tests unitarios relacionados directamente sobre código modificado
- Interpretar coodigo fuente actualizadora como unica fuente de verdad.
- El código fuente es la unica referencia válida para entender detalles de implementación
- La documentación en /doc. es la referencia sobre arquitectura, capacidades y diseño
- Cualquier ambigüedad entre documentación y código, se debe consultar, nunca asumir una de las dos como válida
- Antes de cualquier cambio leer el estado actual del archivo a modificar
- Proyecto programado en C funcional
- modulos separados por dominio, cada dominio en una carpeta dentro de `main/`
- Cada dominio expone exactamente un header público y a lo sumo un header interno compartido:
    - `dominio.h` — API pública (funciones que otros modulos pueden llamar)
    - `dominio_internal.h` — API interna (funciones compartidas solo entre archivos del mismo módulo)
      Sin headers específicos de feature, sin headers internos vacíos y sin dependencias entre
      headers privados de paquetes distintos. Los helpers locales de una unidad de traducción
      permanecen `static`.
- Un archivo `.c` por caso de uso dentro de cada módulo
- Las funciones públicas comienzan con el nombre del módulo, seguido de `_`
- Las variables de estado de un módulo nunca se acceden directamente desde afuera. Solo a traves de funciones públicas
  del módulo
- El código, comentarios y documentación dentro del proyecto se escriben en **siempre en inglés**
- Todo contenido específico del proyecto, que se mantenga en el repositorio, en otro idioma que no sea inglés traducirse
  al ingles.
- Los tags de comentarios deben definirse como constante y su valor es el mismo nombre del archivo en mayúsculas y sin
  la extension del archivo `.c`
- Los tests verifican el producto definido; no redefinen el producto para que pasen.
- Ante un test fallido nunca se modifica una decisión funcional o arquitectónica ya aprobada sin autorización explícita
  del propietario.

## Proyecto hermano (gateway Go)

- Ubicación **`~/Dev/mount_panel`** — gateway Go (módulo `github.com/nmarsollier/mount_panel`).
- Documentación en su `README.md` y `CLAUDE.md`.
- Es una app de UI y exposision de Alpaca
- Se cominica con este firmware usando CDC-ACM
- Los análisis, diseños y registros específicos del gateway viven en su propio repo (`~/Dev/mount_panel/docs/`)
- La documentación cross-componente, el roadmap, el producto/arquitectura, los ADRs y las especificaciones de
  protocolo — vive en `mount_firmware/docs/`.
- Al crear o mover documentación, ubicarla según el componente que la posee, independientemente del directorio de
  trabajo actual.

## Documentación definitiva

- `README.md` — Información general del proyecto, Configuración del entorno, compilación y ejecución.
- `docs/README.md` — navegación y responsabilidades de directorios.
- `docs/WORKFLOW.md` — metodología de desarrollo compartida (canónica).
- `docs/DEVELOPMENT.md` — procedimientos de build/flash/test del firmware.
- `docs/VALIDATION.md` — resumen de validación.
- `mount_panel/docs/PRODUCT_AND_ARCHITECTURE.md` - Producto, dominio y arquitectura (documento maestro, normativo y
  obligatorio)
- `mount_panel/docs/ROADMAP.md` - Roadmap global
- `mount_panel/docs/adr/` - Architecture Decision Records
- `docs/specifications/` — especificaciones normativas
- `docs/audit/` — auditoría histórica
- `docs/analysis/` — investigaciones activas
- `docs/reference/` — Documentación de hardware
- `test/README.md` — suites de pruebas (host y CDC) y perfiles.

- El código actual es la fuente de verdad sobre el comportamiento implementado; los informes históricos no prevalecen
  sobre él.
- No se requiere consistencia del codigo actual con los informes históricos, o auditorias previas.
- Inconsistencias entre código y documentación deben ser analizados por el owner, nunca asumir uno de los 2 como verdad
  absoluta

## Flashing policy

- Unless is explicit call, never flash
- The operator is responsible for connecting the intended ESP32 and selecting the firmware to flash; only one ESP32 is
  connected during flashing.
- Flashing tools must flash the selected firmware directly onto the connected ESP32. They must never validate the
  existing firmware content.
- Here it affects the flash workflow (`idf.py flash` via `make flash`, with the flash port auto-detected by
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

## Detalle técnico

- Harmonic Drive de reducción 100:1 (https://www.ebay.com/itm/286960016334)
- Motores Nema 17 de 1.8° o 0.9° dependiendo de la montura, controlados por drivers TMC2209 (StealthChop/SpreadCycle)
- Los driver’s seat configuran por UART single-wire (TX por resistor 1kΩ, RX directo a PDN_UART)
- Reducción total 300:1, 500:1 y 4:1
- Documentación de referencia del TMC2209: ver `docs/reference/TMC.md` (datasheet rev 1.09)
- Corrientes IRUN/IHOLD en el perfil de las monturas
- TMC2209 Alimentado por VM (12V), logica VCC_IO 3.3V (sin level shifting)
- TMC2209 STEP/DIR directos desde GPIO (3.3V CMOS, flanco ascendente en STEP)
- TMC2209 Sin pin ENABLE (habilitado por defecto) ni ALARM conectados
- Detección de energía: los drivers quedan mudos sin VM → `tmc2209_probe()` (lee DRV_STATUS)

## Placa ESP32-S3
- 

- **Modelo**: ESP32-S3 44 pines
- https://www.amazon.com/dp/B0F5QCK6X5
- **SoC**: ESP32-S3 (Xtensa 32-bit LX7, doble nucleo)
- **Chip USB-Serial**: Bridge QinHeng CH343 (VID 0x1A86) cableado a UART0 — flasheo + monitor; el protocolo CDC-ACM
  vapor el USB nativo del SoC (VID 0x303A, /dev/cu.usbmodem*)
- **Flash**: 16 MB
- **PSRAM**: 8 MB (octal)
- **CPU**: Tensilica X tensa 32-bit LX7, doble nucleo, hasta 240 MHz
- **Alimentación**: 5V via USB (exclusivamente; los 12V alimentan solo el VM de los motores)
- **logica I/O**: 3.3V (no tolera 5V, LED y buzzer directos a GPIO 5 y 4)
- **GPIO digitales**: 45 (configurables)
- **ADC**: 2 conversores SAR ADC de 12 bits, hasta 20 canales
- **UART**: 3 controladores UART
- **I2C**: 2 controladores I2C
- **SPI**: 4 controladores SPI
- **PWM**: 8 canales LEDC independientes
- **USB**: USB OTG 1.1 (nativo, sin chip externo)

### Pinout

| GPIO | Funcion     | Notas                                               |
|------|-------------|-----------------------------------------------------|
| 10   | STEP- RA    | Pulso STEP eje ascension recta (directo al TMC2209) |
| 9    | DIR- RA     | Direccion eje ascension recta (directo al TMC2209)  |
| 15   | STEP- DEC   | Pulso STEP eje declinacion (directo al TMC2209)     |
| 7    | DIR- DEC    | Direccion eje declinacion (directo al TMC2209)      |
| 12   | TMC RA TX   | UART1 TX → 1kΩ → PDN_UART del TMC de RA             |
| 13   | TMC RA RX   | UART1 RX directo a PDN_UART del TMC de RA           |
| 17   | TMC DEC TX  | UART2 TX → 1kΩ → PDN_UART del TMC de DEC            |
| 18   | TMC DEC RX  | UART2 RX directo a PDN_UART del TMC de DEC          |
| 5    | LED externo | LEDC PWM, indicador de estado (directo a GPIO)      |
| 4    | BUZZER      | Buzzer activo (directo a GPIO, HIGH=beep)           |

### Pines con restricciones (NO USAR)

| GPIO | Restriccion                                                             |
|------|-------------------------------------------------------------------------|
| 0    | Boot: LOW en reset = modo flash (ROM boot)                              |
| 3    | Strapping JTAG (LOW al boot)                                            |
| 43   | UART0 TX, consola debug (USB-Serial nativo)                             |
| 44   | UART0 RX, consola debug (USB-Serial nativo)                             |
| 45   | Strapping (VDD_SPI voltage)                                             |
| 46   | Strapping: modo de arranque (con GPIO0). GPIO46=1 + GPIO0=0 es invalido |

## Arquitectura

- **usb_cdc** (`main/usb_cdc/`) — Transporte USB CDC-ACM via TinyUSB: init, RX task, TX.
- **proto** (`main/proto/`) — Protocolo serial: framing, dispatch, handlers por familia, sesión.
- **Mount** (`main/mount/`) — Orquestación logica del montaje: estado, coordenadas, sincronización.
- **Runtime** (`main/runtime/`) — Inicialización y ciclo de vida del sistema.
- **Motors** (`main/motors/`) — Control de motores de alto nivel y ejecución hardware: GPIO DIR, GPTimer para STEP,
  microstepping dinámico y gating de energía.
- **TMC** (`main/tmc/`) — Driver TMC2209 por UART single-wire: init, probe, reinit y cambio de microsteps con
  verificación.
- **Motion** (`main/motion/`) — Conversión de unidades (grados ↔ pasos canónicos) y rampa de slew.
- **Geometry** (`main/geometry/`) — Geometría de montura (alemana / horquilla).
- **Profiles** (`main/profiles/`) — Perfiles de montura (datos mecánicos, pines, techos).
- **LED** (`main/led/`) — Control PWM del LED externo en GPIO 5. Estados: tenue (normal), brillante (slewing),
  respiración (error).
- **Buzzer** (`main/buzzer/`) — Buzzer activo de eventos en GPIO 4 (directo a GPIO, HIGH=beep). Beeps de arranque,
  inicio y fin de goto/move axis.
- **Utils** (`main/utils/`) — Utilidades transversales (parser, validación).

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
- No modificar parámetros físicos, velocidades, aceleraciones, límites o políticas de seguridad para conseguir que una
  prueba pase.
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
    - D. Contradicción o insuficiencia de la especificación → detener solo el cambio conflictivo y solicitar una
      decisión del propietario.

Si no hay evidencia suficiente para determinar la causa, agregar diagnóstico acotado. No realizar modificaciones
especulativas.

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
- Si existe una modificación no autorizada de un contrato, corregirla antes de entregar el resultado.
- Es preferible entregar tests fallidos correctamente diagnosticados que todos los tests aprobados con requisitos de
  producto alterados.

### Mantenimiento del documento maestro

- Consultar consistencia con `docs/PRODUCT_AND_ARCHITECTURE.md` antes de modificar funcionalidades.
- Toda nueva decisión de producto o arquitectura aprobada debe incorporarse al capítulo correspondiente del documento
  maestro.
- Los informes temporales no sustituyen al documento maestro.
- Al consolidar y eliminar informes temporales, preservar previamente las decisiones permanentes.
- No modificar contratos para justificar cambios de código.
- No cambiar decisiones normativas sin autorización explícita.
- No modificar contenidos en /docs/reference/ ya que son especificaciones técnicas de hardware.
- No modificar información histórica, auditorias, ni análisis previos de referencias
- Mantener información no histórica actualizada

## Reglas de testing — preservación de HOME (seguridad mecánica)

La referencia HOME es una condición de seguridad mecánica del sistema. La suite
CDC (test/proto) debe preservarla obligatoriamente:

- Ningún test, fixture, helper o mecanismo de recuperación puede redefinir HOME
  automáticamente (`limits set_home` / `motors_set_current_as_home`).
- El origen establecido por el usuario antes de ejecutar la suite debe permanecer
  intacto durante toda la ejecución.
- Prohibido usar `set_home` para corregir desviaciones, limpiar `position_uncertain`
  o facilitar la preparación de escenarios.
- `action home` se usa exclusivamente para regresar al origen existente.
- Si se pierde la certeza de posición (`position_uncertain` true, o un retorno al
  origen que no confirma reposo), abortar la suite completa. No intentar
  recuperarla redefiniendo HOME.
- Si falla una operacion de retorno al origen, detener la ejecución de las pruebas
  que impliquen movimiento.
- Las pruebas especificas de redefinición de HOME pertenecen a la suite host
  (test/host). Excluirlas de la suite CDC ordinaria sobre monturas reales.
- Ninguna fixture de cleanup puede modificar el sistema de referencia.

Cualquier violación de estas reglas se trata como defecto crítico de seguridad.

## Regla de testing — validación incremental (ejecución del agente)

- Durante la implementación y las correcciones de revision del firmware, el agente compila solo los componentes
  afectados y ejecuta únicamente las pruebas directamente relevantes al cambio y sus dependencias, usando **H300** como
  perfil por defecto; los perfiles adicionales solo se ejecutan cuando el cambio afecta su configuración mecánica o su
  comportamiento dependiente del perfil.
- El agente **no** ejecuta `make -C test/host test-all`, la suite completa de regresión ni la validación multi-perfil,
  ni repite pruebas de protocolo no afectadas, y reporta los comandos exactos y sus resultados, distinguiendo validación
  enfocada de validación completa de regresión.
- El **propietario** ejecuta las suites completas de regresión en la aceptación de cada checkpoint y en la integración
  final. Ver `docs/VALIDATION.md`.
- El agente no ejecuta la suite host completa (`python3 -m unittest discover`), ejecutar regresiones específicas que
  reproduzcan un defecto demostrado; y validar perfiles adicionales solo cuando el cambio sea dependiente del perfil. No
  se repiten tests independientes del perfil entre perfiles, ni se re-ejecutan tests ya exitosos tras cambios no
  relacionados
- Solo se permite: compilar el código afectado; ejecutar tests individuales o modulos **directamente** afectados por el

## Convenciones de Código

- **Lenguaje**: C (no C++)
- **snake_case** para funciones y variables
- **UPPER_CASE** para macros y defines
- **Headers**: `#pragma once`, includes organizados: primeros los propios del módulo, luego librerias del framework
- **Logging**: usar `ESP_LOGI()`, `ESP_LOGW()`, `ESP_LOGE()` con tag estático por archivo
- **Resultados entre capas**: usar los tipos `MotorResultCode` y `MountResult` definidos en el proyecto

## Comentarios y documentación

- El código es la unica fuente de verdad de los valores de configuración.
- No duplicar valores configurables en comentarios ni documentación. Al referirse a un parametro configurable, usar el
  nombre real del campo, variable, macro o constante en lugar de su valor (ej. `mount_profile.gear_ratio`,
  `mount_profile.canonical_microsteps`, `mount_profile.max_slew_dps`).
- Los comentarios explican el caso de uso, la intencion, la razón, las restricciones o el comportamiento no evidente;
  nunca repiten lo que el código ya expresa.
- Preferir nombres descriptivos de funciones y variables antes que comentarios explicativos.
- Mantener los comentarios concisos y técnicamente relevantes.
- Preservar los comentarios que expliquen invariantes de concurrencia, orden de adquisición de locks, restricciones de
  hardware, convenciones matemáticas, requisitos de seguridad y orden de ejecución no evidente.
- No incluir historial de desarrollo, referencias a defectos resueltos ni explicaciones de implementaciones anteriores
- No documentar supuestos sobre una montura especifica cuando el comportamiento depende de su perfil o de sus
  capacidades.
- Un cambio de configuración no debe requerir actualizar comentarios ni documentación no relacionados.
- Los valores numéricos pueden aparecer cuando representen propiedades matemáticas intrínsecas, especificaciones
  externas o ejemplos con sentido, no configuración interna duplicada.
- Todos los informes de auditoría, implementación y validación deben guardarse en archivos descriptivos dentro de docs/.
  Conservarlos mientras la etapa esté abierta. Al cerrar la etapa, consolidar las decisiones relevantes en la
  documentación definitiva y eliminar los informes temporales cuando se solicite.

### Revision obligatoria antes de completar una tarea

Antes de entregar cualquier modificación de código:

- Revisar los comentarios nuevos o modificados y eliminar las explicaciones redundantes.
- Verificar que los valores configurables se referencien por símbolo y no se dupliquen numéricamente.
- Verificar que los comentarios sigan siendo validos si cambian los parámetros del perfil.
- Asegurar que la documentación describa el contrato actual y no el historial de implementación.
- Revisar la documentación de README.md y de docs/PRODUCT_AND_ARCHITECTURE.md, asegurar consistencia de la documentación
  con los cambios.

Estas reglas aplican a código de producción, tests, headers, scripts, archivos de build y documentación técnica.

Las violaciones de esta política se tratan como defectos en la revision de código, no como preferencias de estilo.

## Relaciones entre modulos (dependencias)

- usb_cdc depende de TinyUSB (componente gestionado `espressif/esp_tinyusb`)
- proto depende de usb_cdc (transporte) y de mount/motors (estado y comandos)
- Motors depende de tmc (microsteps y probe de energía) y controla GPIO DIR y GPTimer para STEP
- tmc depende de config (pines/registros) y del driver UART de ESP-IDF
