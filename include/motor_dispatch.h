#pragma once

#include <algorithm>
#include <cstdint>

constexpr uint32_t MOTOR_TELEMETRY_MAX_AGE_MS = 250u;
constexpr uint32_t LAUNCH_HOLD_PAS_MAX_AGE_MS = 100u;
constexpr float LAUNCH_HOLD_END_SPEED_KMH = 8.0f;

inline float smoothBlend(float value, float lower, float upper) {
  const float progress = std::max(0.0f, std::min(1.0f, (value - lower) / (upper - lower)));
  return progress * progress * (3.0f - 2.0f * progress);
}

struct MotorDispatchVescSample {
  uint32_t time_ms;
  float speed_kmh;
  bool valid;
  bool fault;
};

struct MotorDispatchLaunchSample {
  uint32_t measured_at_ms;
  uint32_t last_pulse_ms;
  uint32_t continuity;
  bool allowed;
  bool live_torque;
};

// Updated and consumed by the same VESC task, even if publishing the shared snapshot fails.
extern MotorDispatchVescSample motorDispatchVescSample;

class MotorDispatch {
public:
  float next(uint32_t now, const MotorDispatchVescSample &vesc, bool command_fresh,
             bool pedal_forward, bool pedal_released, float requested_a,
             const MotorDispatchLaunchSample &launch) {
    const uint32_t elapsed_ms = have_dispatch_ ? std::min(now - last_dispatch_ms_, 50u) : 0u;
    last_dispatch_ms_ = now;
    have_dispatch_ = true;

    if (vesc.fault) {
      fault_latched_ = true;
    }
    if (!vesc.valid || now - vesc.time_ms > MOTOR_TELEMETRY_MAX_AGE_MS || !command_fresh) {
      launch_hold_a_ = 0.0f;
      current_a_ = 0.0f;
      return current_a_;
    }
    if (fault_latched_) {
      if (!vesc.fault && pedal_released) {
        fault_latched_ = false;
      }
      launch_hold_a_ = 0.0f;
      current_a_ = 0.0f;
      return current_a_;
    }
    const bool launch_allowed = launch.allowed && pedal_forward && !pedal_released &&
                                now - launch.last_pulse_ms < LAUNCH_HOLD_PAS_MAX_AGE_MS &&
                                vesc.speed_kmh < LAUNCH_HOLD_END_SPEED_KMH;
    const uint32_t load_age_ms = now - launch_load_ms_;
    if (!launch_allowed || launch.continuity != launch_continuity_ || load_age_ms >= launch_hold_ms_) {
      launch_hold_a_ = 0.0f;
    }
    launch_continuity_ = launch.continuity;
    if (launch_hold_a_ > 0.0f && !launch.live_torque) {
      const float time_scale = 1.0f - smoothBlend(load_age_ms, 0.0f, launch_hold_ms_);
      const float speed_scale = 1.0f - smoothBlend(vesc.speed_kmh, 3.0f, LAUNCH_HOLD_END_SPEED_KMH);
      requested_a = std::max(requested_a, launch_hold_a_ * time_scale * speed_scale);
    }
    if (!pedal_forward || requested_a <= 0.0f) {
      current_a_ = 0.0f;
      return current_a_;
    }

    const float rate = 20.0f + 60.0f * smoothBlend(vesc.speed_kmh, 12.0f, 20.0f);
    current_a_ = std::min(requested_a, current_a_ + rate * (elapsed_ms / 1000.0f));
    if (launch_allowed && launch.live_torque && current_a_ > 0.0f) {
      // Only a live measurement that produces a UART command can renew the hold.
      launch_load_ms_ = launch.measured_at_ms;
      launch_hold_a_ = std::min(current_a_, 3.0f);
    }
    return current_a_;
  }

private:
  static constexpr uint32_t launch_hold_ms_ = 300u;

  uint32_t last_dispatch_ms_ = 0;
  uint32_t launch_load_ms_ = 0;
  uint32_t launch_continuity_ = 0;
  float launch_hold_a_ = 0.0f;
  float current_a_ = 0.0f;
  bool have_dispatch_ = false;
  bool fault_latched_ = false;
};
