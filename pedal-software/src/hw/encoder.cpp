#include "hw/encoder.hpp"

#include <cmath>

namespace pedal {

float EncoderAccel::apply(int delta, int64_t nowMs) {
  if (delta == 0) return 0.0f;
  const int dir = delta > 0 ? 1 : -1;
  const int n = std::abs(delta);
  if (dir != dir_) {  // a reversal restarts at single steps
    dir_ = dir;
    rate_ = 0;
    last_ = nowMs;
    return static_cast<float>(dir) * static_cast<float>(n);
  }
  const int64_t dt = nowMs - last_;
  last_ = nowMs;
  const float inst = dt > 0 && dt < 600 ? 1000.0f * static_cast<float>(n) / static_cast<float>(dt) : 0.0f;
  rate_ = inst == 0.0f ? 0.0f : 0.5f * rate_ + 0.5f * inst;
  // up to 6 detents/s feels like single steps; beyond that the step grows, capped at x6
  float mult = 1.0f;
  if (rate_ > 6.0f) mult = 1.0f + (rate_ - 6.0f) / 12.0f;
  if (mult > 6.0f) mult = 6.0f;
  return static_cast<float>(dir) * static_cast<float>(n) * mult;
}

}  // namespace pedal
