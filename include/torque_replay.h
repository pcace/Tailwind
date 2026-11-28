#pragma once

#include <cstdint>

class TorqueReplay {
public:
  void reset() {
    completed_steps_ = 0;
    next_step_ = 0;
    measured_sum_ = 0.0f;
    sample_count_ = 0;
  }

  float update(int position, uint32_t edge_ms, uint32_t now_ms, float measured_nm) {
    if (now_ms - edge_ms >= max_edge_age_ms_) {
      reset();
      return measured_nm;
    }

    if (sample_count_ != 0 && (position != position_ || edge_ms != edge_ms_)) {
      const uint32_t edge_interval_ms = edge_ms - edge_ms_;
      if (static_cast<int64_t>(position) - position_ == 1 &&
          edge_interval_ms > 0 && edge_interval_ms < max_edge_age_ms_) {
        history_[next_step_] = measured_sum_ / sample_count_;
        next_step_ = (next_step_ + 1) % half_turn_steps_;
        if (completed_steps_ < half_turn_steps_) {
          ++completed_steps_;
        }
        measured_sum_ = 0.0f;
        sample_count_ = 0;
      } else {
        reset();
      }
    }

    position_ = position;
    edge_ms_ = edge_ms;
    // Only actual samples enter the angle history, including zero-load samples.
    measured_sum_ += measured_nm;
    ++sample_count_;

    if (measured_nm > 0.0f || completed_steps_ < half_turn_steps_) {
      return measured_nm;
    }
    // The oldest of the completed steps is exactly half a turn behind.
    return history_[next_step_];
  }

private:
  static constexpr unsigned int half_turn_steps_ = 16;  // 32 PAS edges per turn
  static constexpr uint32_t max_edge_age_ms_ = 100;

  float history_[half_turn_steps_] = {};
  unsigned int completed_steps_ = 0;
  unsigned int next_step_ = 0;
  unsigned int sample_count_ = 0;
  float measured_sum_ = 0.0f;
  int position_ = 0;
  uint32_t edge_ms_ = 0;
};
