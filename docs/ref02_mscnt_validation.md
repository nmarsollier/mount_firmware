# REF02 — Validación experimental de MSCNT (cambios de MRES)

**Estado:** preparado, pendiente de ejecución física sobre Monturita.
**Fecha:** 1 de diciembre de 2026.
**Carácter:** instrumentación temporal (`CONFIG_MSCNT_PROBE`, `probe_mscnt`),
**deshabilitada por defecto**. Retirar tras decidir la estrategia de conservación
de posición eléctrica.

## 1. Objetivo

Determinar de forma inequívoca, a partir de logs, el comportamiento del contador
eléctrico `MSCNT` del TMC2209 al cambiar la resolución física (`MRES`), para poder
decidir si la compensación de posición eléctrica es contable y segura.

La política de cambios dinámicos de MRES **no se considera terminada ni segura**
hasta resolver esta validación. La posición canónica **no** se corrige hoy por
hipótesis: solo se observa.

## 2. Preguntas a responder

1. Sentido de incremento de `MSCNT` respecto de la dirección canónica de cada eje,
   para pasos **positivos y negativos**.
2. Comportamiento al **aumentar** y al **reducir** MRES.
3. Si `MSCNT` cambia **inmediatamente** al escribir MRES, o recién con el
   **siguiente STEP** (o si se estabiliza diferido, sin STEP).
4. Efecto de MicroPlyer (`INTPOL`) sobre las lecturas.
5. Comportamiento al cruzar el cero eléctrico (contador circular 0..1023).
6. Existencia de desplazamientos **impares** en unidades canónicas de 256, y si la
   retícula eléctrica lleva **offset** respecto de los múltiplos de 256/MRES.

## 3. Hipótesis de partida (datasheet TMC2209 rev 1.09, §13.2 y registro MSCNT)

- `MSCNT` (0x6A) es un contador de **solo lectura**, 10 bits (0..1023), que indexa
  la tabla senoidal eléctrica. CUR_B usa un offset de 256.
- Cada pulso STEP incrementa/decrementa `MSCNT` en `256 / MRES` posiciones, según
  `DIR`. Con canonical = 256, **1 unidad canónica = 1 posición MSCNT**.
- Al cambiar resolución, el driver **recalcula el paso válido más cercano** de la
  nueva retícula. No se dice que `MSCNT` se ponga a cero.
- Esperado: refinar no mueve `MSCNT`; engrosar ajusta al múltiplo más cercano de la
  retícula gruesa.

**Estas son hipótesis, no hechos verificados.** La finalidad del experimento es
precisamente comprobarlas: **no** se asume que refinar no produce desplazamiento,
que todos los deltas son pares, ni que la retícula carece de offset. No se ha
incorporado ninguna compensación basada en ellas.

## 4. Instrumentación temporal (deshabilitada por defecto)

- `main/motors/motors_mscnt_probe.c`
  - `motors_mscnt_probe_set_mres(m)` → `motors_microsteps_apply(m)`, con el mismo
    **preludio de seguridad** que el STEP: control lock, estado READY, ausencia de
    ERROR, reposo matemático/eléctrico de ambos ejes y admisión abierta (no STOP ni
    operación activa). El MRES se valida contra el conjunto permitido antes de
    estrecharlo a `uint16_t`.
  - `motors_mscnt_probe_step(axis, dir)` → **un pulso físico exacto** (`dir` ±1)
    usando el generador existente, con las garantías de producción: rechaza si hay
    ERROR, si el estado no es READY o si hay trayectoria/pulso activo; exige
    resolución verificada antes de calcular el quantum (sin división por cero);
    confirma reposo eléctrico y verifica que el desplazamiento ejecutado es
    exactamente un quantum.
- `main/proto/proto_mscnt_probe.c` — acción temporal `probe_mscnt`:
  - `read` → `{mres, intpol_ra, intpol_dec, mscnt_ra, mscnt_dec, ra_steps, dec_steps}`.
  - `set_mres <mres>` → aplica vía producción, devuelve `mres` **verificado** y
    MSCNT/INTPOL antes/después.
  - `step <axis> <dir>` → un pulso y lectura posterior.
  - **Toda** lectura UART se verifica; un fallo aborta (`ok:false`), nunca produce
    un MSCNT cero ficticio.
- `main/tmc/tmc_get_intpol.c` → `tmc2209_get_intpol(axis, bool*)` (CHOPCONF.INTPOL).
- `test/proto/probe_mscnt.py` — driver que orquesta las transiciones, verifica las
  resoluciones efectivas y registra el log.

## 5. Ejecución (Monturita)

```sh
# 1. Habilitar el probe SOLO para esta compilación experimental
#    (CONFIG_MSCNT_PROBE está deshabilitado por defecto):
cd ~/Dev/mount_firmware
source ~/.espressif/v6.0.1/esp-idf/export.sh
# vía sdkconfig (transitorio):
echo "CONFIG_MSCNT_PROBE=y" >> sdkconfig   # (o: idf.py menuconfig → mount_firmware)
MOUNT_PROFILE=monturita idf.py -B build/monturita build

# 2. Flashear (montura sin carga peligrosa, supervisada, lejos de los límites).
idf.py -B build/monturita -p /dev/cu.usbserial-XXXX flash

# 3. Ejecutar el experimento para ambos ejes.
cd test/proto
python3 probe_mscnt.py --axis ra
python3 probe_mscnt.py --axis dec

# 4. Al terminar, retirar el probe de la compilación de producción.
#    (quitar CONFIG_MSCNT_PROBE del sdkconfig / desmarcarlo en menuconfig).
```

El driver prueba, para ambos ejes: el **sentido** (pasos +1 y −1 a MRES 128, con
verificación de coherencia); las transiciones **128→4, 4→128, 128→64, 64→128**
desde posiciones eléctricas variadas (offsets 0..4) con pasos **+1 y −1**,
registrando MSCNT antes del cambio (estabilizado y comparado con la lectura previa
de `set_mres`), inmediato tras el cambio, estabilizado sin STEP, tras el siguiente
STEP y estabilizado tras el STEP; y un tramo de **cruce de cero** a MRES 4. Al
final imprime la advertencia de que la referencia mecánica pudo cambiar.

## 6. Resultados esperados y criterio de decisión

- **Sentido:** un paso canónico +1 produce un delta `MSCNT` de signo constante por
  eje; −1 produce el opuesto. El driver determina `axis_sign` verificando que los
  deltas +1 y −1 son coherentes (igual magnitud, signo opuesto) y **aborta** si no
  puede determinarlo de forma inequívoca. Registrar por eje.
- **Inmediatez/estabilización:** comparar `m_before`, `m_afterMRES`, `m_settled`
  (sin STEP), `m_afterSTEP` y `m_settledAfter`. Si el cambio es inmediato,
  `m_before → m_afterMRES` difiere; si es diferido, cambia recién en
  `m_afterSTEP`/`m_settledAfter` — y entonces **no** debe contabilizarse dos veces.
- **Delta del STEP y residual:** el desplazamiento canónico ejecutado debe ser
  exactamente el quantum (`exec_delta == axis_sign × direction × 256/B`). El delta
  eléctrico del STEP se compara con `expected_delta = axis_sign × direction × quantum`
  y se calcula el residual `step_delta − expected_delta`, tanto con la lectura
  inmediata como con la **estabilizada** posterior al STEP; un residual no nulo es
  señal de un ajuste diferido de resolución.
- **Paridad/offset:** registrar si los deltas son pares o impares y si la retícula
  lleva offset; no asumirlo.
- **Cero eléctrico:** el tramo a MRES 4 debe mostrar el contador envolviendo en
  0/1023, coherente con `motors_mscnt_signed_delta` (rango −512..512, 512→+512).

Si algún resultado contradice las hipótesis de §3, **no** incorporar compensación:
documentar el hallazgo y resolver la estrategia antes de declarar terminada la
política de MRES dinámico.

## 7. Seguridad y advertencia final

- `CONFIG_MSCNT_PROBE` está **deshabilitado por defecto**; no queda habilitado en
  las compilaciones normales de producción.
- El experimento **no** ejecuta HOME automáticamente: las transiciones MRES aún no
  compensadas **pueden haber alterado la posición mecánica de referencia**. Al
  terminar, avisar al operador y re-establecer la referencia solo con su
  autorización explícita.

## 8. Retirada

Tras la validación, eliminar: `main/Kconfig.projbuild`, `main/motors/motors_mscnt_probe.c`,
`main/proto/proto_mscnt_probe.c`, las declaraciones y el despacho en `motors.h` /
`proto_internal.h` / `proto_action.c`, `test/proto/probe_mscnt.py`, y las entradas de
`main/CMakeLists.txt`. Conservar `tmc2209_get_mscnt`, `tmc2209_get_intpol` y
`motors_mscnt_signed_delta` (lógica de producción).
