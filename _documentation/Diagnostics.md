# Tailwind diagnostics

## Firmware updates over Wi-Fi

ESP32 updates use two application slots. Tailwind writes the upload to the inactive slot, validates the image, and then selects it for the next boot. An incomplete upload leaves the boot selection on the current firmware.

The old `huge_app.csv` layout uses one application slot. Upload the new `esp32doit-devkit-v1` environment once over USB with `pio run -e esp32doit-devkit-v1 -t upload` to install the partition table as well as the application. The two-slot layout keeps the existing NVS address for saved Custom settings.

To prepare for Wi-Fi updates, read the update key once from the USB console at 115200 baud after the access point starts. The line begins with `Firmware update key:`. The key is generated for this ESP32 and stored in NVS. Keep it private for later uploads. The regular USB console is also the recovery path for a lost key.

1. Build the Wi-Fi firmware with `pio run -e esp32doit-devkit-v1`.
2. Stand the bicycle still, keep the pedals unloaded, and choose **Aus**.
3. Join **Tailwind** and open [the dashboard](http://192.168.4.1).
4. In the **Firmware** section, choose `.pio/build/esp32doit-devkit-v1/firmware.bin` and enter the update key.
5. Keep the controller powered until it restarts. Rejoin Tailwind and refresh the dashboard if needed.

The update locks motor output until the restart or until a failed upload is closed. Use the application `firmware.bin` from a Wi-Fi-enabled environment for OTA. Use the full PlatformIO USB upload for a layout change or serial recovery.

## Browser ride recording

With the dashboard in the foreground, start a ride and leave the page open. Samples are stored about once per second in IndexedDB on the browser device. Export the ride there as CSV. A locked screen, a background tab, or a lost Wi-Fi connection can create gaps. The boot ID and reset reason help distinguish a connection loss from an ESP32 restart.

The displayed net energy is the increase in consumed Wh minus the increase in returned Wh. The dashboard hides net energy after a counter reset. VESC-reported speed is derived from motor RPM and can drop to zero while the hub freewheels.

## USB ride traces

| PlatformIO environment | USB baud | Wi-Fi |
| --- | ---: | --- |
| `esp32doit-devkit-v1` | 115200 | Dashboard and ordinary boot messages |
| `esp32-usb-logging` | 460800 | USB trace only |
| `esp32-usb-logging-230400` | 230400 | USB trace only |
| `esp32-usb-logging-wifi` | 460800 | Dashboard and USB trace |

The trace uses 8N1 with flow control off. Capture it on a computer or on an Android USB host with an app such as [UsbTerminal](https://github.com/liorhass/UsbTerminal). Save the raw text before converting it. The ESP32 streams samples continuously after boot.

```sh
python3 tools/usb_log_to_csv.py ride.log
```

The [converter](../tools/usb_log_to_csv.py) writes four CSV files and reports missing sequence numbers per stream and boot. Use `--output` to select a new output directory.

| Stream | Nominal rate | Fields to compare |
| --- | ---: | --- |
| Sensor | 100 Hz | `torque_adc`, `torque_zero_adc`, measured left `torque_nm`, effective `filtered_torque_nm`, PAS position and direction, and the gated current request |
| Command | 20 Hz | `current_a` is the UART command after applying the launch hold and dispatch ramp. Match `sensor_seq` to sensor `seq` within one boot. |
| VESC | 10 Hz | Measured motor phase current, battery current, eRPM, duty, voltage, energy, and faults |
| Boot | Every few seconds | Boot ID and reset reason |

The ESP timestamps share one clock within a boot. The phases of a turn, the measured torque, and the replayed assist input can be compared using PAS position and the two torque fields. Some sensor decisions are superseded before a UART dispatch. The VESC current command has no acknowledgment.

## VESC Tool passthrough

Enable `vesc_bridge_mode` in [config.cpp](../src/config.cpp) and upload that ESP build over USB. Open the ESP32 USB port in VESC Tool as a serial connection at 115200 baud. Close any serial monitor first. The bridge forwards USB and VESC UART bytes, and the normal Tailwind controller is disabled in that mode.

Return to the regular controller by setting `vesc_bridge_mode` to `false` and uploading the normal build.

## Dashboard HTTP API

The base address is `http://192.168.4.1` on the Tailwind access point. Write requests use the header `X-Tailwind-Request: 1`. Send the mode and setting bodies as `application/x-www-form-urlencoded`.

| Request | Result or body |
| --- | --- |
| `GET /api/status` | Live sample with mode, pedal data, current request, VESC values, boot ID, and reset reason. Unavailable metrics are `null`. |
| `POST /api/mode` | `mode=0` for Standard, `mode=1` for Turbo, or `mode=2` for Aus. A `202` queues the change. Confirm it in the next status sample. |
| `GET /api/profiles` | Curve speeds, factory and saved Custom multipliers in tenths, the Turbo power ceiling, and `custom_enabled`. |
| `POST /api/profiles` | Seven comma-separated integers in `0…100` as `text/plain`, for example `60,40,30,35,45,65,85`. |
| `POST /api/profiles/custom-enabled` | `enabled=1` uses the saved Custom curve in Standard, and `enabled=0` uses its built-in curve. |
| `GET /api/firmware` | Reports whether the ESP32 can accept a Wi-Fi update. |
| `POST /api/firmware` | Raw application binary as `application/octet-stream`. Supply the device key in `X-Tailwind-Update-Key`. |

`target_motor_a` is the ESP's gated current request. `motor_a` is measured phase current, and `battery_a` is measured input current. `duty` is a fraction. Both Wh fields are cumulative VESC counters.
