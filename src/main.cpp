/*
  Tailwind ESP32 controller
  Author: Johannes Lee-Frölich

  The sensor task computes assist from PAS, torque, and speed. The VESC task
  owns UART communication and dispatches the current request.
*/

#include <Arduino.h>
#include <VescUart.h>
#include "boot_diagnostics.h"
#include "firmware_update.h"
#include "motor_dispatch.h"
#include "tailwind_controller.h"
#ifdef TAILWIND_USB_LOGGING
#include "ride_trace.h"
#include <esp_timer.h>
#ifndef TAILWIND_USB_LOG_BAUD
#define TAILWIND_USB_LOG_BAUD 460800
#endif
#endif

// WiFi Web Interface Integration
#include "wifi_telemetry.h"

// VESC Bridge Mode Integration
#include "vesc_bridge.h"

// ESP32 FreeRTOS Includes (native ESP32 Framework)
#ifdef ESP32
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#endif

// =============================================================================
// FREERTOS MULTI-CORE SETUP
// =============================================================================

// Task handles
TaskHandle_t sensorTaskHandle = NULL;
TaskHandle_t vescTaskHandle = NULL;

// Semaphores for thread-safe data sharing
SemaphoreHandle_t dataUpdateSemaphore = NULL;
SemaphoreHandle_t motorCommandSemaphore = NULL;

// Shared data structure instances (defined in header, instantiated here)
SharedSensorData sharedSensorData;
SharedVescData sharedVescData;
SharedMotorCommand sharedMotorCommand;

// =============================================================================
// VESC UART COMMUNICATION (Hardware Serial for ESP32)
// =============================================================================

/** VESC UART communication object */
VescUart vescUart;

// =============================================================================
// FREERTOS TASK FUNCTIONS
// =============================================================================

// CORE 0: Sensor Processing Task (HIGH PRIORITY)
void sensorTask(void *pvParameters)
{
  // Delay to ensure Serial is ready
  vTaskDelay(pdMS_TO_TICKS(100));

  Serial.println("=== SENSOR TASK STARTING ===");
  Serial.printf("Sensor Task running on Core: %d\n", xPortGetCoreID());

  TickType_t xLastWakeTime = xTaskGetTickCount();
  const TickType_t xFrequency = pdMS_TO_TICKS(10); // 100Hz update rate
  uint32_t launch_continuity = 0;
  int previous_mode = current_mode;

  Serial.println("Sensor Task started on Core 0");

#ifndef TAILWIND_USB_LOGGING
  unsigned long last_status = 0;
#else
  static uint32_t next_trace_sensor_seq = 0;
#endif

  for (;;)
  {
    // -------------------------------------------------------------------------
    // HIGH-FREQUENCY SENSOR PROCESSING (Core 0)
    // -------------------------------------------------------------------------

    // 0. Update debug simulation if enabled (must be called first)
    if (debug_mode)
    {
      update_debug_simulation();
    }

#ifndef TAILWIND_USB_LOGGING
    // Debug output every 2 seconds
    if (millis() - last_status > 2000)
    {
      Serial.printf("[SENSOR] Task alive - Cadence: %.1f RPM, Torque: %.1f Nm (Raw: %d), Mode: %d, Motor: %s\n",
                    current_cadence_rpm, filtered_torque, raw_torque_value, current_mode, motor_enabled ? "ON" : "OFF");
      last_status = millis();
    }
#endif

    // 1. Read PAS sensors (interrupt-based, very fast)
    const uint32_t previous_pulse_ms = last_pulse_time;
    read_pas_sensors();

    // 2. Update cadence calculation
    update_cadence();

    // Apply mode changes before evaluating the torque history for this tick.
    if (firmwareUpdateInProgress()) {
      reverse_steps = 0;
    } else {
      update_mode_selection();
    }
    update_torque();
    const uint32_t torque_sample_ms = millis();

    // 5. Get current speed from VESC data (thread-safe)
    float current_speed = 0.0;
    bool speed_valid = false;
    if (xSemaphoreTake(dataUpdateSemaphore, pdMS_TO_TICKS(5)) == pdTRUE)
    {
      current_speed = sharedVescData.speed_kmh;
      speed_valid = sharedVescData.data_valid && sharedVescData.telemetry_valid &&
                    sharedVescData.last_update != 0 &&
                    millis() - sharedVescData.last_update <= MOTOR_TELEMETRY_MAX_AGE_MS;
      xSemaphoreGive(dataUpdateSemaphore);
    }

    // 6. Calculate assist power with current speed
    current_speed_kmh = current_speed;
    vesc_data_valid = speed_valid;
    calculate_assist_power(current_speed, speed_valid);

    // 7. Motor status and safety checks
    const bool drive_allowed = update_motor_status(current_speed, speed_valid);
    const bool ota_active = firmwareUpdateInProgress();
    const bool assist_enabled = motor_enabled && !ota_active;
    const float commanded_current = assist_enabled ? target_current_amps : 0.0f;
    const uint32_t pulse_ms = last_pulse_time;
    const bool launch_allowed = drive_allowed && !ota_active && !debug_mode &&
                                millis() - pulse_ms < LAUNCH_HOLD_PAS_MAX_AGE_MS &&
                                current_speed < LAUNCH_HOLD_END_SPEED_KMH &&
                                (current_mode == MODE_TURBO || dynamic_assist_factor > 0.0f);
    // The mailbox skips sensor ticks. Carry interruptions forward to the UART task.
    if (!launch_allowed || current_mode != previous_mode ||
        pulse_ms - previous_pulse_ms >= LAUNCH_HOLD_PAS_MAX_AGE_MS) {
      ++launch_continuity;
    }
    previous_mode = current_mode;

    // 8. Update shared sensor data (thread-safe)
    if (xSemaphoreTake(dataUpdateSemaphore, pdMS_TO_TICKS(10)) == pdTRUE)
    {
      sharedSensorData.cadence_rpm = current_cadence_rpm;
      sharedSensorData.cadence_rps = current_cadence_rps;
      sharedSensorData.torque_nm = crank_torque_nm;
      sharedSensorData.filtered_torque = filtered_torque;
      sharedSensorData.rider_power_w = human_power_watts;
      sharedSensorData.target_current = commanded_current;
      sharedSensorData.current_mode = current_mode;
      sharedSensorData.motor_enabled = assist_enabled;
      sharedSensorData.pedal_idle = pedal_direction == 0 &&
                                    millis() - last_pedal_activity >= PEDAL_TIMEOUT_MS;
      sharedSensorData.last_update = millis();
      xSemaphoreGive(dataUpdateSemaphore);
    }

#ifdef TAILWIND_USB_LOGGING
    const uint32_t sensor_seq = next_trace_sensor_seq++;
    uint32_t sensor_ms = millis();
    bool command_published = false;
#endif
    // Publish the latest motor command for the VESC task.
    if (xSemaphoreTake(motorCommandSemaphore, pdMS_TO_TICKS(5)) == pdTRUE)
    {
      sharedMotorCommand.target_current = commanded_current;
      sharedMotorCommand.command_ready = true;
      sharedMotorCommand.timestamp = millis();
      sharedMotorCommand.pedal_forward = pedal_direction > 0;
      sharedMotorCommand.pedal_released = pedal_direction < 0 ||
                                          millis() - last_pedal_activity >= PEDAL_TIMEOUT_MS;
      sharedMotorCommand.launch = {torque_sample_ms, pulse_ms, launch_continuity,
                                  launch_allowed, crank_torque_nm > 0.0f};
#ifdef TAILWIND_USB_LOGGING
      sharedMotorCommand.trace_sensor_seq = sensor_seq;
      sensor_ms = sharedMotorCommand.timestamp;
      command_published = true;
#endif
      xSemaphoreGive(motorCommandSemaphore);
    }

#ifdef TAILWIND_USB_LOGGING
    traceRideSensor({sensor_seq, sensor_ms, current_mode, pos, pedal_direction,
                     static_cast<uint32_t>(millis() - last_pedal_activity),
                     raw_torque_value, torque_standstill_calibrated, crank_torque_nm,
                     filtered_torque, current_cadence_rpm, human_power_watts,
                     dynamic_assist_factor, assist_power_watts, target_current_amps,
                     commanded_current, assist_enabled, current_speed, current_motor_rpm,
                     speed_valid, command_published});
#endif

    // Precise timing (100Hz)
    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

// CORE 1: VESC Communication Task (LOWER PRIORITY)
void vescTask(void *pvParameters)
{
  // Delay to ensure Serial is ready
  vTaskDelay(pdMS_TO_TICKS(200));

  Serial.println("=== VESC TASK STARTING ===");
  Serial.printf("VESC Task running on Core: %d\n", xPortGetCoreID());

  TickType_t xLastWakeTime = xTaskGetTickCount();
  const TickType_t xFrequency = pdMS_TO_TICKS(50); // 20Hz update rate (less critical)

  Serial.println("VESC Task started on Core 1");

  MotorDispatch motor_dispatch;
#ifndef TAILWIND_USB_LOGGING
  unsigned long last_status = 0;
#endif

  for (;;)
  {
    // -------------------------------------------------------------------------
    // VESC COMMUNICATION (Core 1) - Can block without affecting sensors
    // -------------------------------------------------------------------------

#ifndef TAILWIND_USB_LOGGING
    // Debug output every 3 seconds
    if (millis() - last_status > 3000)
    {
      Serial.printf("[VESC] Task alive - Speed: %.1f km/h, Data valid: %s, Loop count: %d, Battery: %.1fV (%.2f%%)\n",
                    current_speed_kmh, vesc_data_valid ? "YES" : "NO", loopCounter, battery_voltage, battery_percentage);
      last_status = millis();
    }
#endif

    // 1. Query VESC data (speed, telemetry) - BLOCKING operation
    update_vesc_data(); // This can take 50ms without affecting Core 0!

    SharedMotorCommand command{};
    if (xSemaphoreTake(motorCommandSemaphore, pdMS_TO_TICKS(10)) == pdTRUE) {
      command = sharedMotorCommand;
      sharedMotorCommand.command_ready = false;
      xSemaphoreGive(motorCommandSemaphore);
    }
    const uint32_t now = millis();
    const bool command_fresh = command.command_ready && now - command.timestamp <= 100u;
    const bool ota_active = firmwareUpdateInProgress();
    command.launch.allowed = command.launch.allowed && !ota_active;
    const float current = motor_dispatch.next(now, motorDispatchVescSample, command_fresh,
                                              command.pedal_forward, command.pedal_released,
                                              ota_active ? 0.0f : command.target_current, command.launch);
#ifdef TAILWIND_USB_LOGGING
    const int64_t write_start = esp_timer_get_time();
#endif
    vescUart.setCurrent(current);
#ifdef TAILWIND_USB_LOGGING
    traceRideCommand({command_fresh ? command.trace_sensor_seq : UINT32_MAX,
                      command_fresh ? static_cast<uint32_t>(command.timestamp) : now,
                      current, static_cast<uint32_t>(esp_timer_get_time() - write_start)});
#endif
    update_battery_led();

#ifndef TAILWIND_USB_LOGGING
    // 4. Debug output (low frequency to avoid spam)
    static unsigned long last_debug = 0;
    if (millis() - last_debug > 500)
    { // Every 500ms
      print_debug_info();
      last_debug = millis();
    }
#endif

    // Update loop counter for compatibility
    loopCounter++;

    // Lower frequency for VESC communication (20Hz)
    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

// =============================================================================
// SETUP FUNCTION
// =============================================================================

void setup()
{
#ifdef TAILWIND_USB_LOGGING
  if (!vesc_bridge_mode) {
    Serial.setTxBufferSize(8192);
    Serial.begin(TAILWIND_USB_LOG_BAUD);
  } else
#endif
  {
    Serial.begin(115200);
  }
  Serial.printf("Tailwind boot_id=%lu reset_reason=%d\n",
                static_cast<unsigned long>(rideBootId()), rideResetReason());
  Serial.println("Starting Multi-Core Tailwind Controller (ESP32 DevKit v1)...");

  // =============================================================================
  // VESC BRIDGE MODE CHECK (PRIORITY 1)
  // =============================================================================
  if (vesc_bridge_mode)
  {
    Serial.println("===========================================");
    Serial.println("    VESC BRIDGE MODE ACTIVATED!");
    Serial.println("===========================================");
    Serial.println("Normal tailwind controller is DISABLED.");
    Serial.println("ESP32 will act as transparent VESC bridge.");
    Serial.println();

    // Initialize bridge mode and enter main loop
    initVescBridge();

    // Bridge mode main loop (never returns)
    while (true)
    {
      runVescBridge();
    }

    // This point should never be reached
    Serial.println("ERROR: Bridge mode unexpectedly exited!");
    return;
  }

  // =============================================================================
  // NORMAL TAILWIND CONTROLLER SETUP
  // =============================================================================
  Serial.println("Architecture: FreeRTOS Dual-Core");
  Serial.println("  - Core 0: Sensor Processing (HIGH PRIORITY, 100Hz)");
  Serial.println("  - Core 1: VESC Communication (LOWER PRIORITY, 20Hz)");

  // Initialize VESC Hardware Serial connection on ESP32
  // ESP32 has multiple hardware UARTs - using UART2
  Serial2.begin(115200); // UART2 for VESC communication
  vescUart.setSerialPort(&Serial2);

  Serial.println("VESC Serial initialized on Hardware UART2");

  // Initialize Tailwind system
  Serial.println("Calling tailwind_setup()...");
  tailwind_setup();
  Serial.println("tailwind_setup() completed successfully");

  // Create FreeRTOS semaphores for thread-safe data sharing
  Serial.println("Creating semaphores...");
  dataUpdateSemaphore = xSemaphoreCreateMutex();
  motorCommandSemaphore = xSemaphoreCreateMutex();

  if (dataUpdateSemaphore == NULL || motorCommandSemaphore == NULL)
  {
    Serial.println("ERROR: Failed to create semaphores!");
    while (1)
    {
      delay(1000);
    }
  }

  // Initialize shared data
  memset(&sharedSensorData, 0, sizeof(sharedSensorData));
  memset(&sharedVescData, 0, sizeof(sharedVescData));
  memset(&sharedMotorCommand, 0, sizeof(sharedMotorCommand));

  Serial.println("Semaphores created successfully");

#ifdef TAILWIND_USB_LOGGING
  setupRideTrace();
#endif
  // Create FreeRTOS tasks on specific cores
  Serial.println("Creating FreeRTOS tasks...");

  // CORE 0: Sensor processing (HIGH PRIORITY)
  BaseType_t sensorTaskResult = xTaskCreatePinnedToCore(
      sensorTask,        // Task function
      "SensorTask",      // Task name
      4096,              // Stack size
      NULL,              // Parameter
      2,                 // Priority (HIGH)
      &sensorTaskHandle, // Task handle
      0                  // Core 0
  );

  // CORE 1: VESC communication (LOWER PRIORITY)
  BaseType_t vescTaskResult = xTaskCreatePinnedToCore(
      vescTask,        // Task function
      "VescTask",      // Task name
      4096,            // Stack size
      NULL,            // Parameter
      1,               // Priority (LOWER)
      &vescTaskHandle, // Task handle
      1                // Core 1
  );

  Serial.printf("Task creation results: Sensor=%d, VESC=%d\n", sensorTaskResult, vescTaskResult);

  if (sensorTaskHandle == NULL || vescTaskHandle == NULL)
  {
    Serial.println("ERROR: Failed to create tasks!");
    Serial.printf("SensorTask handle: %p\n", sensorTaskHandle);
    Serial.printf("VescTask handle: %p\n", vescTaskHandle);
    while (1)
    {
      delay(1000);
    }
  }

  // *** WiFi Web Interface Integration ***
#if !defined(TAILWIND_USB_LOGGING) || defined(TAILWIND_USB_LOGGING_WIFI)
  if (enable_wifi_telemetry)
  {
    setupWifiTelemetry();
  }
#endif

  Serial.println("Multi-Core tasks created successfully!");
  Serial.println("Setup complete - FreeRTOS scheduler will start tasks");

  // Setup is complete, FreeRTOS scheduler takes over
}

// =============================================================================
// MAIN LOOP (FreeRTOS tasks handle everything)
// =============================================================================

void loop()
{
  // The main loop is empty because FreeRTOS tasks handle everything

  // Optional: Watchdog feed or system monitoring could go here
  vTaskDelay(pdMS_TO_TICKS(1000)); // Sleep for 1 second

  // Optional: Monitor system health
  // static unsigned long last_health_check = 0;
  // if (millis() - last_health_check > 5000) {  // Every 5 seconds
  //   Serial.println("System Health Check:");
  //   Serial.printf("  - Free heap: %d bytes\n", ESP.getFreeHeap());
  //   Serial.printf("  - Sensor task stack: %d words free\n",
  //                 uxTaskGetStackHighWaterMark(sensorTaskHandle));
  //   Serial.printf("  - VESC task stack: %d words free\n",
  //                 uxTaskGetStackHighWaterMark(vescTaskHandle));
  //   last_health_check = millis();
  // }
}
