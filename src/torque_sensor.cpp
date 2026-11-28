#include "tailwind_controller.h"
#include "torque_replay.h"

// =============================================================================
// TORQUE SENSOR CALIBRATION
// =============================================================================

void calibrate_torque_sensor() {
  // Skip calibration in debug mode
  if (debug_mode) {
    Serial.println("TORQUE CALIBRATION: Skipped - Debug mode active");
    torque_standstill_calibrated = TORQUE_STANDSTILL_DEFAULT;
    torque_calibration_complete = true;
    return;
  }
  
  Serial.println("=== TORQUE SENSOR CALIBRATION STARTING ===");
  Serial.println("Please ensure NO FORCE is applied to the pedals!");
  Serial.println("Calibration will start in 2 seconds...");
  
  delay(2000);  // Give user time to read message
  
  Serial.printf("Taking %d calibration samples...\n", TORQUE_CALIBRATION_SAMPLES);
  
  long total_readings = 0;
  int valid_samples = 0;
  unsigned long start_time = millis();
  
  for (int i = 0; i < TORQUE_CALIBRATION_SAMPLES; i++) {
    // Check for timeout
    if (millis() - start_time > TORQUE_CALIBRATION_TIMEOUT_MS) {
      Serial.println("TORQUE CALIBRATION: Timeout reached!");
      break;
    }
    
    // Read ADC value
    int reading = analogRead(TORQUE_SENSOR_PIN);
    
    // Sanity check: ADC reading should be within reasonable range
    if (reading >= 100 && reading <= 3995) {  // Allow 100-3995 for 12-bit ADC (avoid extremes)
      total_readings += reading;
      valid_samples++;
      
      Serial.printf("Sample %d/%d: %d ADC\n", i + 1, TORQUE_CALIBRATION_SAMPLES, reading);
    } else {
      Serial.printf("Sample %d/%d: %d ADC (INVALID - out of range)\n", i + 1, TORQUE_CALIBRATION_SAMPLES, reading);
    }
    
    delay(TORQUE_CALIBRATION_DELAY_MS);
  }
  
  // Calculate calibrated value
  if (valid_samples >= (TORQUE_CALIBRATION_SAMPLES / 2)) {  // Need at least 50% valid samples
    torque_standstill_calibrated = (int)(total_readings / valid_samples);
    torque_calibration_complete = true;
    
    Serial.printf("=== TORQUE CALIBRATION COMPLETED ===\n");
    Serial.printf("Valid samples: %d/%d\n", valid_samples, TORQUE_CALIBRATION_SAMPLES);
    Serial.printf("Default standstill: %d ADC\n", TORQUE_STANDSTILL_DEFAULT);
    Serial.printf("Calibrated standstill: %d ADC\n", torque_standstill_calibrated);
    Serial.printf("Drift compensation: %d ADC\n", torque_standstill_calibrated - TORQUE_STANDSTILL_DEFAULT);
    Serial.println("========================================");
  } else {
    Serial.printf("TORQUE CALIBRATION: FAILED - Only %d/%d valid samples\n", valid_samples, TORQUE_CALIBRATION_SAMPLES);
    Serial.printf("Using default value: %d ADC\n", TORQUE_STANDSTILL_DEFAULT);
    
    // Fall back to default value
    torque_standstill_calibrated = TORQUE_STANDSTILL_DEFAULT;
    torque_calibration_complete = true;
  }
}

bool is_torque_calibration_complete() {
  return torque_calibration_complete;
}

// =============================================================================
// LEFT CRANK TORQUE MEASUREMENT AND HALF-TURN REPLAY
// =============================================================================

void update_torque() {
  static TorqueReplay replay;
  static int previous_mode = MODE_OFF;
  if (current_mode != previous_mode) {
    replay.reset();
    previous_mode = current_mode;
  }

  // DEBUG MODE: Use simulated values instead of sensor data
  if (debug_mode && debug_simulate_torque) {
    replay.reset();
    update_debug_simulation(); // Update debug simulation values
    
    crank_torque_nm = debug_torque_nm;
    filtered_torque = debug_torque_nm; // Direct assignment in debug mode
    
    // Simulate raw ADC value for debugging purposes
    // Scale torque back to ADC range for consistency (ESP32: 0-4095)
    if (debug_torque_nm > 0.0) {
      float torque_ratio = debug_torque_nm / TORQUE_MAX_NM;
      int max_deviation = max(torque_standstill_calibrated - TORQUE_MAX_BACKWARD, 
                             TORQUE_MAX_FORWARD - torque_standstill_calibrated);
      int simulated_deviation = (int)(torque_ratio * max_deviation);
      raw_torque_value = torque_standstill_calibrated + simulated_deviation;
    } else {
      raw_torque_value = torque_standstill_calibrated;
    }
    
    return; // Skip real sensor processing
  }
  
  raw_torque_value = analogRead(TORQUE_SENSOR_PIN);
  
  // The stand test identified a drop in ADC as load on the left pedal.
  const int left_deviation = torque_standstill_calibrated - raw_torque_value;
  crank_torque_nm = 0.0f;
  if (left_deviation >= TORQUE_THRESHOLD) {
    const int max_deviation = max(torque_standstill_calibrated - TORQUE_MAX_BACKWARD,
                                  TORQUE_MAX_FORWARD - torque_standstill_calibrated);
    crank_torque_nm = static_cast<float>(left_deviation) / max_deviation * TORQUE_MAX_NM;
    if (crank_torque_nm > TORQUE_MAX_NM) {
      crank_torque_nm = TORQUE_MAX_NM;
    }
  }

  filtered_torque = crank_torque_nm;
  if (pedal_direction != 1 || (current_mode != MODE_STANDARD && current_mode != MODE_TURBO)) {
    replay.reset();
    return;
  }

  // The motor status check still requires a live ADC deviation for assist.
  filtered_torque = replay.update(pos, last_pulse_time, millis(), crank_torque_nm);
}
