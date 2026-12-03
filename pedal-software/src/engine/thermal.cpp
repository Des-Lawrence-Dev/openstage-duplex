#include "engine/thermal.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>

namespace pedal {

const char* thermalStateName(ThermalState s) {
  switch (s) {
    case ThermalState::Normal: return "normal";
    case ThermalState::Warm: return "warm";
    case ThermalState::Shedding: return "shedding";
    case ThermalState::Critical: return "critical";
  }
  return "normal";
}

bool ThermalConfig::valid(std::string* err) const {
  auto fail = [&](const char* m) {
    if (err) *err = std::string("thermal config: ") + m;
    return false;
  };
  if (!(warnC < shedC && shedC < criticalC)) return fail("need warn < shed < critical");
  if (hysteresisC < 0.0 || hysteresisC >= shedC - warnC) return fail("hysteresis must be >= 0 and smaller than shed - warn");
  if (!(shedDerate > 0.0 && shedDerate < 1.0)) return fail("shed_derate must be in (0, 1)");
  if (restoreAfterMs < 0.0) return fail("restore_after_ms must be >= 0");
  return true;
}

double ThermalMonitor::derate() const {
  switch (state_) {
    case ThermalState::Shedding: return cfg_.shedDerate;
    case ThermalState::Critical: return 0.0;
    default: return 1.0;
  }
}

ThermalState ThermalMonitor::update(double t, double dtMs) {
  temp_ = t;
  // Climb as far as the reading says; descend one level at a time with hysteresis.
  ThermalState up = ThermalState::Normal;
  if (t >= cfg_.criticalC) up = ThermalState::Critical;
  else if (t >= cfg_.shedC) up = ThermalState::Shedding;
  else if (t >= cfg_.warnC) up = ThermalState::Warm;

  if (up > state_) {
    state_ = up;
  } else if (up < state_) {
    const double h = cfg_.hysteresisC;
    switch (state_) {
      case ThermalState::Critical: if (t < cfg_.criticalC - h) state_ = ThermalState::Shedding; break;
      case ThermalState::Shedding: if (t < cfg_.shedC - h) state_ = ThermalState::Warm; break;
      case ThermalState::Warm: if (t < cfg_.warnC - h) state_ = ThermalState::Normal; break;
      default: break;
    }
  }
  if (state_ >= ThermalState::Shedding) coolMs_ = 0.0;
  else coolMs_ += dtMs;
  return state_;
}

double readLinuxThermal() {
  double best = std::nan("");
  for (int i = 0; i < 16; ++i) {
    char path[96];
    std::snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", i);
    std::ifstream f(path);
    long milli = 0;
    if (f >> milli) {
      const double c = static_cast<double>(milli) / 1000.0;
      if (std::isnan(best) || c > best) best = c;
    }
  }
  return best;
}

}  // namespace pedal
