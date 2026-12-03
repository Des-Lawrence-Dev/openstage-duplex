#pragma once
// Small DSP building blocks shared by the built-in nodes.

#include <cmath>
#include <vector>

#include "core/types.hpp"

namespace pedal {

// Integer/fractional delay line. Call read() BEFORE write() for each sample:
// read(d) then returns the input from d samples ago (d in [1, maxDelay]).
class DelayLine {
 public:
  void init(int maxDelay) {
    size_t n = 4;
    while (n < static_cast<size_t>(maxDelay) + 2) n <<= 1;
    buf_.assign(n, 0.0f);
    mask_ = n - 1;
    w_ = 0;
  }
  int maxDelay() const { return static_cast<int>(buf_.size()) - 2; }
  size_t bytes() const { return buf_.size() * sizeof(float); }
  float read(int d) const { return buf_[(w_ - static_cast<size_t>(d)) & mask_]; }
  float readFrac(float d) const {
    d = clampf(d, 1.0f, static_cast<float>(maxDelay()));
    const int i = static_cast<int>(d);
    const float f = d - static_cast<float>(i);
    return read(i) * (1.0f - f) + read(i + 1) * f;
  }
  void write(float x) {
    buf_[w_ & mask_] = x;
    ++w_;
  }
  void clear() { std::fill(buf_.begin(), buf_.end(), 0.0f); }

 private:
  std::vector<float> buf_;
  size_t mask_ = 0;
  size_t w_ = 0;
};

// RBJ audio-EQ-cookbook biquad, transposed direct form II.
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  float z1 = 0, z2 = 0;

  float tick(float x) {
    const float y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void reset() { z1 = z2 = 0; }

  void setPeak(double sr, double f, double gainDb, double q) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w = 2.0 * kPi * f / sr, c = std::cos(w), al = std::sin(w) / (2.0 * q);
    norm(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
  }
  void setLowShelf(double sr, double f, double gainDb) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w = 2.0 * kPi * f / sr, c = std::cos(w);
    const double al = std::sin(w) / 2.0 * std::sqrt(2.0), t = 2 * std::sqrt(A) * al;
    norm(A * ((A + 1) - (A - 1) * c + t), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - t),
         (A + 1) + (A - 1) * c + t, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - t);
  }
  void setHighShelf(double sr, double f, double gainDb) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w = 2.0 * kPi * f / sr, c = std::cos(w);
    const double al = std::sin(w) / 2.0 * std::sqrt(2.0), t = 2 * std::sqrt(A) * al;
    norm(A * ((A + 1) + (A - 1) * c + t), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - t),
         (A + 1) - (A - 1) * c + t, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - t);
  }

 private:
  void norm(double B0, double B1, double B2, double A0, double A1, double A2) {
    b0 = static_cast<float>(B0 / A0);
    b1 = static_cast<float>(B1 / A0);
    b2 = static_cast<float>(B2 / A0);
    a1 = static_cast<float>(A1 / A0);
    a2 = static_cast<float>(A2 / A0);
  }
};

struct OnePoleLP {
  float a = 0, z = 0;
  void setFreq(float fc, double sr) { a = std::exp(-2.0f * static_cast<float>(kPi) * fc / static_cast<float>(sr)); }
  float tick(float x) {
    z = x * (1.0f - a) + z * a;
    return z;
  }
  void reset() { z = 0; }
};

// Deterministic PRNG for model/IR generation and tests (not for audio noise).
struct Lcg {
  uint32_t s;
  explicit Lcg(uint32_t seed) : s(seed ? seed : 1u) {}
  uint32_t next() {
    s = s * 1664525u + 1013904223u;
    return s;
  }
  float uniform() { return static_cast<float>(next() >> 8) / 8388608.0f - 1.0f; }  // [-1, 1)
};

}  // namespace pedal
