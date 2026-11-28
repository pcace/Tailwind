#pragma once

#include <algorithm>
#include <cstdint>

constexpr uint32_t MOTOR_TELEMETRY_MAX_AGE_MS = 250u;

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

// Updated and consumed by the same VESC task, even if publishing the shared snapshot fails.
extern MotorDispatchVescSample motorDispatchVescSample;

class MotorDispatch {
public:
  float next(uint32_t now, const MotorDispatchVescSample &vesc, bool command_fresh,
             bool pedal_forward, bool pedal_released, float requested_a) {
    const uint32_t elapsed_ms = have_dispatch_ ? std::min(now - last_dispatch_ms_, 50u) : 0u;
    last_dispatch_ms_ = now;
    have_dispatch_ = true;

    if (vesc.fault) {
      fault_latched_ = true;
    }
    if (!vesc.valid || now - vesc.time_ms > MOTOR_TELEMETRY_MAX_AGE_MS || !command_fresh) {
      current_a_ = 0.0f;
      return current_a_;
    }
    if (fault_latched_) {
      if (!vesc.fault && pedal_released) {
        fault_latched_ = false;
      }
      current_a_ = 0.0f;
      return current_a_;
    }
    if (!pedal_forward || requested_a <= 0.0f) {
      current_a_ = 0.0f;
      return current_a_;
    }

    const float rate = 20.0f + 60.0f * smoothBlend(vesc.speed_kmh, 12.0f, 20.0f);
    current_a_ = std::min(requested_a, current_a_ + rate * (elapsed_ms / 1000.0f));
    return current_a_;
  }

private:
  uint32_t last_dispatch_ms_ = 0;
  float current_a_ = 0.0f;
  bool have_dispatch_ = false;
  bool fault_latched_ = false;
};
