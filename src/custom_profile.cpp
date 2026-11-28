#include "tailwind_controller.h"
#include <Preferences.h>
#include <algorithm>
#include <mutex>

namespace {
constexpr char preferences_namespace[] = "tailwind";
constexpr char curve_key[] = "assist-curve";
constexpr char custom_enabled_key[] = "use-custom";
constexpr CustomAssistCurve default_curve{{60, 40, 30, 35, 45, 65, 85}};

CustomAssistCurve active_curve = default_curve;
bool custom_enabled = false;
portMUX_TYPE curve_mux = portMUX_INITIALIZER_UNLOCKED;
std::mutex persistence_mutex;

bool validCurve(const CustomAssistCurve &curve) {
  return std::all_of(curve.begin(), curve.end(), [](uint8_t gain) {
    return gain <= MAX_CUSTOM_GAIN_TENTHS;
  });
}

void publishCurve(const CustomAssistCurve &curve) {
  portENTER_CRITICAL(&curve_mux);
  active_curve = curve;
  portEXIT_CRITICAL(&curve_mux);
}
}

CustomAssistCurve getCustomAssistCurve() {
  portENTER_CRITICAL(&curve_mux);
  const CustomAssistCurve snapshot = active_curve;
  portEXIT_CRITICAL(&curve_mux);
  return snapshot;
}

bool customAssistEnabled() {
  portENTER_CRITICAL(&curve_mux);
  const bool enabled = custom_enabled;
  portEXIT_CRITICAL(&curve_mux);
  return enabled;
}

void loadCustomAssistCurve() {
  const std::lock_guard<std::mutex> persistence_guard(persistence_mutex);
  Preferences preferences;
  CustomAssistCurve saved{};
  uint8_t enabled = 0;
  const bool opened = preferences.begin(preferences_namespace, true);
  const bool curve_valid = opened && preferences.isKey(curve_key) &&
      preferences.getBytes(curve_key, saved.data(), saved.size()) == saved.size() &&
      validCurve(saved);
  const bool enabled_valid = opened && preferences.isKey(custom_enabled_key) &&
      preferences.getBytes(custom_enabled_key, &enabled, sizeof(enabled)) == sizeof(enabled);

  portENTER_CRITICAL(&curve_mux);
  active_curve = curve_valid ? saved : default_curve;
  custom_enabled = enabled_valid && enabled == 1;
  portEXIT_CRITICAL(&curve_mux);
}

bool saveCustomAssistCurve(const CustomAssistCurve &curve) {
  if (!validCurve(curve)) {
    return false;
  }

  // Serialize flash writes independently of the short sensor snapshot lock.
  const std::lock_guard<std::mutex> persistence_guard(persistence_mutex);
  if (curve == getCustomAssistCurve()) {
    return true;
  }

  Preferences preferences;
  if (!preferences.begin(preferences_namespace) ||
      preferences.putBytes(curve_key, curve.data(), curve.size()) != curve.size()) {
    return false;
  }

  publishCurve(curve);
  return true;
}

bool setCustomAssistEnabled(bool enabled) {
  const std::lock_guard<std::mutex> persistence_guard(persistence_mutex);
  if (enabled == customAssistEnabled()) {
    return true;
  }

  Preferences preferences;
  const uint8_t value = enabled ? 1 : 0;
  if (!preferences.begin(preferences_namespace) ||
      preferences.putBytes(custom_enabled_key, &value, sizeof(value)) != sizeof(value)) {
    return false;
  }

  portENTER_CRITICAL(&curve_mux);
  custom_enabled = enabled;
  portEXIT_CRITICAL(&curve_mux);
  return true;
}
