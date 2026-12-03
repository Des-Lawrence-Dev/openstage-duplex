#pragma once
// Parameter set owned by every node. All mutation happens on the audio thread
// (via engine commands), so no atomics are needed here. Values are smoothed
// once per block to avoid zipper noise.

#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "core/types.hpp"

namespace pedal {

constexpr int kMaxParams = 16;

struct ParamSpec {
  std::string name;
  float min = 0.0f;
  float max = 1.0f;
  float def = 0.0f;
};

class ParamSet {
 public:
  int add(const std::string& name, float mn, float mx, float def) {
    const int i = static_cast<int>(specs_.size());
    if (i >= kMaxParams) return -1;
    specs_.push_back({name, mn, mx, def});
    target_[static_cast<size_t>(i)] = cur_[static_cast<size_t>(i)] = def;
    return i;
  }

  int count() const { return static_cast<int>(specs_.size()); }
  const ParamSpec& spec(int i) const { return specs_[static_cast<size_t>(i)]; }
  int indexOf(const std::string& name) const {
    for (size_t i = 0; i < specs_.size(); ++i)
      if (specs_[i].name == name) return static_cast<int>(i);
    return -1;
  }

  // Sets the target (clamped to the spec range). Returns false for a bad index.
  bool set(int i, float v) {
    if (i < 0 || i >= count()) return false;
    const ParamSpec& s = specs_[static_cast<size_t>(i)];
    target_[static_cast<size_t>(i)] = clampf(v, s.min, s.max);
    return true;
  }
  float target(int i) const { return target_[static_cast<size_t>(i)]; }
  float value(int i) const { return cur_[static_cast<size_t>(i)]; }

  void snap() { cur_ = target_; }

  // Moves smoothed values toward targets; call once per block.
  void tick(int n, double sampleRate) {
    const float coef = 1.0f - std::exp(-static_cast<float>(n) / (static_cast<float>(sampleRate) * 0.010f));
    for (size_t i = 0; i < specs_.size(); ++i) {
      const float d = target_[i] - cur_[i];
      cur_[i] = (std::fabs(d) < 1e-6f) ? target_[i] : cur_[i] + d * coef;
    }
  }

 private:
  std::vector<ParamSpec> specs_;
  std::array<float, kMaxParams> target_{};
  std::array<float, kMaxParams> cur_{};
};

}  // namespace pedal
