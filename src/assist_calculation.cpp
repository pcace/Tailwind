#include "tailwind_controller.h"
#include "motor_dispatch.h"

static float standard_assist_factor(float speed_kmh, const CustomAssistCurve *custom_curve = nullptr) {
  const auto assist_at = [&](int index) {
    return custom_curve ? (*custom_curve)[index] / 10.0f : AVAILABLE_PROFILES[MODE_STANDARD].profile[index];
  };

  if (speed_kmh <= SPEED_POINTS_KMH[0]) {
    return assist_at(0);
  }
  for (int i = 1; i < NUM_SPEED_POINTS; ++i) {
    if (speed_kmh <= SPEED_POINTS_KMH[i]) {
      const float lower_speed = SPEED_POINTS_KMH[i - 1];
      const float fraction = (speed_kmh - lower_speed) / (SPEED_POINTS_KMH[i] - lower_speed);
      const float lower_assist = assist_at(i - 1);
      return lower_assist + fraction * (assist_at(i) - lower_assist);
    }
  }
  return assist_at(NUM_SPEED_POINTS - 1);
}

void calculate_assist_power(float speed_kmh, bool speed_valid) {
  human_power_watts = std::min<float>(filtered_torque * current_cadence_rps * 2.0f * PI, 500.0f);
  dynamic_assist_factor = 0.0f;
  assist_power_watts = 0.0f;
  target_current_amps = 0.0f;

  const int mode = current_mode;
  if (!speed_valid || (mode != MODE_STANDARD && mode != MODE_TURBO)) {
    return;
  }
  const bool turbo = mode == MODE_TURBO;
  float launch_scale = 1.0f;
  if (turbo) {
    if (human_power_watts > 0.0f) {
      assist_power_watts = MAX_MOTOR_POWER;
      dynamic_assist_factor = assist_power_watts / human_power_watts;
    }
  } else {
    const float factory_gain = standard_assist_factor(speed_kmh);
    dynamic_assist_factor = factory_gain;
    if (customAssistEnabled()) {
      const CustomAssistCurve custom_curve = getCustomAssistCurve();
      dynamic_assist_factor = standard_assist_factor(speed_kmh, &custom_curve);
      launch_scale = dynamic_assist_factor / factory_gain;
    }
    assist_power_watts = std::min<float>(dynamic_assist_factor * human_power_watts, MAX_MOTOR_POWER);
  }

  const float launch_limit = turbo ? MAX_MOTOR_CURRENT : 8.0f;
  const float launch_current = std::max(0.0f, std::min(0.8f * filtered_torque * launch_scale, launch_limit));
  // The 5 km/h floor bounds the rolling term as the bike accelerates from rest.
  const float wheel_rad_per_second = std::max(speed_kmh, 5.0f) / (3.6f * (WHEEL_DIAMETER_M / 2.0f));
  const float rolling_current = std::max(0.0f, std::min<float>(
      assist_power_watts / (MOTOR_CONSTANT_KT * wheel_rad_per_second), MAX_MOTOR_CURRENT));
  const float blend = smoothBlend(speed_kmh, 2.0f, 8.0f);
  target_current_amps = launch_current + blend * (rolling_current - launch_current);

#ifndef TAILWIND_USB_LOGGING
  static unsigned long last_power_debug = 0;
  const unsigned long now = millis();
  if (now - last_power_debug > 2000) {
    Serial.printf("POWER CALC - Torque:%.1fNm Cadence:%.1fRPM Human:%.0fW Factor:%.2f Assist:%.0fW MotorRPM:%.0f Current:%.2fA\n",
                  filtered_torque, current_cadence_rpm, human_power_watts,
                  dynamic_assist_factor, assist_power_watts, current_motor_rpm, target_current_amps);
    last_power_debug = now;
  }
#endif
}
