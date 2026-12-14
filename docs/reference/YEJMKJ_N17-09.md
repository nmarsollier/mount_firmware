# Ficha Técnica: Motor Paso a Paso YEJMKJ 0.9° Nema 17 (N17-09-P42-40)

## 1. Especificaciones Eléctricas y de Rendimiento

| Parámetro | Valor |
| :--- | :--- |
| **Marca / Modelo** | YEJMKJ / N17-09-P42-40 (ASIN: B0FHHW2MVL) |
| **Tipo de motor** | Paso a paso bipolar, 2 fases |
| **Ángulo de paso** | **0.9°** (400 pasos por revolución) |
| **Torque de retención (Holding)** | **32 Ncm / 0.32 Nm** (45.32 oz·in) |
| **Corriente nominal por fase** | **1.3 A** |
| **Resistencia por fase** | 2.1 Ω ±10% (a 25 °C) |
| **Inductancia por fase** | 5.2 mH ±20% (a 1 kHz, 1 Vrms) |
| **Voltaje de alimentación** | 12 – 24 V DC (24 V recomendado) |
| **Inercia del rotor** | ~60 g·cm² |
| **Rango de velocidad ideal** | 0 – 600 RPM (lazo abierto) |

---

## 2. Dimensiones Mecánicas

* **Brida frontal (Frame):** Estándar NEMA 17 de 42 × 42 mm, con 4 agujeros roscados **M3** (profundidad mínima de 3.5 mm) separados a **31 ± 0.2 mm** entre centros.
* **Anillo de centrado (Piloto):** Diámetro de **22 mm** (-0.05) y sobresale **2 mm** de la cara frontal.
* **Largo del cuerpo:** **39.25 ± 0.8 mm** (formato estándar de ~40 mm).
* **Eje de salida:** Diámetro de **5 mm** (-0.012) y longitud total de **22 ± 0.5 mm** *(nota: el texto de la publicación invierte por error diámetro y largo, pero el plano mecánico confirma Ø5 mm × 22 mm)*.
* **Rebaje tipo D (D-cut):** Longitud de **15 ± 0.2 mm**, dejando un grosor efectivo de eje de **4.5 ± 0.1 mm**.
* **Peso:** ~280 – 293 g.

---

## 3. Conector y Cableado

El motor utiliza un zócalo integrado de 6 pines y se entrega con un cable desmontable de **1 metro** (1000 ± 20 mm):

* **Conector en el motor:** JST **PH-6AW** (paso de 2.0 mm, 6 pines).
* **Conector extremo placa/driver:** DuPont de 4 pines (paso 2.54 mm).

### Asignación de bobinas (Pinout en motor)

| Pin JST (Motor) | Color de Cable | Bobina |
| :--- | :--- | :--- |
| **Pin 1** | Negro (`BLK`) | **A+** |
| **Pin 2** | — | Sin conexión (NC) |
| **Pin 3** | Verde (`GRN`) | **A-** |
| **Pin 4** | Rojo (`RED`) | **B+** |
| **Pin 5** | — | Sin conexión (NC) |
| **Pin 6** | Azul (`BLU`) | **B-** |

> **Nota de verificación:** En el diagrama del cable incluido, los hilos llegan al extremo DuPont ordenados como `1-Negro`, `2-Verde`, `3-Azul`, `4-Rojo` (invirtiendo la polaridad del par B respecto al conector JST). Conviene comprobar continuidad con un multímetro antes de energizar el driver.

---

## 4. Condiciones Térmicas y de Aislamiento

* **Clase de aislamiento:** Clase B (soporta hasta 130 °C).
* **Elevación máxima de temperatura:** 80 K sobre ambiente.
* **Temperatura ambiente de trabajo:** -20 °C a +50 °C (-4 °F a 122 °F).
* **Humedad ambiente de trabajo:** 15% RH a 95% RH.
* **Resistencia de aislamiento:** 100 MΩ mín.
* **Rigidez dieléctrica:** 500 V AC durante 1 minuto.

---

## 5. Observación Técnica

Con una **inductancia de 5.2 mH** y **resistencia de 2.1 Ω**, es un motor optimizado para baja velocidad y alta precisión posicional (ideal para micropasos y movimientos suaves a 24 V). Al tener una inductancia media-alta para su tamaño, el torque caerá relativamente rápido a altas RPM o si se alimenta únicamente a 12 V.
