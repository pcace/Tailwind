# Tailwind wiring

## ESP32 DevKit v1 connections

| Signal | ESP32 pin | Firmware use |
| --- | --- | --- |
| PAS channel A | GPIO18 | Quadrature input with pull-up |
| PAS channel B | GPIO19 | Quadrature input with pull-up |
| Bottom bracket torque | GPIO36 (SVP, ADC1_CH0) | Analog input |
| VESC UART TX → ESP32 RX | GPIO16 (RX2) | Receive VESC telemetry |
| ESP32 TX → VESC UART RX | GPIO17 (TX2) | Send requests and motor commands |
| Onboard status LED | GPIO2 | Turbo indication |
| External status LED | GPIO4 | Mode and battery indication |
| Headlight control | GPIO25 | Reserved in the pin definitions |
| Wheel speed input | GPIO5 | Reserved in the pin definitions. Speed comes from VESC telemetry. |

Use a common signal ground for the ESP32, VESC, and pedal sensors. Set the UART baud rate to 115200 on both ends. The PAS inputs track 32 quadrature transitions per crank revolution. Check the levels on the PAS and UART lines and use level shifting where needed for 3.3 V ESP32 logic. The analog input requires scaling to the ESP32 ADC range if the sensor output exceeds it. [ESP32 electrical characteristics](https://documentation.espressif.com/esp32_datasheet_en.html)

## Harness and supply notes

- The build notes show the VESC 5 V auxiliary supply feeding ESP32 VIN and a step-up converter for the bottom bracket. Check the auxiliary output rating against the connected loads on the actual VESC.
- The original PAS drawing lists red for supply (5 V), black for ground, green for channel A, and white or yellow for channel B. Verify those colors and levels on the installed harness.
- The bottom bracket connector pin numbers and the conflicting supply notes are recorded in the [torque sensor notes](TorqueSensor/Torque%20Sensor.md).
- The [Q100C motor notes](Motor/Motor.md) record the phase, Hall, and white rotation-signal wire colors.
- The [charging port notes](Charging%20port/Readme.md) record the connector used on the frame.

## Signal checks

With the pedals unloaded at boot, let the controller record the torque ADC zero. Under forward load on the left crank, the ADC should fall relative to that zero. When turning the cranks, the PAS position and direction should update. Check the VESC UART crossover, common ground, and matching baud rate if telemetry is absent. [USB ride traces](Diagnostics.md#usb-ride-traces)
