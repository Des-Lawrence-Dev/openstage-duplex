#pragma once
// Endless-encoder acceleration: slow turns give fine steps, fast turns give coarse ones.
#include <cstdint>

namespace pedal {

class EncoderAccel {
 public:
  // `delta` detents (signed) arriving at time `nowMs`. Returns the effective detents to apply (signed).
  // Speed is measured per detent over the last few reports; direction changes reset the boost.
  float apply(int delta, int64_t nowMs);
  void reset() { last_ = -100000; rate_ = 0; }

 private:
  int64_t last_ = -100000;
  float rate_ = 0;  // smoothed detents per second
  int dir_ = 0;
};

}  // namespace pedal
