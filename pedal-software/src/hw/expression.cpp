#include "hw/expression.hpp"

#include <algorithm>
#include <cmath>

namespace pedal {

void ExpressionChannel::startLearn() {
  learning_ = true;
  learnMin_ = 4095;
  learnMax_ = 0;
}

bool ExpressionChannel::stopLearn() {
  learning_ = false;
  if (learnMax_ - learnMin_ < 400) return false;  // barely moved: do not trust it
  cal_.rawMin = learnMin_;
  cal_.rawMax = learnMax_;
  have_ = false;
  reported_ = false;
  return true;
}

bool ExpressionChannel::update(int raw, float& out) {
  raw = std::max(0, std::min(4095, raw));
  lastRaw_ = raw;
  if (learning_) {
    learnMin_ = std::min(learnMin_, raw);
    learnMax_ = std::max(learnMax_, raw);
  }
  const int lo = std::min(cal_.rawMin, cal_.rawMax), hi = std::max(cal_.rawMin, cal_.rawMax);
  float x = hi > lo ? static_cast<float>(raw - lo) / static_cast<float>(hi - lo) : 0.0f;
  x = std::max(0.0f, std::min(1.0f, x));
  if (cal_.invert) x = 1.0f - x;
  if (!have_) {
    smooth_ = x;
    have_ = true;
  } else {
    const float a = std::max(0.0f, std::min(0.98f, cal_.smoothing));
    smooth_ = a * smooth_ + (1.0f - a) * x;
  }
  float y = smooth_;
  const float dz = std::max(0.0f, std::min(0.4f, cal_.deadzone));
  if (y <= dz) y = 0.0f;
  else if (y >= 1.0f - dz) y = 1.0f;
  else y = (y - dz) / (1.0f - 2.0f * dz);
  if (cal_.curve > 0.0f && cal_.curve != 1.0f) y = std::pow(y, cal_.curve);
  value_ = y;
  const bool edge = (y == 0.0f || y == 1.0f) && y != lastReported_;  // always report arriving at either end
  if (!reported_ || edge || std::fabs(y - lastReported_) >= cal_.minStep) {
    reported_ = true;
    lastReported_ = y;
    out = y;
    return true;
  }
  return false;
}

}  // namespace pedal
