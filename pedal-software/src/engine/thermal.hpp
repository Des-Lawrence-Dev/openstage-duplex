#pragma once
// Thermal supervision for a fanless cartridge. A small state machine turns a
// temperature reading into a state and a compute "derate": the share of the
// budget the pedal may still use. Pedal applies it by bypassing the costliest
// nodes (load shedding) and, at the critical level, by switching to safe
// pass-through, so the processor never throttles in the middle of a gig.
//
//   Normal    below warn
//   Warm      >= warn      published only; nothing is changed
//   Shedding  >= shed      budget is multiplied by shedDerate; Pedal sheds nodes to fit
//   Critical  >= critical  derate 0; Pedal switches to safe pass-through
//
// Going back down needs the temperature to fall hysteresisC below the threshold
// that was crossed, and shed nodes come back only after restoreAfterMs of being cool.
// Thresholds below are placeholders: set them from the real cartridge's datasheet limits.

#include <string>

namespace pedal {

enum class ThermalState { Normal = 0, Warm, Shedding, Critical };
const char* thermalStateName(ThermalState s);

struct ThermalConfig {
  double warnC = 70.0;
  double shedC = 80.0;
  double criticalC = 90.0;
  double hysteresisC = 5.0;
  double shedDerate = 0.7;
  double restoreAfterMs = 5000.0;
  bool valid(std::string* err) const;
};

class ThermalMonitor {
 public:
  explicit ThermalMonitor(const ThermalConfig& c = ThermalConfig()) : cfg_(c) {}
  ThermalState update(double tempC, double dtMs);
  ThermalState state() const { return state_; }
  double tempC() const { return temp_; }
  double derate() const;                 // 1 normally, shedDerate while shedding, 0 when critical
  bool restoreReady() const { return state_ <= ThermalState::Warm && coolMs_ >= cfg_.restoreAfterMs; }
  const ThermalConfig& config() const { return cfg_; }

 private:
  ThermalConfig cfg_;
  ThermalState state_ = ThermalState::Normal;
  double temp_ = 0.0, coolMs_ = 0.0;
};

// Highest temperature across the Linux thermal zones, in degrees C; NaN when unavailable.
double readLinuxThermal();

}  // namespace pedal
