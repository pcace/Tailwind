#include "tailwind_controller.h"
#ifdef TAILWIND_URBAN_LAUNCH_TEST
#include "urban_launch_test.h"
UrbanLaunchVescSample urbanLaunchVescSample{};
#endif
#include <VescUart.h>

#ifdef TAILWIND_USB_LOGGING
#include "ride_trace.h"
#include <esp_timer.h>
#endif

// WiFi Logging Integration
#include "wifi_telemetry.h"

// ESP32 FreeRTOS Includes für Task-Funktionen
#ifdef ESP32
  #include "freertos/FreeRTOS.h"
  #include "freertos/task.h"
#endif

// External VESC UART instance (created in main.cpp)
extern VescUart vescUart;

// =============================================================================
// VESC DATA QUERY (Speed) - Optimized for Multi-Core
// =============================================================================

void update_vesc_data() {
  unsigned long now = millis();
  
  // Query VESC data at lower frequency since it runs on separate core
  // and doesn't interfere with sensor processing anymore
  static unsigned long last_vesc_query = 0;
  if (now - last_vesc_query < 100) {  // 100ms = 10Hz query rate
    return;
  }
  
  last_vesc_query = now;
  
  // VESC query with timeout - CAN BLOCK without affecting Core 0!
  unsigned long vesc_start_time = millis();
  bool vesc_success = false;
  
  // Try to query VESC data with reasonable timeout 
  // Since we're on Core 1, blocking here doesn't affect PAS sensors
#ifdef TAILWIND_USB_LOGGING
  const int64_t query_started_us = esp_timer_get_time();
#endif
  while (millis() - vesc_start_time < 100) {  // Max 100ms timeout
    if (vescUart.getVescValues()) {
      vesc_success = true;
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(10));  // Use FreeRTOS delay instead of Arduino delay
  }
#ifdef TAILWIND_USB_LOGGING
  const auto query_us = static_cast<uint32_t>(esp_timer_get_time() - query_started_us);
#endif
  
  if (vesc_success) {
    // Successful data query
    last_vesc_data_time = now;
    
    // Calculate speed from eRPM (CORRECTED FOR Q100C NABENMOTOR!)
    float erpm = vescUart.data.rpm;
    float pole_pairs = MOTOR_POLES / 2.0;           // 16 poles = 8 pole pairs
    
    // Q100C is a geared hub motor: eRPM → rotor RPM → wheel RPM → speed
    // The gear ratio is INSIDE the motor hub, reducing rotor speed to wheel speed
    float rotor_rpm = erpm / pole_pairs;           // Rotor RPM (high speed)
    current_motor_rpm = rotor_rpm;                 // Store rotor RPM for power calculation
    float wheel_rpm = rotor_rpm / MOTOR_GEAR_RATIO; // Wheel RPM (low speed, after gear reduction)
    float wheel_circumference_m = PI * WHEEL_DIAMETER_M;
    
    // km/h = (wheel_revolutions/min) × (circumference in m) × (60 min/h) × (1 km/1000m)
    float speed_kmh = wheel_rpm * wheel_circumference_m * 0.06; // 60/1000
    
    // Plausibility check (E-bikes don't go over 50 km/h)
    const bool speed_data_valid = speed_kmh >= 0.0 && speed_kmh <= 50.0;
#ifdef TAILWIND_URBAN_LAUNCH_TEST
    urbanLaunchVescSample = {static_cast<uint32_t>(millis()), speed_kmh, speed_data_valid && speed_kmh <= 45.0f,
                             vescUart.data.error != 0};
#endif
    if (!speed_data_valid) {
      speed_kmh = 0.0;
    }
    current_speed_kmh = speed_kmh;
    vesc_data_valid = speed_data_valid;
    
    // Also read actual current for monitoring
    actual_current_amps = vescUart.data.avgMotorCurrent;
    
    // Read battery voltage and calculate percentage
    battery_voltage = vescUart.data.inpVoltage;
    
    // Calculate battery percentage (linear approximation)
    // For 48V system: Full=54.6V (13S * 4.2V), Empty=40.8V (13S * 3.1V)
    if (battery_voltage > BATTERY_FULL_VOLTAGE) {
      battery_percentage = 100.0;
    } else if (battery_voltage < BATTERY_CRITICAL_VOLTAGE) {
      battery_percentage = 0.0;
    } else {
      battery_percentage = ((battery_voltage - BATTERY_CRITICAL_VOLTAGE) / 
                           (BATTERY_FULL_VOLTAGE - BATTERY_CRITICAL_VOLTAGE)) * 100.0;
    }

    // Publish a complete snapshot from this packet for the sensor task and web API.
    if (xSemaphoreTake(dataUpdateSemaphore, pdMS_TO_TICKS(5)) == pdTRUE) {
      sharedVescData.speed_kmh = speed_kmh;
      sharedVescData.data_valid = speed_data_valid;
      sharedVescData.telemetry_valid = true;
      sharedVescData.actual_current = actual_current_amps;
      sharedVescData.input_current = vescUart.data.avgInputCurrent;
      sharedVescData.battery_voltage = battery_voltage;
      sharedVescData.battery_percentage = battery_percentage;
      sharedVescData.rpm = erpm;
      sharedVescData.duty_cycle = vescUart.data.dutyCycleNow;
      sharedVescData.temp_mosfet = vescUart.data.tempMosfet;
      sharedVescData.temp_motor = vescUart.data.tempMotor;
      sharedVescData.amp_hours = vescUart.data.ampHours;
      sharedVescData.watt_hours = vescUart.data.wattHours;
      sharedVescData.watt_hours_charged = vescUart.data.wattHoursCharged;
      sharedVescData.last_update = millis();
      xSemaphoreGive(dataUpdateSemaphore);
    }

#ifdef TAILWIND_USB_LOGGING
    traceRideVesc({query_us, true, speed_data_valid, speed_kmh, erpm,
                   actual_current_amps, vescUart.data.avgInputCurrent, battery_voltage,
                   vescUart.data.dutyCycleNow, vescUart.data.tempMosfet, vescUart.data.wattHours,
                   vescUart.data.wattHoursCharged, static_cast<int>(vescUart.data.error)});
#endif
    
    // Update battery status
    update_battery_status();
    
  } else {
    // VESC communication failed or timeout
#ifdef TAILWIND_URBAN_LAUNCH_TEST
    urbanLaunchVescSample.valid = false;
#endif
    vesc_data_valid = false;
    current_speed_kmh = 0.0;
    if (xSemaphoreTake(dataUpdateSemaphore, pdMS_TO_TICKS(5)) == pdTRUE) {
      sharedVescData.speed_kmh = 0.0;
      sharedVescData.data_valid = false;
      sharedVescData.telemetry_valid = false;
      xSemaphoreGive(dataUpdateSemaphore);
    }

#ifdef TAILWIND_USB_LOGGING
    RideVescSample sample{};
    sample.query_us = query_us;
    traceRideVesc(sample);
#endif
    
    // Connection lost handling
    static unsigned long connection_lost_time = 0;
    if (connection_lost_time == 0) {
      connection_lost_time = now;
#ifndef TAILWIND_USB_LOGGING
      Serial.println("WARNING: VESC connection lost!");
      addLogMessage("WARNING: VESC connection lost!");
#endif
    }
    
    // After 5 seconds without connection, go to safe mode
    if (now - connection_lost_time > 5000) {
      motor_enabled = false;
#ifndef TAILWIND_USB_LOGGING
      addLogMessage("SAFETY: Motor disabled - VESC connection failed");
      // Serial.println("SAFETY: Motor disabled due to VESC connection loss");
#endif
    }
  }
}

// =============================================================================
// BATTERY MONITORING FUNCTIONS
// =============================================================================

void update_battery_status() {
  // Check if battery is critical (≤10%)
  if (battery_percentage <= BATTERY_CRITICAL_THRESHOLD) {
    if (!battery_critical) {
      battery_critical = true;
      battery_low = true;  // Critical implies low
#ifndef TAILWIND_USB_LOGGING
      Serial.printf("CRITICAL: Battery critically low! Voltage: %.1fV (%.1f%%) - Fast blinking!\n", 
                   battery_voltage, battery_percentage);
      addLogMessage("CRITICAL: Battery critically low! " + String(battery_percentage, 0) + "% (" + String(battery_voltage, 1) + "V)");
#endif
    }
  } else if (battery_percentage <= BATTERY_LOW_THRESHOLD) {
    // Check if battery is low (≤20%)
    if (!battery_low) {
      battery_low = true;
      battery_critical = false;
#ifndef TAILWIND_USB_LOGGING
      Serial.printf("WARNING: Low battery! Voltage: %.1fV (%.1f%%)\n", 
                   battery_voltage, battery_percentage);
      addLogMessage("WARNING: Battery low! " + String(battery_percentage, 0) + "% (" + String(battery_voltage, 1) + "V)");
#endif
    } else if (battery_critical) {
      // Battery recovered from critical to low
      battery_critical = false;
#ifndef TAILWIND_USB_LOGGING
      Serial.printf("INFO: Battery recovered from critical to low. Voltage: %.1fV (%.1f%%)\n", 
                   battery_voltage, battery_percentage);
      addLogMessage("INFO: Battery recovered from critical to low. " + String(battery_percentage, 0) + "% (" + String(battery_voltage, 1) + "V)");
#endif
    }
  } else {
    // Battery is OK
    if (battery_low || battery_critical) {
      battery_low = false;
      battery_critical = false;
#ifndef TAILWIND_USB_LOGGING
      Serial.printf("INFO: Battery level OK again. Voltage: %.1fV (%.1f%%)\n", 
                   battery_voltage, battery_percentage);
#endif
    }
  }
}

void update_battery_led() {
  if (update_mode_indicator()) {
    battery_led_state = false;
    return;
  }

  unsigned long now = millis();
  
  if (battery_low) {
    // Choose blink interval based on battery status
    unsigned long blink_interval;
    if (battery_critical) {
      blink_interval = BATTERY_LED_FAST_BLINK_INTERVAL;  // Fast blink for ≤10%
    } else {
      blink_interval = BATTERY_LED_BLINK_INTERVAL;       // Normal blink for ≤20%
    }
    
    // Blink LED when battery is low or critical
    if (now - last_battery_led_toggle >= blink_interval) {
      battery_led_state = !battery_led_state;
      digitalWrite(BATTERY_LED_PIN, battery_led_state ? HIGH : LOW);
      last_battery_led_toggle = now;
    }
  } else {
    // Turn LED off when battery is OK
    if (battery_led_state) {
      battery_led_state = false;
      digitalWrite(BATTERY_LED_PIN, LOW);
    }
  }
}
