# Refactor experimental — Ejecutor unificado de movimiento

## 1. Estado

Propuesta arquitectónica pendiente de evaluación.

No constituye un compromiso de implementación ni reemplaza el plan de desarrollo actual.

Se realizará como un experimento en una rama independiente, una vez estabilizado el firmware y resueltos los problemas de posicionamiento físico.

Si el resultado simplifica el sistema y conserva o mejora su comportamiento, podrá adoptarse como nueva línea base.

## 2. Motivación

Actualmente existen tres loops principales de ejecución de movimiento:

- `slewing_loop_rmt()`
- `tracking_loop_rmt()`
- `move_axis_loop_rmt()`

Cada uno resuelve parcialmente las mismas responsabilidades físicas mediante mecanismos diferentes.

Esto genera duplicación de lógica, caminos de ejecución independientes y complejidad adicional durante las transiciones entre modos de movimiento.

La hipótesis es que un ejecutor común puede resultar más complejo que cualquiera de los tres ejecutores individuales, pero considerablemente más sencillo que la combinación de los tres.

## 3. Objetivo arquitectónico

Separar claramente dos responsabilidades:

### Planificación del movimiento

Determina qué movimiento debe realizar cada eje.

Incluye:

- GoTo.
- HOME.
- PARK.
- Movimientos relativos.
- Tracking.
- PulseGuide.
- MoveAxis.
- Seguimiento externo.
- Futuras correcciones de alineación.

Cada operación conserva su algoritmo específico cuando sea necesario.

### Ejecución del movimiento

Determina cómo materializar las consignas mediante los motores.

Debe existir una única implementación responsable de:

- Planificación temporal de pulsos.
- Generación de pulsos RMT.
- Gestión de buffers.
- Dirección física.
- Acumulación fraccional.
- Contabilización canónica.
- Pulsos comprometidos y confirmados.
- Límites mecánicos y operacionales.
- Cambios de microstepping.
- Detección de fallos.
- Confirmación de reposo.

## 4. Un único loop de ejecución

Mantener una única tarea FreeRTOS de movimiento.

El ejecutor debe administrar dos instancias independientes del mismo estado de eje:

- RA.
- DEC.

Ambos canales RMT continúan funcionando independientemente en hardware.

Conceptualmente:

```c
while (running) {
    process_commands();
    update_motion_plan();

    execute_axis(&ra);
    execute_axis(&dec);

    wait_for_next_event();
}
```

El pseudocódigo es ilustrativo y no establece nombres definitivos ni estructuras obligatorias.

No agregar una tarea FreeRTOS por motor.

El procesamiento de cada eje debe ser no bloqueante respecto del otro.

## 5. Estado independiente por eje

Cada eje debe conservar, según resulte necesario:

- Velocidad solicitada.
- Velocidad aplicada.
- Dirección.
- Posición canónica.
- Destino opcional.
- Acumulación fraccional.
- Referencia temporal.
- Resolución física activa.
- Pulsos comprometidos.
- Buffers RMT.
- Confirmaciones pendientes.

Evitar duplicar información que ya esté disponible en otras estructuras.

El ejecutor debe ser propietario del estado físico de los motores.

## 6. Tracking y PulseGuide

Este es uno de los principales motivos para evaluar el refactor.

PulseGuide debe entenderse como una corrección temporal superpuesta a la velocidad base de tracking.

Conceptualmente:

```text
RA velocity = RA tracking velocity + RA guide correction
DEC velocity = DEC tracking velocity + DEC guide correction
```

Al finalizar la corrección, la componente de guiado vuelve a cero.

No debería ser necesario detener y reiniciar el ejecutor de tracking.

Preservar:

- Continuidad temporal.
- Acumulación fraccional.
- Referencia de fase.
- Posición canónica.
- Desplazamiento correspondiente a la velocidad base.
- Desplazamiento solicitado por PulseGuide.

Una interrupción del flujo de pulsos no debe producir pérdidas sistemáticas de desplazamiento.

Verificar el comportamiento actual antes de atribuirle este defecto: las auditorías existentes indican que tracking_loop_rmt ya utiliza offsets de velocidad para el guiado. La continuidad efectiva y la conservación de fase deben comprobarse.

No introducir rampas en PulseGuide que alteren el desplazamiento solicitado por el software de guiado.

## 7. GoTo y movimientos finitos

Conservar la planificación de movimientos finitos mediante objetivos de posición y perfiles de velocidad.

El ejecutor debe conocer el destino para evitar sobrepasarlo, incluyendo los pulsos ya comprometidos en hardware.

Evaluar la utilización de una trayectoria normalizada común para coordinar ambos ejes.

Conceptualmente:

```text
RA velocity = RA displacement × trajectory progress rate
DEC velocity = DEC displacement × trajectory progress rate
```

Esto permitiría que ambos ejes comiencen y terminen de manera coordinada, sin que el eje de menor recorrido tenga que detener y reiniciar al otro.

No modificar las curvas existentes durante la primera migración salvo que resulte imprescindible.

Cualquier mejora de planificación debe evaluarse separadamente.

## 8. MoveAxis

MoveAxis debe continuar admitiendo velocidades firmadas y actualizaciones frecuentes.

Una nueva consigna debe modificar el objetivo de velocidad sin reconstruir innecesariamente el estado físico del movimiento.

Preservar:

- Independencia de ejes.
- Publicación atómica de ambas consignas.
- Acumulación fraccional.
- Inversión controlada.
- Cero localizado.
- Finalización de sesión.
- Restauración del tracking según el contrato vigente.

## 9. Aceleración y desaceleración

Distinguir entre velocidad solicitada y velocidad aplicada.

Evaluar limitadores de aceleración por eje para movimientos que los requieran.

La inversión de dirección debe respetar las restricciones físicas y las transmisiones comprometidas.

No imponer una misma curva de aceleración a todos los modos.

Los movimientos finitos, manuales y de guiado pueden tener necesidades cinemáticas diferentes.

## 10. Emisión adaptativa de pulsos

Unificar el control de la emisión sin imponer una única técnica de transmisión.

Conservar las ventajas de:

- Pulsos individuales con espera interrumpible para velocidades bajas.
- Batches R