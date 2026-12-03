#pragma once
// Importer and runner for Neural Amp Modeler ".nam" captures (WaveNet architecture).
//
// File: JSON with "architecture": "WaveNet", "config": { "layers": [...], "head_scale" },
// "weights": [ flat floats ], optional "sample_rate" (48000 if missing) and "metadata".
// Each entry of config.layers is one layer array:
//   input_size, condition_size, head_size, channels, kernel_size, dilations[],
//   activation ("Tanh" | "ReLU" | "Sigmoid"), gated (bool), head_bias (bool)
// Weights are consumed in this order, for each array:
//   rechannel [channels x input_size], no bias
//   per dilation: conv [(g*channels) x channels x kernel] + bias[g*channels]
//                 input mixin [(g*channels) x condition_size], no bias
//                 1x1 [channels x channels] + bias[channels]          (g = 2 if gated, else 1)
//   head rechannel [head_size x channels] + bias[head_size] when head_bias
// and, after the last array, one float head_scale.
//
// Forward pass per sample, per layer:
//   z    = conv(history of x) + mixin(condition)            condition = the input sample
//   post = gated ? act(z[0..C)) * sigmoid(z[C..2C)) : act(z)
//   head += post
//   x    = x + 1x1(post)
// An array's head output feeds the next array's head accumulator and its x feeds the next rechannel.
// The model output is head_scale * (last head output).
//
// Verified against public descriptions of the format and by hand-built tests, NOT yet against a
// real capture: try a real .nam file next to a known-good player before trusting it. Not supported
// (rejected with a clear message): LSTM and other architectures, grouped convolutions, condition DSPs,
// post-stack heads, and models whose input or condition size is not 1. No sample-rate conversion.

#include <memory>
#include <string>

#include "core/json.hpp"
#include "neural/wavenet.hpp"

namespace pedal {

bool isNamFile(const Json& doc);
std::shared_ptr<const NeuralModel> loadNamModel(const Json& doc, const std::string& fallbackName, std::string* err);

}  // namespace pedal
