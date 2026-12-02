# mount_firmware — Montura ecuatorial con harmonic drives

Montura ecuatorial para astrofotografía controlada por un ESP32-S3 sobre un
protocolo serial **USB CDC-ACM**. Una app de escritorio (Go) traduce ese protocolo
a Alpaca/ASCOM para N.I.N.A. y PHD2.

## Hardware

- **Placa**: ESP32-S3 44 pines (16 MB flash, 8 MB PSRAM octal).
- **Drivers**: 2× TMC2209 por eje, configurados por **UART single-wire**
  (TX por resistor 1 kΩ, RX directo a PDN_UART), con microstepping **dinámico**.
- **Motores**: 2× Nema 17 de 1,8°.
- **Harmonic drives**: reducción 100:1 + poleas GT2 3:1 (20T→60T) = **300:1** en ambos ejes.
- **Alimentación**: motores a 12 V (VM de los TMC2209); la placa vía LM2596 (12 V→5,5 V).
- **LED** (GPIO 5, PWM): tenue en reposo, brillante en slew, respiración en error.
- **Buzzer** activo (GPIO 4): beeps de arranque y de inicio/fin de goto/move-axis.

### Pinout (NRM-HA)

| GPIO | Función        | Notas                                   |
|------|----------------|-----------------------------------------|
| 10   | STEP-RA        | Pulso STEP eje ascensión recta           |
| 9    | DIR-RA         | Dirección eje ascensión recta            |
| 15   | STEP-DEC       | Pulso STEP eje declinación               |
| 7    | DIR-DEC        | Dirección eje declinación                |
| 12   | TMC RA TX      | UART1 TX → 1 kΩ → PDN_UART del TMC de RA |
| 13   | TMC RA RX      | UART1 RX directo a PDN_UART del TMC de RA|
| 17   | TMC DEC TX     | UART2 TX → 1 kΩ → PDN_UART del TMC de DEC|
| 18   | TMC DEC RX     | UART2 RX directo a PDN_UART del TMC de DEC|
| 5    | LED externo    | PWM, indicador de estado                |
| 4    | BUZZER         | Buzzer activo (HIGH = beep)             |

Los STEP/DIR van directos a los TMC2209 (lógica 3,3 V, sin level-shifting). El pin
ENABLE no se conecta (habilitado por defecto); DIAG/INDEX no se usan en esta revisión.

## Arquitectura

```
App de escritorio Go (Alpaca/UI) → USB CDC-ACM → Proto → Mount → Motors → STEP/DIR (GPTimer)
```

| Módulo | Responsabilidad |
|---|---|
| `usb_cdc` | Transporte CDC-ACM (TinyUSB): init, task RX, TX. |
| `proto` | Protocolo serial: framing, dispatch, handlers por familia, sesión (`boot_id`, `config_rev`, idempotencia). |
| `mount` | Orquestación lógica: estado, coordenadas, settings, geometría. |
| `motors` | Control de movimiento de alto nivel y ejecución: DIR por GPIO, STEP por GPTimer, microstepping dinámico, gating de energía. |
| `tmc` | Driver TMC2209 por UART single-wire: init, probe, reinit, cambio de microsteps con verificación. |
| `motion` | Conversión de unidades (grados ↔ pasos canónicos) y rampa de slew. |
| `geometry` | Geometría de montura (alemana / horquilla). |
| `profiles` | Perfiles de montura (datos mecánicos, pines, techos). |
| `runtime` | Secuencia de inicialización y ciclo de vida. |
| `led` / `buzzer` | Indicadores de estado y eventos. |
| `utils` | Utilidades transversales (parser, validación). |

El generador de movimiento (GPTimer) y la matemática de trayectorias se describen en
[`docs/ref02_microstepping_report.md`](docs/ref02_microstepping_report.md). El
protocolo serial en [`main/proto/README.md`](main/proto/README.md). Las pruebas en
[`test/README.md`](test/README.md). El roadmap en
[`docs/satelital_tracking/Plan_Global_Mount_Firmware.md`](docs/satelital_tracking/Plan_Global_Mount_Firmware.md).

## Perfiles

Una única base de código compila **tres perfiles**, seleccionados por la variable
obligatoria `MOUNT_PROFILE`:

| Perfil | Geometría | Reducción | Uso |
|---|---|---|---|
| `nrm_ha` | Alemana (flip de meridiano) | 300:1 | Producción |
| `bft` | Horquilla (sin flip) | 500:1 | Producción |
| `monturita` | Alemana (coarse) | 4:1 | Banco de desarrollo |

Cada perfil tiene su propio directorio de build (`build/<perfil>`).

## Build, flash y pruebas

```sh
source ~/.espressif/v6.0.1/esp-idf/export.sh

# Build (perfil)
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha build
idf.py -B build/bft    -D MOUNT_PROFILE=bft    build
idf.py -B build/monturita -D MOUNT_PROFILE=monturita build

# Flash (reemplaza el perfil anterior)
idf.py -B build/nrm_ha -D MOUNT_PROFILE=nrm_ha -p PORT flash
```

El puerto de flash es el USB-Serial-JTAG o el puente CH343; el puerto del protocolo
CDC-ACM es un `usbmodem` **distinto**. El flash no necesita el riel de 12 V (solo el
movimiento lo necesita).

Pruebas (ver [`test/README.md`](test/README.md)):

```sh
make -C test test-host    # harness host (sin hardware)
make -C test test-cdc     # suite serial (mover real, requiere 12 V)
```

## Convenciones

- Lenguaje **C** (no C++), `snake_case`; macros en `UPPER_CASE`.
- Un `.c` por caso de uso por módulo; `modulo.h` (API pública) e `modulo_internal.h` (API interna).
- Las funciones públicas llevan el prefijo del módulo.
- El código es la **fuente de verdad**; los informes históricos no prevalecen sobre él.
