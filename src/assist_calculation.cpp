#include "tailwind_controller.h"
#ifdef TAILWIND_URBAN_LAUNCH_TEST
#include "urban_launch_test.h"
#endif

// =============================================================================
// SPEED-DEPENDENT ASSIST INTERPOLATION
// =============================================================================

static void calculate_speed_dependent_assist(int mode, float speed_kmh, bool speed_valid) {
  const bool is_custom = mode == MODE_CUSTOM;
  if (is_custom && !speed_valid) {
    dynamic_assist_factor = 0.0f;
    return;
  }

  const CustomAssistCurve custom_curve = is_custom ? getCustomAssistCurve() : CustomAssistCurve{};
  const auto assist_at = [&](int index) {
    return is_custom ? custom_curve[index] / 10.0f : ASSIST_PROFILES[mode][index];
  };

  if (!speed_valid || speed_kmh <= SPEED_POINTS_KMH[0]) {
    dynamic_assist_factor = assist_at(0);
    return;
  }

#ifndef TAILWIND_URBAN_LAUNCH_TEST
  // Urban keeps the established rolling assist up to 5 km/h.
  if (mode == MODE_URBAN && speed_kmh <= SPEED_POINTS_KMH[1]) {
    dynamic_assist_factor = assist_at(1);
    return;
  }
#endif

  if (speed_kmh >= SPEED_POINTS_KMH[NUM_SPEED_POINTS - 1]) {
    dynamic_assist_factor = assist_at(NUM_SPEED_POINTS - 1);
    return;
  }
  
  // Find the two support points for interpolation
  int lower_index = 0;
  int upper_index = NUM_SPEED_POINTS - 1;
  
  // Find correct interval
  for (int i = 0; i < NUM_SPEED_POINTS - 1; i++) {
    if (speed_kmh >= SPEED_POINTS_KMH[i] &&
        speed_kmh <= SPEED_POINTS_KMH[i + 1]) {
      lower_index = i;
      upper_index = i + 1;
      break;
    }
  }
  
  // Linear interpolation between the two support points
  float speed_low = SPEED_POINTS_KMH[lower_index];
  float speed_high = SPEED_POINTS_KMH[upper_index];
  float assist_low = assist_at(lower_index);
  float assist_high = assist_at(upper_index);
  
  // Interpolation factor (0.0 = lower point, 1.0 = upper point)
  float interpolation_factor = (speed_kmh - speed_low) / (speed_high - speed_low);
  
  // Linear interpolation: y = y1 + t × (y2 - y1)
  dynamic_assist_factor = assist_low + interpolation_factor * (assist_high - assist_low);
}

void calculate_speed_dependent_assist() {
  calculate_speed_dependent_assist(current_mode, current_speed_kmh, vesc_data_valid);
}

// =============================================================================
// POWER CALCULATION
// =============================================================================
// PROBLEM: Previous code calculated battery current (P/U_battery) but sent it
// as motor current to VESC. This caused mechanical power to increase linearly
// with speed since motor torque = motor_constant × motor_current.
// 
// SOLUTION: Calculate correct motor current for desired mechanical power:
// I_motor = P_mechanical / (K_t × ω_motor)
// This ensures constant mechanical power regardless of motor speed.
//
// source: https://endless-sphere.com/sphere/threads/planning-software-hardware-for-a-controller-replacement-vesc.128244/#post-1860786
//
// =============================================================================

void calculate_assist_power() {
  // 1. CALCULATE HUMAN POWER
  // P_human = M_crank × ω_crank × 2π  [Watt = Nm × rad/s]
  human_power_watts = filtered_torque * current_cadence_rps * 2.0 * PI;
  
  // Plausibility check (humans can achieve max ~500W short-term)
  if (human_power_watts > 500.0) {
    human_power_watts = 500.0;
  }
  
  // 2. CALCULATE ASSIST POWER
  if (current_mode == MODE_MAX && human_power_watts > 0.0) {
    assist_power_watts = MAX_MOTOR_POWER;
    dynamic_assist_factor = assist_power_watts / human_power_watts;
  } else {
    calculate_speed_dependent_assist();
    assist_power_watts = dynamic_assist_factor * human_power_watts;
  }
  
  // 4. LIMIT POWER
  if (assist_power_watts > MAX_MOTOR_POWER) {
    assist_power_watts = MAX_MOTOR_POWER;
  }
  
  // 5. CALCULATE TARGET MOTOR CURRENT
  // Thanks to https://endless-sphere.com/sphere/threads/planning-software-hardware-for-a-controller-replacement-vesc.128244/#post-1860786
  // Motor torque is proportional to motor current: T = K_t × I_motor
  // Mechanical power: P_mech = T × ω = K_t × I_motor × ω
  // Therefore: I_motor = P_mech / (K_t × ω)
  
  if (assist_power_watts > 0 && current_motor_rpm > 10.0) {
    // CORRECTED: Use wheel/output RPM for power calculation, not rotor RPM!
    // The motor current creates torque at the rotor, but mechanical power is 
    // delivered at the wheel (output) after gear reduction.
    float wheel_rpm = current_motor_rpm / MOTOR_GEAR_RATIO;  // Convert rotor RPM to wheel RPM
    float wheel_rps = wheel_rpm / 60.0;                      // Convert to RPS
    float wheel_omega = wheel_rps * 2.0 * PI;                // Angular velocity [rad/s]
    
    // Motor constant K_t relates electrical current to mechanical torque at output
    float motor_constant_kt = MOTOR_CONSTANT_KT;
    
    target_current_amps = assist_power_watts / (motor_constant_kt * wheel_omega);
    
  } else if (assist_power_watts > 0 && current_motor_rpm <= 10.0) {
    // IMPROVED: Better low speed support with higher current for start-up assistance
    // Use more aggressive current calculation at very low speeds
    target_current_amps = (assist_power_watts / VOLTAGE_BATTERY) * 2.0;  // Double current for start-up
    
  } else {
    target_current_amps = 0.0;
  }
  
  // 6. LIMIT CURRENT
  target_current_amps = constrain(target_current_amps, 0.0, MAX_MOTOR_CURRENT);
  
  // 7. MINIMUM CURRENT FOR MOTOR ACTIVATION
  if (target_current_amps > 0 && target_current_amps < MIN_MOTOR_CURRENT) {
    target_current_amps = MIN_MOTOR_CURRENT;
  }
  
#ifndef TAILWIND_USB_LOGGING
  // DEBUG: Log power calculation periodically
  static unsigned long last_power_debug = 0;
  unsigned long now = millis();
  if (now - last_power_debug > 2000) { // Every 2 seconds
    Serial.printf("POWER CALC - Torque:%.1fNm Cadence:%.1fRPM Human:%.0fW Factor:%.2f Assist:%.0fW MotorRPM:%.0f Current:%.2fA\n", 
                  filtered_torque, current_cadence_rpm, human_power_watts, 
                  dynamic_assist_factor, assist_power_watts, current_motor_rpm, target_current_amps);
    last_power_debug = now;
  }
#endif
}

#ifdef TAILWIND_URBAN_LAUNCH_TEST
void calculate_urban_launch_test_assist(float speed_kmh, bool speed_valid) {
  if (current_mode != MODE_URBAN && current_mode != MODE_MAX) {
    calculate_assist_power();
    return;
  }

  human_power_watts = std::min<float>(filtered_torque * current_cadence_rps * 2.0f * PI, 500.0f);
  calculate_speed_dependent_assist(MODE_URBAN, speed_kmh, speed_valid);
  assist_power_watts = std::min<float>(dynamic_assist_factor * human_power_watts, MAX_MOTOR_POWER);

  const float launch_limit = current_mode == MODE_URBAN ? 8.0f : MAX_MOTOR_CURRENT;
  const float launch_current = std::max(0.0f, std::min(0.8f * filtered_torque, launch_limit));
  const float wheel_rad_per_second = std::max(speed_kmh, 5.0f) / (3.6f * (WHEEL_DIAMETER_M / 2.0f));
  const float rolling_current = std::max(0.0f, std::min<float>(
      assist_power_watts / (MOTOR_CONSTANT_KT * wheel_rad_per_second), MAX_MOTOR_CURRENT));
  const float blend = urbanLaunchBlend(speed_kmh, 2.0f, 8.0f);
  target_current_amps = launch_current + blend * (rolling_current - launch_current);
}
#endif
