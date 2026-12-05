#include "tailwind_controller.h"

void update_motor_status(float speed_kmh, bool speed_valid) {
  const unsigned long now = millis();

  ++vescDelayBetween;
  if (vescCounter < pos || vescDelayBetween > 900) {
    vescCounter = pos;
    vescDelayBetweenList = vescDelayBetween;
    vescDelayBetween = 0;
  }

  const bool pas_active = now - last_pedal_activity < PEDAL_TIMEOUT_MS;
  // update_torque() supplies either a thresholded live measurement or valid half-turn history.
  const bool torque_present = filtered_torque > 0.1f &&
                              (!(debug_mode && debug_simulate_torque) ||
                               abs(raw_torque_value - torque_standstill_calibrated) >= TORQUE_THRESHOLD);
  const bool cadence_valid = current_cadence_rpm > 1.0f && current_cadence_rpm <= 250.0f;
  const bool mode_allows_assist = current_mode == MODE_STANDARD || current_mode == MODE_TURBO;
  const bool forward_pedaling = pedal_direction > 0;
  motor_enabled = pas_active && torque_present && cadence_valid && mode_allows_assist &&
                  forward_pedaling && speed_valid && target_current_amps > 0.0f;

#ifndef TAILWIND_USB_LOGGING
  static unsigned long last_motor_debug = 0;
  if (now - last_motor_debug > 1000) {
    Serial.printf("MOTOR DEBUG - PAS:%s Torque:%s(%.1f) Cadence:%s(%.1f) Mode:%s(%d) Dir:%s VescFresh:%s\n",
                  pas_active ? "OK" : "NO",
                  torque_present ? "OK" : "NO", filtered_torque,
                  cadence_valid ? "OK" : "NO", current_cadence_rpm,
                  mode_allows_assist ? "OK" : "NO", current_mode,
                  forward_pedaling ? "FWD" : "STOP",
                  speed_valid ? "YES" : "NO");
    last_motor_debug = now;
  }

  if (current_cadence_rpm > 250.0f) {
    Serial.println("MOTOR: Disabled due to excessive cadence");
  }
#endif

  if (speed_kmh > 45.0f) {
    motor_enabled = false;
    target_current_amps = 0.0f;
#ifndef TAILWIND_USB_LOGGING
    Serial.println("EMERGENCY: Speed limit exceeded - motor disabled!");
#endif
  }
}
