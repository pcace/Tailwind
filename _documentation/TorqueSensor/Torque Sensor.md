# Bottom bracket torque sensor

In the stand test on this bike, loading the left crank produced a large drop in the torque ADC reading. Loading the right crank produced only small changes near the unloaded reading. Tailwind uses drops below the unloaded ADC zero as measured left torque. After 16 consecutive forward PAS steps, the firmware can reuse measured left torque for the opposite crank position. Motor enable still requires a live raw ADC deviation. [Torque sensor implementation](../../src/torque_sensor.cpp)

## Original connector notes

| Pin | Wire color | Recorded label | Recorded use |
| --- | --- | --- | --- |
| 9 | Brown | PFS | Unconnected in the older wiring sketch |
| 12 | Green | CRUISE | Unconnected in the older wiring sketch |
| 13 | White | +12V | Sensor supply |
| 14 | Orange-brown | Throttle Sig | Analog torque to ESP32 GPIO36 |
| 16 | Black | GND | Signal ground |

The original bench notes say the torque output required more than 7 V supply and describe using a step-up converter. An older wiring draft also lists a 5 V torque supply. Verify the installed supply at pin 13 before copying the circuit.

The older wiring sketch marks a 3 kΩ resistor at the GPIO36 signal. The resistor placement and complete analog input circuit remain unverified. Trace the installed circuit and check the voltage range at GPIO36 before reproducing it.

## Sensor identification

NCTE documents left-crank torque measurement and a 7–16 V DC supply for its S-BB-RT. A 2020 Ampler Curt owner reported the marking `SBBRT 120L-1-8-10`. The left-crank response and original supply notes are consistent with this family. The exact part fitted to this bike is unconfirmed. [NCTE datasheet](https://ncte.com/wp-content/uploads/2022/11/20220413_SBBR_T_P_Datenblatt_DE.pdf#page=10) · [Curt owner report](https://endless-sphere.com/sphere/threads/bottom-bracket-for-ampler-curt.126493/)

The archived ForeHorse catalog gives a 4.5–5.5 V supply for its BBTS1.0 on page 5. The bench photo shows the bottom bracket and measurement setup. [ForeHorse 2018 product manual](files/ForeHorse%202018%20product%20manuals.pdf#page=5) · [Bench-test photo](files/IMG_7917.JPEG)
