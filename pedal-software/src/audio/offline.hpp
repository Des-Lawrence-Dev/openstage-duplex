#pragma once
// Offline rendering: run audio through a loaded Pedal faster or slower than real time with no sound
// hardware. This is how presets can be heard and compared today, and how tests drive real audio.

#include <functional>
#include <vector>

#include "control/pedal.hpp"

namespace pedal {

struct RenderResult {
  std::vector<std::vector<float>> out;  // main_l, main_r
  double peak = 0.0;
  size_t clippedSamples = 0;  // samples at or above full scale after the engine's safety limiter
  bool finite = true;
};

// `in` holds one or two channels (in1, in2). `tailSeconds` of silence is appended so reverb and delay
// tails ring out. `perBlock(framePos)` runs on the calling thread before each block, so scenes and
// parameters can be changed on a timeline. Returns the rendered main L/R.
RenderResult renderOffline(Pedal& pedal, const std::vector<std::vector<float>>& in, double tailSeconds,
                           const std::function<void(size_t)>& perBlock = nullptr);

// Deterministic plucked-string test signal (Karplus-Strong), mono. Not a real guitar, but it has
// attacks, decays and several pitches, which is enough to hear delay, reverb, EQ and drive.
std::vector<float> synthPluckRiff(double sampleRate, double seconds);

}  // namespace pedal
